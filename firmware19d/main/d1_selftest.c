// D1-08. A relative row/column screen, not a per-LED peak current test.
// U10 is exclusively owned by d1_power. This code consumes timestamped,
// completed conversions and never reconfigures the ADC.
#include "d1_selftest.h"
#include "d1_display.h"
#include "d1_scan.h"
#include "d1_power.h"
#include "sdkconfig.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

enum {
    // 200 Hz would resample the same row every 5 ms. At 196 Hz the
    // nominal phase advances by -1/50 frame per conversion.
    PROBE_HZ=196, ROW_SAMPLES=50, COL_SAMPLES=12, DARK_SAMPLES=20,
    COMMIT_US=60000, SETTLE_US=12000, SAMPLE_WAIT_US=18000,
};

typedef struct {
    uint32_t session, missed, clipped;
    uint8_t level;
} guard_t;

static portMUX_TYPE guard_lock=portMUX_INITIALIZER_UNLOCKED;
static bool running, cancelled;

bool d1_selftest_active(void)
{
    portENTER_CRITICAL(&guard_lock);
    bool active=running;
    portEXIT_CRITICAL(&guard_lock);
    return active;
}

void d1_selftest_cancel(void)
{
    portENTER_CRITICAL(&guard_lock);
    bool active=running;
    if (active) cancelled=true;
    portEXIT_CRITICAL(&guard_lock);
    if (active) d1_scan_set_brightness(0);
}

static const char *check(const guard_t *g, d1_power_status_t *p)
{
    portENTER_CRITICAL(&guard_lock);
    bool stop=cancelled;
    portEXIT_CRITICAL(&guard_lock);
    if (stop) return "selftest cancelled";
    d1_power_get_status(p);
    if (!p->ledpwr || p->fault_latched || !p->ina219 || p->sample_time_us<0 ||
        p->power_session!=g->session || !d1_scan_running()) return "selftest power lost";
    d1_scan_stats_t scan;
    d1_scan_get_stats(&scan);
    if (scan.refresh_hz!=PROBE_HZ || scan.brightness!=g->level ||
        scan.missed_rows!=g->missed || scan.clipped_rows!=g->clipped ||
        scan.faulted || !scan.running) return "selftest scan changed";
    return NULL;
}

// Every window starts after a confirmed row-0 latch and two frame times.
// Never substitute earlier samples or dim/bright values for a missed reading.
static const char *window(const guard_t *g, const uint8_t frame[96], int count, int *mean)
{
    uint32_t ticket=0;
    int64_t expires=esp_timer_get_time()+COMMIT_US;
    int64_t after=0, prior=-1;
    int64_t total=0;
    int valid=0;
    while (valid<count) {
        d1_power_status_t p;
        const char *err=check(g,&p);
        if (err) return err;
        int64_t now=esp_timer_get_time();
        if (now>=expires) return after ? "selftest sample timeout" : "selftest frame timeout";
        if (!ticket) d1_display_probe_submit(frame,&ticket);
        if (ticket && d1_scan_committed(NULL)==ticket) {
            if (!after) {
                after=now+SETTLE_US;
                expires=after+SAMPLE_WAIT_US;
            }
            if (p.sample_time_us>=after && p.sample_time_us>prior) {
                if (p.sample_time_us>now || (prior>=0 && p.sample_time_us-prior>12000))
                    return "selftest sample gap";
                total+=p.i_led_ua;
                prior=p.sample_time_us;
                ++valid;
                expires=now+SAMPLE_WAIT_US;
            }
        } else if (after) return "selftest frame replaced";
        if (valid<count) vTaskDelay(pdMS_TO_TICKS(1));
    }
    *mean=(int)(total/count);
    return NULL;
}

