// Production display/render/pattern/current-test code, simulated ADC + scan.
// No measurements in this fixture come from a real board.
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define D1_RENDER_HOST_TEST 1
typedef int esp_err_t, SemaphoreHandle_t, TickType_t, portMUX_TYPE;
enum { ESP_OK=0, ESP_FAIL, pdPASS=1, portMAX_DELAY=100 };
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) assert((*(m))++==0)
#define portEXIT_CRITICAL(m) assert(--(*(m))==0)
#define pdMS_TO_TICKS(ms) (ms)
static int locked;
#define xSemaphoreCreateMutex() 1
#define xSemaphoreTake(m,t) assert((m) && !locked++)
#define xSemaphoreGive(m) assert((m) && --locked==0)
static void (*task_ptr)(void *);
#define xTaskCreatePinnedToCore(fn,n,z,p,h,t,c) (task_ptr=(fn),pdPASS)
static int64_t clock_us=1000;
static int64_t esp_timer_get_time(void) { return clock_us; }
static void vTaskDelay(int ticks);
const uint8_t *d1_test_matrix16;
size_t d1_test_matrix16_bytes;
#include "d1_render.c"
#include "d1_pattern.c"
#include "d1_display.c"
#include "d1_selftest.c"

static uint8_t request[96], actual[96];
static uint32_t sent, published, req_id, active_id;
static d1_scan_stats_t stats={.running=true,.brightness=4,.refresh_hz=200};
static d1_power_status_t power={.ledpwr=true,.ina219=true,.power_session=1,
                                .sample_time_us=1000,.i_led_ua=3600};
enum { GOOD, OPEN, ALL_DEAD, LOST, CANCEL, STALE, FROZEN, NEW_SESSION, MISS, DRIFT };
static int inject;
static unsigned rounds,conversions;
static bool checked;
esp_err_t d1_scan_submit_tagged(const uint8_t frame[96],uint32_t id,uint32_t *ticket)
{
    assert(locked || !task_ptr); // boot greeting precedes the render task
    memcpy(request,frame,96);
    req_id=id;
    sent++;
    if (ticket) *ticket=sent;
    return ESP_OK;
}
uint32_t d1_scan_committed(uint32_t *id)
{
    if (id) *id=active_id;
    return published;
}
static void commit(void)
{
    if (sent==published || inject==FROZEN) return;
    published=sent; active_id=req_id; memcpy(actual,request,96);
    if (!req_id) rounds++;
}
void d1_scan_mark(const char *name,bool active) { (void)name; (void)active; }
bool d1_scan_running(void) { return stats.running; }
void d1_scan_get_stats(d1_scan_stats_t *out) { *out=stats; }
esp_err_t d1_scan_set_refresh(uint16_t hz) { stats.refresh_hz=hz; return ESP_OK; }
esp_err_t d1_scan_set_brightness(uint8_t level) {
    assert(level==0); stats.brightness=level; return ESP_OK;
}
void d1_power_get_status(d1_power_status_t *out) { *out=power; }

static void vTaskDelay(int ticks)
{
    assert(!locked && ticks==1 && d1_selftest_active());
    assert(stats.refresh_hz==196);
    if (!checked) {
        unsigned w=0;
        uint8_t img[96];
        d1_render_motion_t m;
        assert(d1_display_local_busy() && d1_display_snapshot(img,sizeof img,&w,&m));
        assert(w==32 && d1_display_test("all") && d1_display_bitmap(48,img,sizeof img));
        assert(d1_display_cloud_text((const uint8_t *)"x",1) && d1_display_restore());
        assert(d1_display_text("x") && d1_selftest_run(NULL));
        d1_selftest_result_t nested;
        assert(d1_selftest_run(&nested));
        checked=true;
    }
    clock_us+=1000;
    if ((clock_us%5000)!=0) return;
    commit();
    if (inject==STALE) return;
    power.sample_time_us=clock_us-1000;
    ++conversions;
    int n=0;
    for(unsigned i=0;i<96;i++) for(unsigned b=actual[i];b;b&=b-1) n++;
    assert(n==0 || n==16 || n==48 || (inject==FROZEN && n==4));
    power.i_led_ua=3600;
    if (n && inject!=ALL_DEAD) {
        bool bad=inject==OPEN && ((n==48 && actual[7*6]==0xff) || (n==16 && actual[5]==1));
        if (!bad) power.i_led_ua+=n==16?2200:6600;
    }
    if (rounds>2) {
        if (inject==LOST) power.ledpwr=false;
        if (inject==CANCEL) d1_selftest_cancel();
        if (inject==NEW_SESSION) ++power.power_session;
        if (inject==MISS) ++stats.missed_rows;
        if (inject==DRIFT && !n) power.i_led_ua+=1000;
    }
}