static uint64_t outliers(const int *values, unsigned count, int baseline, int expected)
{
    int sorted[48];
    for (unsigned i=0;i<count;i++) {
        unsigned j=i;
        while (j && sorted[j-1]>values[i]) {
            sorted[j]=sorted[j-1];
            --j;
        }
        sorted[j]=values[i];
    }
    int center=(sorted[count/2-1]+sorted[count/2])/2-baseline;
    uint64_t mask=0;
    for (unsigned i=0;i<count;i++) {
        int delta=values[i]-baseline;
        // Provisional screening limits. Absolute floor rejects a uniformly
        // dead panel. The median comparison catches individual open groups.
        if (delta*100<35*expected || delta*100>175*expected ||
            delta*2<center || delta*2>3*center) mask|=UINT64_C(1)<<i;
    }
    return mask;
}

static const char *measure(const guard_t *g, d1_selftest_result_t *r)
{
    uint8_t frame[96]={0};
    const char *err=window(g,frame,DARK_SAMPLES,&r->baseline_ua);
    if (err) return err;
    if (r->baseline_ua>=20000 || r->baseline_ua< -5000) return "selftest dark current";
    for (unsigned row=0;row<16;row++) {
        memset(frame+6*row,0xff,6);
        err=window(g,frame,ROW_SAMPLES,&r->rows_ua[row]);
        if (err) return err;
        memset(frame+6*row,0,6);
    }
    for (unsigned col=0;col<48;col++) {
        for (unsigned y=0;y<16;y++) frame[y*6+col/8]=(uint8_t)(0x80u>>(col&7));
        err=window(g,frame,COL_SAMPLES,&r->cols_ua[col]);
        if (err) return err;
        memset(frame,0,sizeof(frame));
    }
    int final_dark;
    err=window(g,frame,DARK_SAMPLES,&final_dark);
    if (err) return err;
    if (final_dark>=20000 || final_dark< -5000) return "selftest dark current";
    int drift=final_dark-r->baseline_ua;
    if (drift>800 || drift< -800) return "selftest baseline drift";
    int col_ua=8390*g->level/15;
    r->bad_rows=(uint16_t)outliers(r->rows_ua,16,r->baseline_ua,3*col_ua);
    r->bad_cols=outliers(r->cols_ua,48,r->baseline_ua,col_ua);
    r->pass=!r->bad_rows && !r->bad_cols;
    return NULL;
}

const char *d1_selftest_run(d1_selftest_result_t *out)
{
    if (!out) return "missing selftest result";
#if !defined(CONFIG_D1_ALLOW_LED_POWER) || !CONFIG_D1_ALLOW_LED_POWER
    return "not_authorized";
#endif
    portENTER_CRITICAL(&guard_lock);
    bool busy=running;
    if (!busy) {running=true; cancelled=false;}
    portEXIT_CRITICAL(&guard_lock);
    if (busy) return "selftest busy";

    d1_power_status_t p;
    d1_scan_stats_t initial;
    d1_power_get_status(&p);
    d1_scan_get_stats(&initial);
    const char *err=NULL;
    if (!p.ledpwr || p.fault_latched || !p.ina219 || !d1_scan_running()) err="led power required";
    else if (initial.brightness<4 || initial.brightness>8) err="selftest requires bright 4..8";
    else if (!d1_display_probe_begin()) err="display busy";
    else {
        const guard_t g={p.power_session,initial.missed_rows,initial.clipped_rows,initial.brightness};
        d1_selftest_result_t measured={0};
        if (d1_scan_set_refresh(PROBE_HZ)!=ESP_OK) err="selftest refresh failed";
        else err=measure(&g,&measured);
        if (!err) err=check(&g,&p);
        // Restore the original source in the dark, including on abort. A
        // power recovery or cancelled test can never raise brightness.
        d1_scan_set_brightness(0);
        d1_scan_set_refresh((uint16_t)initial.refresh_hz);
        d1_display_probe_end();
        if (!err) *out=measured;
    }
    portENTER_CRITICAL(&guard_lock);
    running=false;
    portEXIT_CRITICAL(&guard_lock);
    return err;
}