static void images(void)
{
    d1_display_status_t d;
    d1_display_status(&d);
    assert(d.width==32 && d.on_count==117 && !d.cloud && !d.committed_id);
    commit(); d1_display_status(&d); assert(d.committed_id==d.content_id);
    uint8_t img[8192], saved[8192];
    for (unsigned i=0;i<sizeof(img);++i) img[i]=(uint8_t)i;
    assert(!d1_display_bitmap(4096,img,sizeof img));
    assert(d1_display_bitmap(4097,img,sizeof img) && d1_display_bitmap(0,img,0));
    assert(d1_display_bitmap(4096,img,sizeof img-1) && d1_display_bitmap(48,NULL,96));
    unsigned w=0;
    d1_render_motion_t m;
    d1_display_motion(45,true,false);
    d1_display_pause(true);
    assert(!d1_display_test("row 3") && d1_display_local_busy());
    assert(d1_display_cloud_text((const uint8_t *)"OK",2));
    assert(!d1_display_snapshot(saved,8191,&w,&m));
    assert(d1_display_snapshot(saved,sizeof saved,&w,&m));
    assert(w==4096 && m.speed==45 && m.right && !memcmp(saved,img,8192));
    assert(!d1_display_restore() && !d1_display_local_busy());
    d1_display_status(&d);
    assert(d.paused && d.width==4096);
    assert(!d1_display_bitmap(48,img,96));
    d1_display_status(&d);
    assert(d.width==48 && !memcmp(img,d.frame,96));
    uint32_t id=d.content_id;
    const uint8_t nul[]={'a',0,'b'};
    assert(d1_display_cloud_text(nul,3));
    assert(d1_display_cloud_text((const uint8_t *)"  ",2));
    assert(d1_display_cloud_text((const uint8_t *)"\xc0\x80",2));
    d1_display_status(&d); assert(d.content_id==id);
    assert(!d1_display_cloud_text((const uint8_t *)"C",1));
    d1_display_status(&d); assert(d.cloud && d.width==8 && d.content_id!=id);
    assert(!d1_display_bitmap(9,img,32));
    assert(d1_display_snapshot(saved,32,&w,&m));
    assert(w==9 && (saved[31]&0x7f)==0);
}

int main(int argc,char **argv)
{
    FILE *file=fopen("font.bin","rb");
    assert(file);
    uint8_t *data=malloc(FONT_BYTES);
    assert(data && fread(data,1,FONT_BYTES,file)==FONT_BYTES);
    fclose(file);
    d1_test_matrix16=data; d1_test_matrix16_bytes=FONT_BYTES;
    assert(d1_display_init(true) && task_ptr);
    d1_selftest_result_t r={.baseline_ua=987654};
    const char *name=argc>1 ? argv[1] : "";
    if (!strcmp(name,"images")) {images(); free(data); return 0;}
    if (!strcmp(name,"gate")) {
        assert(d1_selftest_run(&r) && r.baseline_ua==987654 && !rounds);
        free(data); return 0;
    }
    assert(!d1_display_test("corners"));
    commit();
    power.ledpwr=false;
    assert(d1_selftest_run(&r));
    power.ledpwr=true; stats.brightness=0; assert(d1_selftest_run(&r));
    stats.brightness=1; assert(d1_selftest_run(&r));
    stats.brightness=4;
    inject=atoi(name);
    const char *err=d1_selftest_run(&r);
    assert(!d1_selftest_active() && checked && !stats.brightness && stats.refresh_hz==200);
    d1_display_status_t d; d1_display_status(&d);
    assert(!d.selftest && d.on_count==4 && !strcmp(d.mode,"test"));
    assert(!d1_display_restore()); d1_display_status(&d);
    assert(d.on_count==117 && d.width==32 && !d1_display_local_busy());
    if (inject<=ALL_DEAD) {
        assert(!err && r.baseline_ua==3600 && rounds==66 && conversions>=1416);
        if (inject==GOOD) assert(r.pass && !r.bad_rows && !r.bad_cols &&
                                  r.rows_ua[3]==10200 && r.cols_ua[47]==5800);
        if (inject==OPEN) assert(!r.pass && r.bad_rows==(1u<<7) && r.bad_cols==(UINT64_C(1)<<47));
        if (inject==ALL_DEAD) assert(!r.pass && r.bad_rows==0xffff && r.bad_cols==UINT64_C(0xffffffffffff));
    } else assert(err && r.baseline_ua==987654);
    free(data);
    return 0;
}
