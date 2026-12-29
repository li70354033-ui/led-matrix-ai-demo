// Only this task emits protocol lines. All JSON strings come from closed
// vocabularies. Never echo a raw command, payload, or Wi-Fi credential.
#include "d1_console.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include "sdkconfig.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "d1_power.h"
#include "d1_scan.h"
#include "d1_display.h"
#include "d1_pad.h"
#include "d1_game.h"
#include "version.h"
#include "d1_greeting.h"
#include "mbedtls/base64.h"
#include "freertos/semphr.h"
#include "d1_control.h"
#include "d1_mailbox.h"
#include "d1_web.h"
#include "d1_store.h"
#include "d1_setup.h"
#include "d1_selftest.h"
static SemaphoreHandle_t control;
static char *http_target;
static bool local;
static bool demo_candidate;
static bool greeting_wait, greeting_active;
static uint32_t greeting_session, previous_frames;
static bool automatic_text;
static bool mailbox_requested, mailbox_armed;
static uint32_t mailbox_id;

// Only called with control held. The mailbox owns the secret and performs
// its network work asynchronously. Never cache a code in panel state.
static void cancel_mailbox(void)
{
    if (mailbox_requested) d1_mailbox_cancel();
    mailbox_requested=mailbox_armed=false;
}
static d1_usb_state_t resume_usb;
static uint32_t resume_session;
static int resume_cc, resume_orientation;
static int64_t resume_before;
static uint8_t queued_text[D1_RENDER_MAX_TEXT];
static size_t queued_len;
static unsigned mailbox_failures;
static int64_t save_at, last_save, save_retry_at;
static bool dim_prompt, intro_pending, show_clock, clock_overlay;
static unsigned boot_step;
// All application state below belongs to the console lock. BLE callbacks
// publish level snapshots only, and never change the display or NVS.
static d1_game_t game;
static bool show_game, pad_ok, pad_requested, pad_dark, score_failed;
static uint32_t pad_losses;
static void pad_request(bool enable)
{
    enable=enable && pad_ok;
    if (enable==pad_requested) return;
    pad_requested=enable;
    d1_pad_enable(enable);
    if (!enable) {
        d1_game_pause(&game);
        d1_game_tick(&game,(uint32_t)(esp_timer_get_time()/1000),false,0);
    }
}

static unsigned clock_value(void)
{
    // Shared validity floor with SNTP and the phone sync endpoint. Do not
    // change the process TZ or display a plausible-looking epoch after power loss.
    time_t utc=time(NULL);
    if (utc<(time_t)1735689600 || utc>(time_t)4102444799LL) return 0;
    unsigned minute=((unsigned)(utc%86400)+8u*3600u)%86400u/60u;
    return (minute+1)*2 + (unsigned)(esp_timer_get_time()%1000000<630000);
}
static d1_play_t preferences={8,30,false,false};
static bool tuned, unsaved_message;
static unsigned preview_level,preview_challenge,exit_challenge;
static int64_t bench_until,exit_at;
static const char *panel_name="idle";
static void clear_panel(void);
static bool preload_ui(void);
static unsigned screen_level(void) {return preview_level ? preview_level : dim_prompt ? (clock_overlay ? preferences.bright : 4u) :
    (automatic_text || tuned) ? preferences.bright : 15u;}
static int64_t greeting_next;
static const char *source="boot";

static bool boot_ok, storage_ok, scanner_init, power_init, reboot_requested;
static char response[D1_RESPONSE_BYTES];
static size_t used;
static uint32_t last_event;
static const char *tf(bool v) { return v ? "true" : "false"; }
static const char *nullable(int v) { return v<0 ? "null" : tf(v!=0); }

static void put(const char *fmt, ...) __attribute__((format(printf,1,2)));
static void put(const char *fmt, ...)
{
    if (used>=sizeof(response)) return;
    va_list ap;
    va_start(ap,fmt);
    int n=vsnprintf(response+used,sizeof(response)-used,fmt,ap);
    va_end(ap);
    if (n<0 || (size_t)n>=sizeof(response)-used) used=sizeof(response);
    else used+=(size_t)n;
}
static void integer(int64_t x)
{
    if (x<0) put("null");
    else put("%lld",(long long)x);
}
static void send_line(void)
{
    put("\r\n");
    if (used>=sizeof(response)) {
        used=0;
        put("@{\"ok\":false,\"cmd\":\"protocol\",\"err\":\"overflow\"}\r\n");
    }
    // Use a bounded TX queue. No USB delays are allowed on the power task.
    if (http_target) {
        // Strip the leading serial prefix and trailing CRLF.
        if (used>=3 && response[0]=='@') {
            memcpy(http_target,response+1,used-3);
            http_target[used-3]=0;
        }
    } else usb_serial_jtag_write_bytes(response,used,pdMS_TO_TICKS(60));
    used=0;
}
static void start(const char *cmd, const char *reason)
{
    used=0;
    put("@{\"ok\":%s,\"cmd\":\"%s\",",tf(!reason),cmd);
    if (reason) put("\"err\":\"%s\",",reason);
    put("\"data\":{");
}
static void finish(void) { put("}}"); send_line(); }
static void fail(const char *cmd, const char *why) { start(cmd,why); finish(); }

static void power_fields(const d1_power_status_t *s, bool peak)
{
    put("\"ledpwr\":%s,\"power_state\":\"%s\",\"reason\":",tf(s->ledpwr),s->power_state);
    if (s->reason) put("\"%s\"",s->reason); else put("null");
    put(",\"supply_mode\":\"%s\",",
        s->usb_state==D1_USB_ACTIVE?"host":s->usb_state==D1_USB_POWER_ONLY?"power_only":
        s->usb_state==D1_USB_SUSPENDED?"suspended":"unknown");
    put("\"usb_current\":\"%s\",\"usb\":{\"attached_snk\":%s,\"configured\":null,"
        "\"suspended\":%s,\"budget_ma\":null,\"cc_age_ms\":",s->usb_current,
        nullable(s->attached_snk),(s->usb_state==D1_USB_UNKNOWN || s->usb_state==D1_USB_POWER_ONLY)?"null":tf(s->usb_state==D1_USB_SUSPENDED));
    unsigned fresh=0,conflicts=0;
    d1_sof_counts(&fresh,&conflicts);
    integer(s->cc_age_ms); put(",\"reg08\":"); integer(s->reg08); put(",\"reg09\":"); integer(s->reg09);
    put(",\"sof_fresh\":%u,\"sof_conflicts\":%u,\"sof_edge\":%u",fresh,conflicts,d1_sof_edge());
    put(",\"paused\":%s,\"pauses\":%u",tf(s->usb_paused),(unsigned)s->usb_pauses);
    put("},\"request\":{\"led_in_en\":%s,\"led_pwr_en\":%s,\"display_arm\":%s},"
        "\"feedback\":{\"pwr_pg\":%s,\"arm_fb\":%s,\"vin_ok\":null,\"buck_safe\":null,\"vrow_mv\":null},"
        "\"fault_latched\":%s,\"arm_fall_count\":%u,\"fault_count\":%u,\"ina219\":%s,\"sample_age_ms\":",
        tf(s->led_in_en),tf(s->led_pwr_en),tf(s->display_arm),nullable(s->pwr_pg),nullable(s->arm_fb),
        tf(s->fault_latched),(unsigned)s->arm_fall_count,(unsigned)s->fault_count,tf(s->ina219));
    integer(s->sample_age_ms);
    if (s->usb_pauses) put(",\"usb_drain\":{\"min_ua\":%d,\"max_ua\":%d,\"min_ms\":%d,"
        "\"min_mv\":%d,\"end_mv\":%d,\"end_ua\":%d}",s->drain_min_ua,s->drain_max_ua,
        s->drain_min_ms,s->drain_min_mv,s->drain_end_mv,s->drain_end_ua);
    if (s->ina219) put(",\"v_led_mv\":%d,\"i_led_ma\":%.3f,\"p_mw\":%d",s->v_led_mv,s->i_led_ua/1000.0,s->p_mw);
    else put(",\"v_led_mv\":null,\"i_led_ma\":null,\"p_mw\":null");
    if (peak) {
        int value=d1_power_take_peak_ua();
        if (value<0) put(",\"i_peak_ma\":null");
        else put(",\"i_peak_ma\":%.3f",value/1000.0);
    }
}
static void events(void)
{
    d1_power_fault_t e;
    if (!d1_power_next_fault(last_event,&e)) return;
    put("!{\"evt\":\"fault\",\"data\":{\"type\":\"led_power_fault\",\"seq\":%u,\"time_ms\":",(unsigned)e.seq);
    integer(e.time_ms);
    put(",\"prior_state\":\"%s\",\"reason\":\"%s\",\"sample_ms\":",e.prior_state,e.reason);
    integer(e.sample_ms);
    put(",\"sample_pg\":%s,\"sample_arm_fb\":%s,\"sample_cc_ma\":",nullable(e.sample_pg),nullable(e.sample_arm_fb));
    integer(e.sample_cc_ma);
    put(",\"arm_fall_count\":%u,\"ledpwr\":false}",(unsigned)e.arm_fall_count);
    put("}");
    send_line();
    last_event=e.seq;
}
static void network_fields(bool explicit_status)
{
    d1_network_status_t n={0};
    d1_network_get_status(&n);
    if (!http_target) {
        const struct d1_link_times *h = &n.times;
        put("\"radio\":{\"dbm\":%d,\"awake\":%s,\"ip\":%u,\"start\":%u,\"first\":%u,"
            "\"calls\":%u,\"total\":%u,\"longest\":%u,\"auth\":%u,\"ack\":%u,\"sub\":%u},",
            n.connected ? n.rssi : 0,tf(n.ps_none),n.ip_ms,h->start,h->first,
            h->calls,h->total,h->longest,h->auth,h->ack,h->sub);
    }
    put("\"wifi\":{\"mode\":\"%s\",\"ssid\":null,\"ip\":\"%s\",\"clients\":%u,"
        "\"channel\":%u,\"connected\":%s,\"allowed\":%s,\"trial\":%s,\"paired\":%s,"
        "\"ap_ssid\":\"%s\",\"reason\":\"%s\",\"last_trial\":\"%s\","
        "\"trial_reason\":\"%s\",\"radio_waits\":%u,\"has_wifi\":%s,\"hold_pct\":%u,\"short_seq\":%u,\"cloud_result\":\"%s\",\"ui\":\"%s\"},",
        n.mode?n.mode:"off",n.ip,n.clients,n.channel,tf(n.connected),tf(n.allowed),
        tf(n.trial),tf(d1_store_paired()),n.ap_ssid,n.reason?n.reason:"",n.last_trial?n.last_trial:"none",
        n.trial_reason?n.trial_reason:"none",n.radio_waits,tf(n.has_wifi),n.hold_pct,n.short_seq,
        n.cloud_result?n.cloud_result:"none",panel_name);
    put("\"cloud\":{");
    if (!http_target && explicit_status) {
        put("\"topic\":\"%s\",\"host\":\"%s\",\"last_error\":\"%s\",",
            n.topic,n.host,n.binding_error?n.binding_error:"none");
    }
    put("\"bound\":%s,\"connected\":%s,\"state\":\"%s\",\"time_synced\":%s,"
        "\"session_present\":%s,\"accepted\":%u,\"rejected\":%u,\"reconnects\":%u,\"last_bytes\":%u,"
        "\"limit_bytes\":%u,\"last_replaced\":%u,\"last_failed\":%s,\"last_reject\":\"%s\","
        "\"rejected_bytes\":%u,\"reject_ms\":%lld}",
        tf(d1_store_bound()),tf(n.subscribed),n.cloud?n.cloud:"off",tf(n.time_synced),
        tf(n.session_present),n.accepted,n.rejected,n.reconnects,n.last_bytes,
        (unsigned)D1_RENDER_MAX_TEXT,n.last_replaced,tf(n.last_failed),n.last_reject?n.last_reject:"none",
        n.rejected_bytes,(long long)n.reject_ms);
}
static void game_fields(bool wired)
{
    d1_pad_status_t b={0};
    d1_pad_get(&b);
    put("\"game\":{\"active\":%s,\"state\":\"%s\",\"name\":\"%s\",\"hub\":%s,\"score\":%u,"
        "\"length\":%u,\"best\":%u,\"saved_best\":%u,"
        "\"save_failed\":%s,\"deferred\":%s},\"pad\":{\"enabled\":%s,\"initialized\":%s,"
        "\"state\":\"%s\",\"connected\":%s,\"searching\":%s,\"bonded\":%s,\"dark\":%s",
        tf(show_game),d1_game_state(&game),d1_game_name(&game),tf(game.phase==D1_G_HUB),
        (unsigned)d1_game_score(&game),game.id==D1_GAME_SNAKE?(unsigned)d1_game_score(&game):0u,
        (unsigned)game.best[game.id],(unsigned)d1_store_game_best(game.id),tf(score_failed),tf(show_game && queued_len),
        tf(pad_requested),tf(b.initialized),!pad_ok?"unavailable":b.state?b.state:"idle",
        tf(b.connected),tf(b.searching),tf(b.bonded),tf(pad_dark));
    if (wired) put(",\"seq\":%u,\"buttons\":%u,\"disconnects\":%u,\"rejected\":%u,\"error\":%d",
        (unsigned)b.seq,(unsigned)b.buttons,(unsigned)b.disconnects,(unsigned)b.rejected,b.error);
    if (wired) put(",\"pad_rev\":2,\"uuid_rc\":%d,\"by_handle\":%s,\"read_rc\":%d,"
                   "\"pnp_len\":%u,\"id_source\":%u,\"vid\":%u,\"pid\":%u,"
                   "\"report_id\":%u,\"report_type\":%u,\"report_len\":%u",
                   b.uuid_rc,tf(b.by_handle),b.read_rc,(unsigned)b.pnp_len,(unsigned)b.id_source,
                   (unsigned)b.vid,(unsigned)b.pid,(unsigned)b.report_id,
                   (unsigned)b.report_type,(unsigned)b.report_len);
    put("}");
}
static void status(const char *cmd)
{
    d1_power_status_t p;
    d1_scan_stats_t s;
    d1_display_status_t d;
    d1_power_get_status(&p);
    d1_scan_get_stats(&s);
    d1_display_status(&d);
    start(cmd,NULL);
    put("\"fw\":\"%s\",\"idf\":\"%s\",\"build\":\"D1-19D-B01\",\"uptime_ms\":%lld,"
        "\"reset_reason\":%d,\"heap_free\":%u,\"heap_min\":%u,\"psram_free\":%u,"
        "\"internal_free\":%u,\"internal_min\":%u,\"internal_largest\":%u,"
        "\"boot_checks\":%s,\"nvs\":%s,\"first_light_locked\":",
        FW_VERSION,esp_get_idf_version(),(long long)(esp_timer_get_time()/1000),
        (int)esp_reset_reason(),(unsigned)esp_get_free_heap_size(),(unsigned)esp_get_minimum_free_heap_size(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),tf(boot_ok),tf(storage_ok));
#if CONFIG_D1_ALLOW_LED_POWER
    put("false");
#else
    put("true");
#endif
    put(",\"scan_init\":%s,\"power_init\":%s",tf(scanner_init),tf(power_init));
    put(","); network_fields(!strcmp(cmd,"status"));
    put(","); game_fields(false);
    const char *store=queued_len?"pending":d1_store_status();
    // Some early failures leave the previous record's status unchanged.
    if (mailbox_id && unsaved_message && !queued_len &&
        (!strcmp(store,"saved") || !strcmp(store,"restored") || !strcmp(store,"default")))
        store="write_failed";
    put(",\"store\":\"%s\",\"source\":\"%s\",\"dbgpin\":\"%s\",\"ota_armed\":%s,\"ota_allowed\":%s,",
        store,d1_display_local_busy()?"test":source,d1_scan_dbgpin(),
        tf(d1_ota_armed()),tf(d1_power_ota_allowed() && !d1_ota_busy()));
    put("\"display\":{\"business\":\"%s\",\"clock_valid\":%s,\"boot_step\":%u,",
        show_game?d1_game_screen(&game):show_clock?"clock":"text",tf(clock_value()!=0),boot_step);
    put("\"mode\":\"%s\",\"width\":%u,\"bright\":%u,\"refresh_hz\":%u,\"speed\":%u,"
        "\"dir\":\"%s\",\"paused\":%s,\"force\":%s,\"running\":%s,\"pending\":%s,"
        "\"content_id\":%u,\"committed_id\":%u,\"refresh_hz_meas\":",
        d.mode,d.width,(unsigned)s.brightness,(unsigned)s.refresh_hz,d.speed,d.right?"right":"left",
        tf(d.paused),tf(d.force),tf(s.running),tf(d.pending),(unsigned)d.content_id,(unsigned)d.committed_id);
    if (s.running && s.row_us_avg>0) put("%.3f",62500.0/s.row_us_avg); else put("null");
    put("},");
    put("\"autoplay\":%s,\"greeting_pending\":%s,",tf(greeting_active),tf(greeting_wait));
    if (greeting_active && !automatic_text) put("\"marquee\":\"%s\",\"loop_columns\":%u,",greeting,
                             (unsigned)(GREETING_WIDTH+GREETING_GAP));
    power_fields(&p,false);
    finish();
}

static void feedback(void)
{
    d1_display_status_t d;
    d1_display_status(&d);
    start("fb",NULL);
    put("\"w\":48,\"h\":16,\"source\":\"logical\",\"on_count\":%u,\"hex\":\"",d.on_count);
    for (int i=0;i<96;i++) put("%02x",(unsigned)d.frame[i]);
    put("\",\"ascii\":[");
    for (int y=0;y<16;y++) {
        char line[49];
        for (int x=0;x<48;x++) line[x]=(d.frame[6*y+x/8] & (0x80u>>(x%8)))?'#':'.';
        line[48]=0;
        put("%s\"%s\"",y?",":"",line);
    }
    put("]");
    finish();
}

static void fps(void)
{
    d1_scan_stats_t s;
    d1_scan_get_stats(&s);
    start("fps",NULL);
    put("\"refresh_hz_set\":%u,\"refresh_hz_meas\":",(unsigned)s.refresh_hz);
    if (s.running && s.row_us_avg>0) put("%.3f",62500.0/s.row_us_avg); else put("null");
    if (s.row_us_avg>0) {
        put(",\"row_us\":{\"min\":%.2f,\"avg\":%.2f,\"max\":%.2f},\"jitter_us\":{\"p99\":%.2f,\"max\":%.2f}",
            s.row_us_min,s.row_us_avg,s.row_us_max,s.jitter_us_p99,s.jitter_us_max);
    } else put(",\"row_us\":null,\"jitter_us\":null");
    if (s.spi_us_avg>0) put(",\"spi_us\":{\"avg\":%.2f,\"max\":%.2f}",s.spi_us_avg,s.spi_us_max);
    else put(",\"spi_us\":null");
    put(",\"frames\":%u,\"missed_rows\":%u,\"swaps\":%u,\"clipped_rows\":%u,\"spi_hz\":%u,\"running\":%s,\"faulted\":%s",
        (unsigned)s.frames,(unsigned)s.missed_rows,(unsigned)s.swaps,(unsigned)s.clipped_rows,
        (unsigned)s.spi_hz,tf(s.running),tf(s.faulted));
    finish();
}

static bool number(const char *s, unsigned max, unsigned *value)
{
    if (!s || !*s) return false;
    unsigned n=0;
    while (*s) {
        if (*s<'0' || *s>'9') return false;
        n=n*10+(unsigned)(*s++-'0');
        if (n>max) return false;
    }
    *value=n;
    return true;
}
static void supply(const char *arg)
{
    const char *why=NULL;
    esp_err_t result=ESP_OK;
    if (!strcmp(arg,"on")) {
#if CONFIG_D1_ALLOW_LED_POWER
        if (!boot_ok) why="boot_checks_failed";
        else result=d1_power_request(true);
#else
        why="first_light_locked";
#endif
    } else if (!strcmp(arg,"off")) result=d1_power_request(false);
    else if (!strcmp(arg,"reset")) result=d1_power_reset();
    else why="expected on/off/reset";
    d1_power_status_t p;
    d1_power_get_status(&p);
    if (result!=ESP_OK || (!strcmp(arg,"on") && !p.ledpwr && !why))
        why=p.reason?p.reason:"power_request_rejected";
    start("ledpwr",why);
    power_fields(&p,false);
    finish();
}
static void diagnostic(void)
{
    d1_selftest_result_t r;
    const char *err=d1_selftest_run(&r);
    if (err) {fail("selftest",err);return;}
    start("selftest",NULL);
    put("\"baseline_ma\":%.3f,\"rows\":[",r.baseline_ua/1000.0);
    for (unsigned i=0;i<16;i++) put("%s%.3f",i?",":"",r.rows_ua[i]/1000.0);
    put("],\"cols\":[");
    for (unsigned i=0;i<48;i++) put("%s%.3f",i?",":"",r.cols_ua[i]/1000.0);
    put("],\"outliers\":[");
    unsigned n=0;
    for (unsigned i=0;i<64;i++) {
        if ((i<16 && (r.bad_rows&(1u<<i))) || (i>=16 && (r.bad_cols&(1ULL<<(i-16)))))
            put("%s\"%s %u\"",n++?",":"",i<16?"row":"col",i<16?i:i-16);
    }
    put("],\"verdict\":\"%s\"",r.pass?"pass":"fail"); finish();
}
static void clear_queued_text(void)
{
    queued_len=0;
    mailbox_failures=0;
    d1_wipe(queued_text,sizeof(queued_text));
}

static void local_scene(void)
{
    local=true;
    source="local";
    d1_store_changed();
}
// D1-16: the local welcome remains the only full-duty scene. Validated
// incoming text has a separate capped brightness and no control privileges.
static void stop_greeting(void)
{
    cancel_mailbox();
    if (mailbox_id && queued_len) {
        unsaved_message=true;
        clear_queued_text();
    }
    pad_request(false);
    show_clock=show_game=false;
    greeting_active=greeting_wait=demo_candidate=false;
    resume_session=0;
    local=true;
    d1_scan_set_brightness(0);
    clear_panel();
    d1_power_request(false);
    source="local";
}

static bool fixed_greeting(bool initial)
{
    uint8_t bits[sizeof(reference)];
    unsigned width=0;
    d1_render_motion_t m;
    d1_display_status_t d;
    d1_display_status(&d);
    return !automatic_text && !d.cloud && !d.selftest && d.paused==initial &&
        d.content_id && d.content_id==d.committed_id && d.width==GREETING_WIDTH &&
        !strcmp(d.mode,"scroll") && d.base_on_count<=GREETING_PEAK &&
        d1_display_snapshot(bits,sizeof(bits),&width,&m) && width==GREETING_WIDTH &&
        !memcmp(bits,reference,sizeof(bits)) && m.right==preferences.right && m.force && m.speed==preferences.speed && m.gap==GREETING_GAP;
}

// Flash writes can suspend the scanner's task. Quiesce before committing,
// and allow a single new dark-start check only for the session we stopped.
static void pause_or_stop(void);
static bool storage_stop(void)
{
    d1_power_status_t p;
    d1_power_get_status(&p);
    if (!boot_ok || p.usb_paused || p.fault_count || p.fault_latched ||
        p.pwr_pg!=1 || d1_ota_busy()) return false;
    if (!greeting_active) return p.wifi_allowed && !strcmp(p.power_state,"off") &&
        !p.led_in_en && !p.led_pwr_en && !p.arm_fb;
    if (!p.ledpwr || !greeting_session || p.power_session!=greeting_session ||
        !d1_power_keep_greeting(greeting_session)) return false;
    if (d1_scan_set_brightness(0)!=ESP_OK || d1_power_storage_stop(greeting_session)!=ESP_OK) {
        pause_or_stop();return false;
    }
    clear_panel();
    resume_usb=p.usb_state;
    resume_cc=p.cc_ma;
    resume_orientation=p.reg09&0x20;
    resume_session=greeting_session;
    greeting_active=false;
    greeting_wait=true;
    greeting_next=esp_timer_get_time()+120000;
    resume_before=greeting_next+4500000;
    // Completion means dark, not necessarily permission to write. A host
    // suspend may have arrived during the 600 ms discharge interval.
    d1_power_get_status(&p);
    if (p.usb_paused) {resume_before=INT64_MAX;return false;}
    return p.power_session==resume_session && !p.fault_latched && !p.fault_count &&
        !p.arm_fb && !p.led_in_en && !p.led_pwr_en && !strcmp(p.power_state,"off") &&
        p.pwr_pg==1 && p.wifi_allowed && p.usb_state==resume_usb &&
        p.cc_ma==resume_cc && (p.reg09&0x20)==resume_orientation;
}

// The radio task requests a dark interval for initial RF setup and BLE
// security / binding changes. It never owns the console mutex during BLE I/O.
bool d1_control_pad_dark(void)
{
    if (!control || xSemaphoreTake(control,pdMS_TO_TICKS(900))!=pdTRUE) return false;
    bool ok=pad_requested && !pad_dark && show_game && greeting_active &&
        !local && !d1_setup_active() && !d1_ota_busy() && !d1_ota_armed() &&
        d1_power_wifi_allowed() && storage_stop();
    if (ok) {
        d1_game_pause(&game);
        pad_dark=true;
        resume_before=INT64_MAX;
    }
    xSemaphoreGive(control);
    return ok;
}
void d1_control_pad_release(void)
{
    if (!control || xSemaphoreTake(control,portMAX_DELAY)!=pdTRUE) return;
    if (pad_dark && greeting_wait && resume_session) {
        greeting_next=esp_timer_get_time()+100000;
        resume_before=greeting_next+40000000;
    }
    pad_dark=false;
    xSemaphoreGive(control);
}

bool d1_control_prepare_radio(void)
{
    if (!control || xSemaphoreTake(control,pdMS_TO_TICKS(1800))!=pdTRUE) return false;
    d1_power_status_t p;
    d1_power_get_status(&p);
    bool ok=!pad_dark && (greeting_active?storage_stop():(!p.fault_count && !p.fault_latched &&
        !p.led_in_en && !p.led_pwr_en && !p.arm_fb && !strcmp(p.power_state,"off")));
    if (ok && greeting_wait && resume_session && !p.usb_paused)
        resume_before=esp_timer_get_time()+40000000;
    xSemaphoreGive(control);
    return ok;
}

esp_err_t d1_control_save_config(const d1_network_config_t *cfg)
{
    if (!control || xSemaphoreTake(control,pdMS_TO_TICKS(1800))!=pdTRUE) return ESP_ERR_INVALID_STATE;
    esp_err_t rc=!pad_dark && storage_stop()?d1_store_save_config(cfg):ESP_ERR_INVALID_STATE;
    xSemaphoreGive(control);
    return rc;
}

static void save_inbox(void)
{
    // All pending records share one dark interval. A live game only updates RAM.
    // Keep the most recent accepted text, and never restart on an error.
    bool record=false;
    if (!score_failed) {
        for (unsigned i=0;i<D1_GAME_COUNT;++i)
            if (game.best[i]>d1_store_game_best(i)) record=true;
    }
    int64_t now=esp_timer_get_time();
    bool text_due=queued_len && now>=save_at;
    if (mailbox_failures && (d1_setup_active() || d1_ota_armed())) text_due=false;
    if ((!text_due && !record) || pad_dark || d1_ota_busy() ||
        (show_game && !d1_game_finished(&game) && !d1_setup_active()) ||
        now<save_retry_at) return;
    if (!storage_stop()) {
        save_retry_at=esp_timer_get_time()+1000000;
        return;
    }
    save_retry_at=0;
    if (text_due) {
        unsaved_message=!d1_store_message(queued_text,queued_len);
        if (!unsaved_message) last_save=esp_timer_get_time();
        // Count actual mailbox writes only. Each retry passes the same dark
        // storage gate, and any replacement takes over this single inbox.
        if (unsaved_message && mailbox_id && ++mailbox_failures<3)
            save_at=esp_timer_get_time()+3000000;
        else clear_queued_text();
    }
    if (record) {
        for (unsigned i=0;i<D1_GAME_COUNT;++i)
            if (game.best[i]>d1_store_game_best(i) && !d1_store_save_game_best(i,game.best[i]))
                score_failed=true;
    }
}

static bool cloud_screen(bool initial)
{
    d1_display_status_t d;
    d1_display_status(&d);
    return d.cloud && !d.selftest && d.content_id && d.content_id==d.committed_id &&
           d.paused==initial && d.force==preferences.force && d.right==preferences.right && d.speed==preferences.speed && d.width>0 &&
           d.width<=D1_RENDER_TEXT_WIDTH;
}

// A USB pause is a dark, retained hardware grant. Only the power supervisor
// can issue that grant and revalidate the original CC, orientation and session.
// Never treat an electrical fault or a manual off command as a pause.
static bool retain_usb_pause(const d1_power_status_t *p)
{
    if (!greeting_active || !greeting_session || !p->usb_paused ||
        p->fault_latched || p->fault_count || p->power_session!=greeting_session ||
        d1_ota_busy()) return false;
    cancel_mailbox();
    d1_scan_set_brightness(0);
    clear_panel();
    pad_request(false);
    resume_usb=D1_USB_ACTIVE;
    resume_session=greeting_session;
    resume_cc=-1;
    greeting_active=false;
    greeting_wait=true;
    resume_before=INT64_MAX;
    greeting_next=esp_timer_get_time()+300000;
    return true;
}
static void pause_or_stop(void)
{
    d1_power_status_t p;
    d1_power_get_status(&p);
    if (!retain_usb_pause(&p)) stop_greeting();
}

// All retries below are before rail enable. A fault, manual stop, or
// rejected start never triggers an autonomous power retry.
static void greeting_tick(void)
{
    if ((!greeting_wait && !greeting_active) || esp_timer_get_time()<greeting_next) return;
    greeting_next=esp_timer_get_time()+300000;
    d1_power_status_t p;
    d1_power_get_status(&p);
    bool initial=greeting_wait;
    // A cloud replacement may race this deadline. Give the 200 Hz scanner
    // one bounded handoff while the control lock excludes newer replacements.
    // Never extend the watchdog deadline just because more messages arrive.
    if (!initial && automatic_text && !p.usb_paused && !p.fault_latched &&
        !p.fault_count && !cloud_screen(false)) {
        vTaskDelay(pdMS_TO_TICKS(30));
        d1_power_get_status(&p);
    }
    if (d1_ota_busy() || p.fault_latched || p.fault_count ||
        (initial && p.power_session!=resume_session)) {stop_greeting();return;}
    if (!initial && retain_usb_pause(&p)) return;
    if (initial && pad_dark) return;
    if (initial) {
        if (p.usb_paused) {
            // Includes an interruption while the display was already off
            // for a save. Never expire its token just because the PC slept.
            if (!resume_session || resume_usb!=D1_USB_ACTIVE) {stop_greeting();return;}
            resume_before=INT64_MAX;
            if (!p.wifi_allowed) return;
        }
        if (resume_session && esp_timer_get_time()>resume_before) {stop_greeting();return;}
        if ((!resume_session && !p.greeting_allowed) || p.cc_ma<0 || !p.wifi_allowed) return;
        if (p.usb_state==D1_USB_POWER_ONLY && esp_reset_reason()!=ESP_RST_POWERON) return;
        if (resume_session && (p.usb_state!=resume_usb ||
            (resume_cc>=0 && (p.cc_ma!=resume_cc || (p.reg09&0x20)!=resume_orientation)))) {stop_greeting();return;}
        // First radio/calibration and station provisioning run in the dark.
        d1_network_status_t net={0};
        d1_network_get_status(&net);
        if (net.first_radio || net.trial || (net.last_trial && !strcmp(net.last_trial,"pending"))) return;
        greeting_wait=false;
        esp_err_t rc=resume_session ? d1_power_resume_screen(resume_usb,resume_session)
                                    : d1_power_start_greeting(p.usb_state);
        resume_session=0;
        if (rc!=ESP_OK) {stop_greeting();return;}
        if (!d1_display_play(&preferences,true)) {stop_greeting();return;}
        // Preload the first visible frame while blank. In particular, an
        // incoming cloud update saved during clock mode cannot flash its text.
        if (!preload_ui()) {stop_greeting();return;}
        vTaskDelay(pdMS_TO_TICKS(70));
        d1_power_get_status(&p);
        greeting_session=p.power_session;
    }
    d1_scan_stats_t st;
    d1_scan_get_stats(&st);
    // A centred short message has no reason to swap buffers. Monitor actual frames.
    if (!p.ledpwr || !p.ina219 || p.arm_fb!=1 || p.pwr_pg!=1 || p.fault_count ||
        !st.running || st.faulted || st.refresh_hz!=200 || st.brightness!=(initial?0:screen_level()) ||
        (!initial && st.frames==previous_frames) ||
        !(automatic_text?cloud_screen(initial):fixed_greeting(initial)) ||
        !d1_power_keep_greeting(greeting_session)) {pause_or_stop();return;}
    previous_frames=st.frames;
    if (initial) {
        d1_display_status_t restored;
        d1_display_status(&restored);
        dim_prompt=intro_pending || show_clock || show_game || restored.overlay_busy || d1_setup_active();
        if (d1_scan_set_brightness(screen_level())!=ESP_OK) {stop_greeting();return;}
        d1_display_pause(false);
        greeting_active=true;
    }
}

// All physical UI transitions run under control, outside the display ISR.
// Hold brightness down until the first *committed* normal frame after a prompt.
static struct {
    d1_ui_kind_t kind;
    const char *text, *flash;
    unsigned value, short_seq, grant, mailbox_seq;
    int64_t intro, flash_until, check_cloud, completed_hold;
    bool waiting, seen_ap;
} panel;

static bool preload_ui(void)
{
    if (!intro_pending && show_game) {
        uint8_t frame[96];
        d1_game_draw(&game,(uint32_t)(esp_timer_get_time()/1000),frame);
        if (!d1_display_game(frame)) return false;
        panel.kind=D1_UI_GAME;
        panel_name=d1_game_screen(&game);
        clock_overlay=true;
        return true;
    }
    if (!intro_pending && !show_clock) return true;
    d1_ui_kind_t kind=intro_pending?D1_UI_BOOT:D1_UI_CLOCK;
    unsigned value=intro_pending?1:clock_value();
    if (!d1_display_ui(kind,NULL,NULL,value)) return false;
    panel.kind=kind;
    panel.value=value;
    panel_name=intro_pending?"boot":"clock";
    boot_step=intro_pending?1:0;
    clock_overlay=kind==D1_UI_CLOCK;
    return true;
}

static void clear_panel(void)
{
    mailbox_armed=false;
    clock_overlay=false;
    boot_step=0;
    d1_display_ui(D1_UI_NONE,NULL,NULL,0);
    panel.kind=D1_UI_NONE;
    panel_name="idle";
    preview_level=preview_challenge=0;
    bench_until=0;
    dim_prompt=false;
}
static void notice(const char *msg,int64_t now)
{
    panel.flash=msg;
    panel.flash_until=now+2000;
}
static const char *connection_state(const d1_network_status_t *net)
{
    if (!net->has_wifi) return "未配网";
    if (!net->connected) return "网断开";
    if (net->cloud_trial) return "连接中";
    if (!d1_store_bound()) return "未绑定";
    return net->subscribed?"云在线":"云未连";
}
// Three full-width glyphs fit the 48-column status overlay. The detailed
// diagnostic remains available in USB status and on the next setup page.
static const char *binding_notice(const char *why)
{
    if (!why) return "云未连";
    if (!strcmp(why,"save_failed")) return "未保存";
    if (!strcmp(why,"subscribe_failed")) return "订阅错";
    if (!strcmp(why,"credentials_refused") || !strcmp(why,"client_id_refused") ||
        !strcmp(why,"not_authorized")) return "认证错";
    if (!strcmp(why,"time_timeout")) return "校时慢";
    if (!strcmp(why,"link_lost")) return "网断开";
    if (strstr(why,"timeout")) return "云超时";
    if (!strcmp(why,"interrupted")) return "已退出";
    return "绑定错";
}
static void paint(d1_ui_kind_t kind,const char *label,const char *text,unsigned value)
{
    if (kind==D1_UI_NONE && panel.kind==kind) {
        if (dim_prompt) {
            d1_display_status_t d;
            d1_display_status(&d);
            if (d.overlay_busy || d.pending || d.committed_id!=d.content_id) return;
            if (!(automatic_text?cloud_screen(false):fixed_greeting(false)) ||
                !d1_power_keep_greeting(greeting_session)) {pause_or_stop();return;}
            dim_prompt=false;
            if (d1_scan_set_brightness(screen_level())!=ESP_OK) pause_or_stop();
        }
        return;
    }
    if (kind!=D1_UI_MAILBOX && kind==panel.kind && value==panel.value &&
        (kind!=D1_UI_TEXT || text==panel.text)) return;
    bool clock_now=kind==D1_UI_CLOCK;
    if (kind!=D1_UI_NONE && (!dim_prompt || clock_overlay!=clock_now)) {
        if (d1_scan_set_brightness(clock_now?preferences.bright:4)!=ESP_OK) {pause_or_stop();return;}
        dim_prompt=true;
        clock_overlay=clock_now;
    }
    if (!d1_display_ui(kind,text,NULL,value)) {pause_or_stop();return;}
    panel.kind=kind;
    panel.text=kind==D1_UI_TEXT?text:NULL;
    panel.value=value;
    panel_name=label;
    boot_step=kind==D1_UI_BOOT?(value>3?3:value):0;
}
static void game_paint(int64_t now)
{
    d1_pad_status_t pad={0};
    d1_pad_get(&pad);
    if (pad_losses!=pad.disconnects) {
        d1_game_tick(&game,(uint32_t)now,false,0);
        pad_losses=pad.disconnects;
    }
    bool was_done=d1_game_finished(&game);
    d1_game_tick(&game,(uint32_t)now,pad_requested && pad.connected,pad.buttons);
    if (!was_done && d1_game_finished(&game)) score_failed=false;
    // No frame may enter the scanner at the fixed greeting's 15/15 duty.
    if ((!dim_prompt || !clock_overlay) && d1_scan_set_brightness(preferences.bright)!=ESP_OK) {
        pause_or_stop();return;
    }
    dim_prompt=clock_overlay=true;
    uint8_t frame[96];
    d1_game_draw(&game,(uint32_t)now,frame);
    if (!d1_display_game(frame)) {pause_or_stop();return;}
    panel.kind=D1_UI_GAME;
    panel_name=d1_game_screen(&game);
    boot_step=0;
}

static void end_preview(void)
{
    if (!preview_level) return;
    if (d1_scan_set_brightness(4)!=ESP_OK) {pause_or_stop();return;}
    preview_level=preview_challenge=0;
    bench_until=0;
    dim_prompt=true;
    clock_overlay=false;
    d1_setup_view_t ap;
    d1_setup_view(&ap);
    if (ap.ready) paint(D1_UI_AP,"ap",ap.name,0);
    else paint(D1_UI_NONE,"idle",NULL,0);
    d1_wipe(&ap,sizeof(ap));
}
static void panel_tick(void)
{
    int64_t t=esp_timer_get_time()/1000;
    if (exit_at && t>=exit_at) {
        d1_setup_view_t session;
        d1_setup_view(&session);
        if (!session.ready || session.challenge!=exit_challenge ||
            d1_network_exit_ap()==ESP_OK) exit_at=0;
        d1_wipe(&session,sizeof(session));
    }
    if (!greeting_active) {
        // A routine dark interval for saving incoming text can retain an
        // outstanding join request. A power/USB pause or mode switch cannot.
        if (mailbox_requested && (!greeting_wait || !d1_power_wifi_allowed() ||
            d1_setup_active() || d1_ota_busy() || d1_ota_armed())) cancel_mailbox();
        if (pad_requested && (!greeting_wait || !d1_power_wifi_allowed() ||
            d1_setup_active() || d1_ota_busy() || d1_ota_armed())) pad_request(false);
        return;
    }
    // Detect pauses even between the periodic greeting supervisor checks,
    // before drawing a new overlay or restoring full text duty.
    d1_power_status_t p;
    d1_power_get_status(&p);
    if (retain_usb_pause(&p) || p.fault_latched || p.fault_count) {
        cancel_mailbox();
        pad_request(false);return;
    }
    d1_network_status_t net={0};
    d1_network_get_status(&net);
    d1_setup_view_t ap;
    d1_setup_view(&ap);
    if (preview_level) {
        cancel_mailbox();
        bool authorized=bench_until ? (t<bench_until && !net.clients && !ap.granted)
                                    : (ap.granted && ap.challenge==preview_challenge);
        if (ap.ready && authorized && !net.trial && net.hold_pct<12) {
            d1_wipe(&ap,sizeof(ap));return;
        }
        end_preview();
        if (!greeting_active) {d1_wipe(&ap,sizeof(ap));return;}
    }
    if (panel.grant!=ap.challenge) {
        panel.grant=ap.challenge;
        if (ap.granted && !exit_at) panel.flash_until=0;
    }
    if (intro_pending) {panel.intro=t;intro_pending=false;}
    unsigned clicks=net.short_seq-panel.short_seq;
    if (clicks) {
        if (mailbox_requested) {
            cancel_mailbox();
            --clicks; // the first short press only dismisses the private prompt
        }
        if (clicks && !ap.active && !panel.seen_ap && !net.trial) {
            unsigned old=show_game?2u:show_clock?1u:0u;
            unsigned next=(old+clicks%3u)%3u;
            show_game=next==2;
            show_clock=next==1;
            if (old==2 && !show_game) {
                d1_game_pause(&game);
                score_failed=false; // one retry on explicit departure
            }
            panel.check_cloud=panel.flash_until=panel.intro=0;
        }
        panel.short_seq=net.short_seq;
    }
    // Stop BLE before an AP takeover. A cancelled medium hold freezes
    // movement but does not discard the live radio connection.
    bool radio_game=show_game && !ap.active && !net.trial && p.wifi_allowed &&
        !local && !d1_ota_busy() && !d1_ota_armed() && net.mode && strcmp(net.mode,"ap");
    pad_request(radio_game && net.hold_pct<95);
    if (show_game && (!radio_game || net.hold_pct>=12 || t<panel.flash_until))
        d1_game_pause(&game);
    if (ap.active) {
        if (!panel.seen_ap && panel.kind==D1_UI_HOLD) panel.completed_hold=t+220;
        panel.intro=panel.check_cloud=0;
        panel.seen_ap=true;
    } else if (panel.seen_ap) {
        panel.seen_ap=false;
        panel.completed_hold=0;
    }
    if (net.trial || (net.last_trial && !strcmp(net.last_trial,"pending"))) {
        if (ap.active) panel.waiting=true;
    } else if (panel.waiting) {
        panel.waiting=false;
        const char *why=net.trial_reason?net.trial_reason:"";
        if (net.last_trial && !strcmp(net.last_trial,"saved")) {
            notice("已联网",t);
            panel.check_cloud=t+65000;
        } else notice(!strcmp(why,"wifi_auth")?"密码错":!strcmp(why,"no_ap")?"找不到":
                      !strcmp(why,"cancelled")?"已退出":!strcmp(why,"save_failed")?"未保存":"未连上",t);
    }
    if (panel.check_cloud && t>=panel.flash_until && !net.cloud_trial &&
        (net.subscribed || !d1_store_bound() || t>=panel.check_cloud ||
         (net.cloud_result && !strcmp(net.cloud_result,"failed")))) {
        notice(net.cloud_result && !strcmp(net.cloud_result,"failed")?
               binding_notice(net.binding_error):connection_state(&net),t);
        panel.check_cloud=0;
    }
    if (panel.intro && t-panel.intro>=3300) panel.intro=0;
    bool can_join=d1_mailbox_enabled() && !local && !show_game && !show_clock &&
        !panel.intro && !panel.waiting && t>=panel.flash_until && !ap.active &&
        !net.trial && !net.cloud_trial && net.mode && strcmp(net.mode,"ap") &&
        p.wifi_allowed && p.ledpwr && !d1_ota_busy() && !d1_ota_armed();
    bool released=net.mailbox_seq!=panel.mailbox_seq;
    panel.mailbox_seq=net.mailbox_seq;
    if (!can_join || net.hold_pct>=100) cancel_mailbox();
    else {
        // Require a physical hold observed during ordinary playback. A key
        // released while dark, booting or in a game cannot trigger a later code.
        if (released && mailbox_armed && !net.hold_pct) {
            d1_mailbox_request();
            mailbox_requested=true;
        }
        mailbox_armed=net.mailbox_window || (net.hold_pct>=12 && net.hold_pct<80);
    }
    if (t<panel.completed_hold)
        paint(D1_UI_HOLD,"hold",NULL,100);
    else if (can_join && net.mailbox_window)
        paint(D1_UI_TEXT,"hold","松手",0);
    else if (can_join && net.hold_pct>=12 && net.hold_pct<30)
        paint(D1_UI_TEXT,"hold","按2秒",0);
    else if (!ap.active && net.hold_pct>=12 && net.hold_pct<100)
        paint(D1_UI_HOLD,"hold",NULL,net.hold_pct);
    else if (panel.waiting || (ap.active && !ap.ready))
        paint(D1_UI_WAIT,"wait",NULL,0);
    else if (panel.flash && t<panel.flash_until)
        paint(D1_UI_TEXT,"status",panel.flash,0);
    else if (ap.ready)
        paint(D1_UI_AP,"ap",ap.name,0);
    else if (panel.intro) {
        unsigned step=1+(unsigned)((t-panel.intro)/1100);
        if (step==3 && !net.connected) step=4;
        paint(D1_UI_BOOT,"boot",NULL,step);
    } else if (show_game)
        game_paint(t);
    else if (show_clock)
        paint(D1_UI_CLOCK,"clock",NULL,clock_value());
    else if (mailbox_requested) {
        char prompt[7]={0};
        if (d1_mailbox_overlay(prompt)) {
            prompt[6]=0;
            paint(D1_UI_MAILBOX,"mailbox",prompt,0);
        } else {
            mailbox_requested=false;
            paint(D1_UI_NONE,"idle",NULL,0);
        }
        d1_wipe(prompt,sizeof(prompt));
    } else
        paint(D1_UI_NONE,"idle",NULL,0);
    d1_wipe(&ap,sizeof(ap));
}


// The HTTP server has already verified the current session token.
// Re-check the same challenge after acquiring the controller mutex.
size_t d1_control_play(char *out,size_t cap)
{
    if (!out || !cap || !control || xSemaphoreTake(control,pdMS_TO_TICKS(300))!=pdTRUE) return 0;
    int n=snprintf(out,cap,"{\"ok\":true,\"bright\":%u,\"speed\":%u,\"right\":%s,"
        "\"force\":%s,\"preview\":%s,\"source\":\"%s\"}",preferences.bright,preferences.speed,
        tf(preferences.right),tf(preferences.force),tf(preview_level!=0),source);
    xSemaphoreGive(control);
    return n>0 && (size_t)n<cap?(size_t)n:0;
}

static const char *nearby_apply(const char *action,const uint8_t *data,size_t len,
                                unsigned *repl,unsigned challenge,bool wired)
{
    d1_setup_view_t ap;
    d1_setup_view(&ap);
    d1_network_status_t net={0};
    d1_network_get_status(&net);
    bool allowed=ap.active && ap.ready && (wired?
        (!ap.granted && !net.clients && (!preview_level || bench_until)):
        (ap.granted && ap.challenge==challenge));
    d1_wipe(&ap,sizeof(ap));
    if (!allowed) return "unauthorized";
    if (!net.mode || strcmp(net.mode,"ap") || net.trial || net.hold_pct>=12 ||
        exit_at || d1_ota_busy()) return "busy";
    int64_t now=esp_timer_get_time(), t=now/1000;
    bool preview=!strcmp(action,"preview"),save=!strcmp(action,"save");
    if (!preview && !save) {
        if (len || (strcmp(action,"restore") && (wired || strcmp(action,"exit"))))
            return "invalid_settings";
        end_preview();
        if (!strcmp(action,"exit")) {
            exit_at=t+1500;exit_challenge=challenge;
            notice("已退出",t);
        }
        return NULL;
    }
    if (save && wired) return "unauthorized";
    if (!data || len<4 || len>4+D1_RENDER_MAX_TEXT || data[2]>1 || data[3]>1)
        return "invalid_settings";
    d1_play_t p={data[0],data[1],data[2]!=0,data[3]!=0};
    if (!d1_play_valid(&p)) return "invalid_settings";
    if (!boot_ok || !storage_ok || !d1_power_wifi_allowed()) return "power_denied";
    if (!greeting_active || local || (queued_len && !mailbox_failures)) return "not_ready";
    if (!d1_power_keep_greeting(greeting_session)) return "power_denied";
    uint8_t clean[D1_RENDER_MAX_TEXT];
    size_t n=0;
    if (len>4 && d1_render_normalize(clean,&n,data+4,len-4,repl)!=D1_RENDER_OK) {
        d1_wipe(clean,sizeof(clean));return "invalid_text";
    }
    const uint8_t *msg=n?clean:NULL;
    const char *why=NULL;
    if (preview) {
        // Never display arbitrary pixels at the factory greeting's full duty.
        unsigned old=screen_level();
        if (d1_scan_set_brightness(p.bright)!=ESP_OK) why="power_denied";
        else if (!d1_display_preview(msg,n,&p)) {
            if (d1_scan_set_brightness(old)!=ESP_OK) stop_greeting();
            why="not_ready";
        } else {
            preview_level=p.bright;preview_challenge=challenge;
            bench_until=wired?t+8000:0;
            panel.kind=D1_UI_PREVIEW;panel_name="preview";
            clock_overlay=false;panel.flash_until=0;
            dim_prompt=true;
        }
    } else {
        bool same=!unsaved_message && d1_store_play_same(msg,n,&p,true);
        // Never combine a failed cloud write with an older stored message.
        if (unsaved_message && !n) why="save_failed";
        else if (!same && last_save && now-last_save<3000000) why="busy";
        else if (!same && !storage_stop()) why="power_denied";
        else if (!same && !d1_store_play(msg,n,&p,true)) {
            notice("未保存",t);why="save_failed";
        } else {
            if (same) end_preview();
            else {
                last_save=esp_timer_get_time();
                preferences=p;tuned=true;unsaved_message=false;
                if (n) {
                    if (mailbox_failures) clear_queued_text();
                    mailbox_id=0;
                    // Already normalized and validated against the same font.
                    if (d1_display_incoming(msg,n,&p)) {stop_greeting();why="not_ready";}
                    else {automatic_text=true;source="nearby";d1_display_pause(true);}
                }
            }
            if (!why) {
                pad_request(false);
                show_game=show_clock=false;
                exit_at=esp_timer_get_time()/1000+1500;exit_challenge=challenge;
                notice("已保存",exit_at-1500);
            }
        }
    }
    d1_wipe(clean,sizeof(clean));
    return why;
}
const char *d1_control_nearby(const char *action,const uint8_t *data,size_t len,unsigned *repl)
{
    if (!action || !repl) return "invalid_settings";
    *repl=0;
    d1_setup_view_t ap;
    d1_setup_view(&ap);
    unsigned challenge=ap.challenge;
    bool granted=ap.granted && ap.ready;
    d1_wipe(&ap,sizeof(ap));
    if (!granted) return "unauthorized";
    if (!control || xSemaphoreTake(control,pdMS_TO_TICKS(300))!=pdTRUE) return "busy";
    const char *why=nearby_apply(action,data,len,repl,challenge,false);
    xSemaphoreGive(control);
    return why;
}

// USB-only, fixed nonpersistent fixtures for the B01 bench. A connected
// phone, button hold, session closure or 8 s timeout withdraws the fixture.
static void wired_preview(const char *arg)
{
    static const uint8_t a[]="\010\036\000\000欢迎",b[]="\002\036\000\000欢迎",
        c[]="\005\074\000\000欢迎您进入AI时代",d[]="\004\170\001\001欢迎";
    const uint8_t *data=NULL;
    size_t len=0;
    if (!strcmp(arg,"short")) {data=a;len=sizeof(a)-1;}
    else if (!strcmp(arg,"dim")) {data=b;len=sizeof(b)-1;}
    else if (!strcmp(arg,"long")) {data=c;len=sizeof(c)-1;}
    else if (!strcmp(arg,"right")) {data=d;len=sizeof(d)-1;}
    else if (strcmp(arg,"restore")) {fail("nearby","invalid_settings");return;}
    unsigned replaced=0;
    const char *why=nearby_apply(data?"preview":"restore",data,len,&replaced,0,true);
    start("nearby",why);
    put("\"preview\":%s,\"bright\":%u",tf(preview_level!=0),preview_level);
    finish();
}

// Only USB. Decode six NUL-terminated fields; never echo, log or retain the transport buffer.
static void provision(const char *arg, bool uid)
{
    const char *command=uid?"provision_uid":"provision";
    uint8_t raw[422]={0};
    d1_network_config_t cfg={0};
    char *fields[]={cfg.ssid,cfg.password,cfg.host,cfg.topic,cfg.appid,cfg.secret};
    const size_t limits[]={sizeof(cfg.ssid),sizeof(cfg.password),sizeof(cfg.host),sizeof(cfg.topic),sizeof(cfg.appid),sizeof(cfg.secret)};
    size_t n=0,pos=0;
    const char *why="invalid_profile";
    d1_power_status_t p;
    d1_power_get_status(&p);
    if (http_target || !boot_ok || !storage_ok || p.usb_state!=D1_USB_ACTIVE || !p.wifi_allowed ||
        d1_ota_busy() || d1_display_local_busy() || (p.ledpwr && !greeting_active)) {
        why="not_available"; goto done;
    }
    if (!*arg || mbedtls_base64_decode(raw,sizeof(raw),&n,(const uint8_t *)arg,strlen(arg))) goto done;
    for (unsigned i=0;i<6;i++) {
        const uint8_t *end=memchr(raw+pos,0,n-pos);
        if (!end || (size_t)(end-raw-pos)>=limits[i]) goto done;
        memcpy(fields[i],raw+pos,end-raw-pos);
        pos=(size_t)(end-raw)+1;
    }
    if (uid) {
        if (*cfg.appid || strlen(cfg.secret)!=32) goto done;
        memcpy(cfg.uid,cfg.secret,32);
        d1_wipe(cfg.secret,sizeof(cfg.secret));
    }
    if (n!=pos || !*cfg.ssid || !d1_network_config_valid(&cfg)) goto done;
    why="wifi_denied";
    if (storage_stop()) {
        // Keep the panel safely blank through the first Wi-Fi radio calibration.
        if (resume_session) resume_before=esp_timer_get_time()+40000000;
        if (d1_store_usb(&cfg)==ESP_OK) why=NULL;
    }
done:
    d1_wipe(raw,sizeof(raw));
    d1_wipe(&cfg,sizeof(cfg));
    if (why) fail(command,why);
    else {start(command,NULL); put("\"trial\":true"); finish();}
}

static void dispatch(char *line)
{
    char *cmd=line;
    char *arg=strchr(line,' ');
    if (arg) *arg++=0; else arg=line+strlen(line);
    bool alone=!*arg;
    unsigned value=0;
    if (!strcmp(cmd,"status") && alone) {status(cmd);return;}
    if (!strcmp(cmd,"fps") && alone) {fps();return;}
    if (!strcmp(cmd,"fb") && alone) {feedback();return;}
    if (!strcmp(cmd,"pad") && !http_target) {
        if (alone) {
            start(cmd,NULL);game_fields(true);finish();
        } else if (!strcmp(arg,"forget") && pad_requested && !pad_dark && show_game &&
                   !d1_setup_active() && !d1_ota_busy() && greeting_active &&
                   d1_power_wifi_allowed() && d1_pad_forget()) {
            d1_game_pause(&game);
            start(cmd,NULL);put("\"queued\":true");finish();
        } else fail(cmd,"pad_denied");
        return;
    }
    if (!strcmp(cmd,"usb") && (!strcmp(arg,"suspend-test") || !strcmp(arg,"storage-test"))) {
        bool during_save=!strcmp(arg,"storage-test");
        d1_network_status_t net={0};
        d1_network_get_status(&net);
        bool ok=!http_target && boot_ok && greeting_active && !d1_ota_busy() &&
            !d1_setup_active() && !queued_len && !net.trial && !net.cloud_trial &&
            net.mode && !strcmp(net.mode,"sta") && !net.hold_pct &&
            (!strcmp(panel_name,"idle") || !strcmp(panel_name,"clock") || panel.kind==D1_UI_GAME) &&
            esp_timer_get_time()>10000000;
        if (ok && during_save) {
            // Wired-only reproduction. Exercise the exact quiesce path,
            // without invoking NVS or changing any user configuration.
            ok=d1_power_test_storage_suspend() && !storage_stop();
            d1_power_status_t after;
            d1_power_get_status(&after);
            ok=ok && after.usb_paused && greeting_wait && !after.fault_count;
        } else if (ok) ok=d1_power_test_suspend();
        start("usb",ok?NULL:"test_denied");finish();return;
    }
    if (!http_target && !strcmp(cmd,"nearby")) {wired_preview(arg);return;}
    if (!strcmp(cmd,"provision")) {provision(arg,false);return;}
    if (!strcmp(cmd,"provision_uid")) {provision(arg,true);return;}
    if (!strcmp(cmd,"wifi") && !alone && !http_target && boot_ok && !d1_ota_busy()) {
        esp_err_t rc=!strcmp(arg,"ap")?d1_network_enter_ap():
            !strcmp(arg,"sta")?d1_network_exit_ap():!strcmp(arg,"off")?d1_network_off():ESP_ERR_INVALID_ARG;
        start("wifi",rc==ESP_OK?NULL:"wifi_denied");network_fields(false);finish();return;
    }
    if (greeting_wait || greeting_active) {
        if ((!strcmp(cmd,"ledpwr") && !strcmp(arg,"off")) ||
            (!strcmp(cmd,"bright") && !strcmp(arg,"0")) || (!strcmp(cmd,"reboot") && alone)) {
            stop_greeting();
        } else if (!alone || (strcmp(cmd,"power") && strcmp(cmd,"wifi") && strcmp(cmd,"ota"))) {
            fail(cmd,"stop_autoplay_first");return;
        }
    }
    // High duty is limited to a wired, local bench scene. Finish it by blanking.
    d1_scan_stats_t bench;
    d1_scan_get_stats(&bench);
    if (bench.brightness==15 && !(alone && (!strcmp(cmd,"ota") || !strcmp(cmd,"wifi"))) &&
        strcmp(cmd,"power") && strcmp(cmd,"bright") &&
        !( !strcmp(cmd,"ledpwr") && !strcmp(arg,"off") )) {
        fail(cmd,"blank_first");return;
    }
    if (!strcmp(cmd,"test") || !strcmp(cmd,"text") || !strcmp(cmd,"mode") ||
        !strcmp(cmd,"scroll") || !strcmp(cmd,"ledpwr")) demo_candidate=false;
    if (d1_ota_busy() && strcmp(cmd,"power") && strcmp(cmd,"ota")) {
        fail("protocol","updating");return;
    }
    if (!strcmp(cmd,"ledpwr")) {
        d1_ota_cancel();
        supply(arg);
        return;
    }
    if (!strcmp(cmd,"selftest") && alone) {diagnostic();return;}
    if (!strcmp(cmd,"dbgpin")) {
        const char *err=d1_scan_set_dbgpin(arg);
        if (err) {fail(cmd,err);return;}
        start(cmd,NULL);put("\"dbgpin\":\"%s\"",d1_scan_dbgpin());finish();return;
    }
    if (!strcmp(cmd,"mode") && (!strcmp(arg,"cloud") || !strcmp(arg,"local"))) {
        if (!strcmp(arg,"cloud") && !greeting_wait && !greeting_active) {
            fail(cmd,"reboot_required");return;
        }
        if (d1_display_restore()) {fail(cmd,"busy");return;}
        local=!strcmp(arg,"local");
        source=local?"local":"cloud";
        start(cmd,NULL);put("\"source\":\"%s\"",source);finish();return;
    }
    // Physical USB only. Installs a board identity, never a WeChat membership.
    if (!strcmp(cmd,"mailbox") && !http_target) {
        d1_power_status_t state;
        d1_power_get_status(&state);
        d1_network_status_t net={0};
        d1_network_get_status(&net);
        bool ok=boot_ok && storage_ok && !d1_ota_busy() && !d1_ota_armed() &&
            state.usb_state==D1_USB_ACTIVE && state.wifi_allowed && !state.ledpwr &&
            !state.display_arm && !state.fault_count && !state.fault_latched &&
            state.pwr_pg==1 && !strcmp(state.power_state,"off") && net.mode &&
            !strcmp(net.mode,"off") && !net.trial && !net.cloud_trial && d1_mailbox_provision(arg);
        if (!ok) { fail("mailbox","mailbox_rejected"); return; }
        start("mailbox",NULL); put("\"restart_required\":true"); finish(); return;
    }
    if (!strcmp(cmd,"pair")) {
        d1_power_status_t state;
        d1_power_get_status(&state);
        d1_network_status_t net={0};
        d1_network_get_status(&net);
        bool ok=storage_ok && !state.ledpwr && !state.fault_latched && !state.display_arm
            && state.pwr_pg==1 && !strcmp(state.power_state,"off")
            && net.mode && !strcmp(net.mode,"off") && !net.trial && boot_ok
            && strlen(arg)==53 && d1_network_pause_for_pairing() && d1_store_pair(arg);
        if (!ok) {fail("pair","pair_rejected");return;}
        start("pair",NULL);put("\"paired\":true,\"restart_required\":true");finish();return;
    }
    if (!strcmp(cmd,"wifi")) {
        esp_err_t rc=ESP_OK;
        if (!alone && !boot_ok) {fail(cmd,"boot_checks_failed");return;}
        if (!strcmp(arg,"ap")) rc=d1_network_enter_ap();
        else if (!strcmp(arg,"sta")) {d1_ota_cancel();rc=d1_network_exit_ap();}
        else if (!alone) {fail(cmd,"expected ap/sta");return;}
        start(cmd,rc==ESP_OK?NULL:"wifi_denied");
        network_fields(false);finish();return;
    }
    if (!strcmp(cmd,"ota") && !alone) {
        if (!strcmp(arg,"cancel")) d1_ota_cancel();
        else if (strncmp(arg,"arm ",4) || !boot_ok || !d1_ota_arm(arg+4)) {
            fail(cmd,"ota_denied");return;
        }
        start(cmd,NULL);put("\"armed\":%s",tf(d1_ota_armed()));finish();return;
    }
    if (!strcmp(cmd,"help") && alone) {
        start(cmd,NULL);
        put("\"commands\":[\"help\",\"status\",\"power\",\"ledpwr\",\"fps\",\"fb\",\"test\","
            "\"bright\",\"refresh\",\"la\",\"text\",\"scroll\",\"pause\",\"resume\",\"log\",\"ota\",\"reboot\",\"pair\",\"mode\",\"selftest\",\"dbgpin\",\"wifi\"]");
    } else if (!strcmp(cmd,"power") && alone) {
        d1_power_status_t p;
        d1_power_get_status(&p); start(cmd,NULL); power_fields(&p,true);
    } else if (!strcmp(cmd,"ota") && alone) {
        const esp_partition_t *slot=esp_ota_get_running_partition();
        const esp_partition_t *next=esp_ota_get_next_update_partition(NULL);
        esp_ota_img_states_t state;
        start(cmd,NULL);
        put("\"running\":\"%s\",\"next\":\"%s\",\"state\":",slot?slot->label:"",next?next->label:"");
        if (slot && esp_ota_get_state_partition(slot,&state)==ESP_OK && state!=ESP_OTA_IMG_UNDEFINED)
            put("%d",(int)state);
        else put("null");
        put(",\"upload_enabled\":%s",tf(d1_ota_armed() && d1_power_ota_allowed()));
    } else if (!strcmp(cmd,"log")) {
        static const char *const levels[]={"none","error","warn","info","debug"};
        int level=0;
        while (level<5 && strcmp(arg,levels[level])) level++;
        if (level==5) {fail(cmd,"invalid level");return;}
        // Never enable request header, radio or TLS debug traces via this command.
        esp_log_level_set("*",level>ESP_LOG_WARN?ESP_LOG_WARN:(esp_log_level_t)level);
        esp_log_level_set("wifi",ESP_LOG_NONE);
        esp_log_level_set("wifi_init",ESP_LOG_NONE);
        esp_log_level_set("wifi_prov",ESP_LOG_NONE);
        esp_log_level_set("d1",(esp_log_level_t)level);
        start(cmd,NULL); put("\"level\":\"%s\"",levels[level]);
    } else if (!strcmp(cmd,"test") || !strcmp(cmd,"text")) {
        bool test=!strcmp(cmd,"test");
        unsigned replacements=0;
        if (!test) {
            size_t size=0;
            d1_render_result_t rc=d1_render_normalize((uint8_t *)arg,&size,(const uint8_t *)arg,
                                                      strlen(arg),&replacements);
            if (rc!=D1_RENDER_OK) { fail(cmd,d1_render_reason(rc)); return; }
            arg[size]=0; // In-place normalization never expands the payload.
        }
        const char *why=test?d1_display_test(arg):d1_display_text(arg);
        if (why) {fail(cmd,why);return;}
        d1_display_status_t d; d1_display_status(&d);
        start(cmd,NULL);
        if (!test) { local_scene(); put("\"replaced\":%u,",replacements); }
        demo_candidate=test && !http_target && local &&
            (!strcmp(arg,"pixel 0 0") || !strcmp(arg,"row 0") || !strcmp(arg,"border"));
        // Pattern names consist only of accepted ASCII tokens and digits.
        if (test) put("\"pattern\":\"%s\",",arg);
        put("\"width\":%u,\"on_count\":%u,\"mode\":\"%s\"",d.width,d.on_count,d.mode);
    } else if (!strcmp(cmd,"scroll")) {
        char *save=NULL, *speed=strtok_r(arg," ",&save);
        if (!number(speed,120,&value) || value<30) {fail(cmd,"speed 30..120");return;}
        char *dir=strtok_r(NULL," ",&save);
        bool right=dir && !strcmp(dir,"right");
        if (dir && (!strcmp(dir,"left") || right)) dir=strtok_r(NULL," ",&save);
        if (dir && (strcmp(dir,"force") || strtok_r(NULL," ",&save))) {fail(cmd,"invalid scroll");return;}
        d1_display_status_t prior;
        d1_display_status(&prior);
        uint8_t expected[96];
        demo_candidate=!http_target && local && !right && dir && !strcmp(prior.mode,"static") &&
            prior.width==32 && d1_render_welcome(expected) && !memcmp(prior.frame,expected,96);
        d1_display_motion(value,right,dir!=NULL); d1_store_changed();
        start(cmd,NULL);
        put("\"speed\":%u,\"dir\":\"%s\",\"force\":%s",value,right?"right":"left",tf(dir!=NULL));
    } else if ((!strcmp(cmd,"pause") || !strcmp(cmd,"resume")) && alone) {
        bool pause=!strcmp(cmd,"pause");
        d1_display_pause(pause);
        start(cmd,NULL); put("\"paused\":%s",tf(pause));
    } else if (!strcmp(cmd,"bright")) {
        char *force=strchr(arg,' ');
        if (force) *force++=0;
        if (!number(arg,15,&value) || (force && strcmp(force,"force"))) {fail(cmd,"invalid brightness");return;}
        if (value>8) {
            d1_display_status_t d;
            d1_display_status(&d);
            d1_network_status_t net={0};
            d1_network_get_status(&net);
            if (value!=15 || !force || http_target || !boot_ok || !local || !demo_candidate ||
                !net.mode || strcmp(net.mode,"off") || bench.brightness!=0 ||
                bench.refresh_hz!=200 || !bench.running || bench.faulted ||
                d.overlay_busy || d.on_count>124 || d.content_id!=d.committed_id || d.pending || d.selftest) {
                fail(cmd,"brightness_locked"); return;
            }
        }
        d1_power_status_t p;
        d1_power_get_status(&p);
        if ((value && !p.ledpwr) || d1_scan_set_brightness(value)!=ESP_OK) {fail(cmd,"not_authorized");return;}
        d1_store_changed();
        start(cmd,NULL); put("\"bright\":%u",value);
    } else if (!strcmp(cmd,"refresh")) {
        if (!number(arg,400,&value) || value<100 || d1_scan_set_refresh((uint16_t)value)!=ESP_OK) {
            fail(cmd,"refresh 100..400");return;
        }
        d1_store_changed();
        start(cmd,NULL); put("\"refresh_hz\":%u",value);
    } else if (!strcmp(cmd,"la")) {
        bool on=!strcmp(arg,"on");
        if ((!on && strcmp(arg,"off")) || d1_scan_set_la(on)!=ESP_OK) {fail(cmd,"expected on/off");return;}
        start(cmd,NULL); put("\"spi_hz\":%u",on?2000000u:10000000u);
    } else if (!strcmp(cmd,"reboot") && alone) {
        if (d1_power_request(false)!=ESP_OK) {fail(cmd,"shutdown_failed");return;}
        start(cmd,NULL); put("\"reboot\":true"); reboot_requested=true;
    } else {
        const char *const future[]={"nvs_reset"};
        for (unsigned i=0;i<sizeof(future)/sizeof(future[0]);i++)
            if (!strcmp(cmd,future[i])) {fail(future[i],"not implemented");return;}
        fail("protocol","invalid command or arguments");return;
    }
    finish();
}

bool d1_console_init(void)
{
    control=xSemaphoreCreateMutex();
    if (!control) return false;
    usb_serial_jtag_driver_config_t config={.tx_buffer_size=8192,.rx_buffer_size=2048};
    if (usb_serial_jtag_driver_install(&config)!=ESP_OK) return false;
    usb_serial_jtag_vfs_use_driver();
    return true;
}

static void consume(uint8_t c)
{
    // One extra byte allows a just-over-limit diagnostic rather than truncation.
    static char line[sizeof("text ") + D1_RENDER_MAX_TEXT + 1];
    static unsigned pos;
    static bool invalid,cr;
    if (c=='\n') {
        if (invalid) fail("protocol","invalid or oversized line");
        else if (pos) {line[pos]=0; dispatch(line);}
        d1_wipe(line,sizeof(line));
        pos=0; invalid=false; cr=false;
    } else if (cr) invalid=true;
    else if (c=='\r') cr=true;
    else if (c<0x20 || c==0x7f || pos>=sizeof(line)-1 ||
             (pos>=591 && memcmp(line,"text ",5))) invalid=true;
    else if (!invalid) line[pos++]=(char)c;
}

void d1_console_run(bool ok, bool nvs_ok, bool scan_ok, bool power_ok)
{
    scanner_init=scan_ok;
    power_init=power_ok;
    boot_ok=ok;
    storage_ok=nvs_ok;
    uint16_t best[D1_GAME_COUNT];
    for (unsigned i=0;i<D1_GAME_COUNT;++i) best[i]=d1_store_game_best(i);
    d1_game_init(&game,best,(uint32_t)esp_timer_get_time()^0x92bc341du);
    pad_ok=ok && nvs_ok && d1_pad_init();
    xSemaphoreTake(control,portMAX_DELAY);
    esp_reset_reason_t rr=esp_reset_reason();
    if (ok && nvs_ok && scan_ok && power_ok && 
        (rr==ESP_RST_POWERON || rr==ESP_RST_EXT || rr==ESP_RST_SW || rr==ESP_RST_USB) &&
        (d1_store_restored() || !d1_display_bitmap(GREETING_WIDTH,reference,sizeof(reference)))) {
        automatic_text=d1_store_restored();
        intro_pending=true;
        local=false;
        preferences=d1_store_prefs();
        tuned=d1_store_has_prefs();
        source=automatic_text?(d1_store_phone_text()?"nearby":"saved"):"autoplay";
        (void)d1_display_play(&preferences,true);
        greeting_next=esp_timer_get_time()+1300000;
        greeting_wait=true;
    }
    status("boot");
    xSemaphoreGive(control);
    for (;;) {
        uint8_t rx[64];
        int got=usb_serial_jtag_read_bytes(rx,sizeof(rx),pdMS_TO_TICKS(20));
        xSemaphoreTake(control,portMAX_DELAY);
        if (got>0) d1_scan_mark("console",true);
        for (int i=0;i<got && !reboot_requested;i++) consume(rx[i]);
        if (got>0) d1_scan_mark("console",false);
        d1_wipe(rx,sizeof(rx));
        save_inbox();
        greeting_tick();
        panel_tick();
        events();

        xSemaphoreGive(control);
        if (reboot_requested || d1_ota_reboot_due()) {
            usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(250));
            esp_restart();
        }
    }
}

// Both transports use the same ordered inbox. Assign the mailbox receipt
// before unlocking so an intervening MQTT update cannot acquire its identity.
static const char *receive_text(const uint8_t *msg,size_t len,uint32_t *accepted)
{
    if (!control || xSemaphoreTake(control,pdMS_TO_TICKS(100))!=pdTRUE) return "busy";
    const char *why=NULL;
    d1_power_status_t power;
    d1_power_get_status(&power);
    if (!msg || !len) why="empty";
    else if (len>sizeof(queued_text)) why="too_long";
    else if (!boot_ok || !power.wifi_allowed || power.usb_paused ||
             power.fault_count || power.fault_latched) why="power_denied";
    else if (local) why="local_mode";
    else if (d1_ota_busy()) why="updating";
    else if (!(greeting_active || greeting_wait)) why="display_off";
    else {
        // Reduce PWM before a non-reference frame can enter the active scanner.
        bool lower=greeting_active && !automatic_text && !dim_prompt;
        if (lower && d1_scan_set_brightness(preferences.bright)!=ESP_OK) why="brightness_locked";
        else {
            why=d1_display_incoming(msg,len,&preferences);
            if (!why) {
                mailbox_id=0;
                if (accepted) {
                    d1_display_status_t d;
                    d1_display_status(&d);
                    *accepted=mailbox_id=d.incoming_id;
                }
                automatic_text=true;
                source="cloud";
                if (greeting_wait) d1_display_pause(true);
                int64_t verify_at=esp_timer_get_time()+100000;
                if (greeting_active && verify_at<greeting_next) greeting_next=verify_at;
                clear_queued_text();
                unsaved_message=false;
                if (!d1_store_play_same(msg,len,&preferences,false)) {
                    memcpy(queued_text,msg,len);
                    queued_len=len;
                    int64_t now=esp_timer_get_time();
                    save_at=last_save && now<last_save+3000000 ? last_save+3000000 : now;
                    if (!show_game && save_at==now) d1_display_pause(true);
                }
            } else if (lower && d1_scan_set_brightness(screen_level())!=ESP_OK) pause_or_stop();
        }
    }
    xSemaphoreGive(control);
    return why;
}

const char *d1_cloud_receive(const uint8_t *msg,size_t len)
{
    return receive_text(msg,len,NULL);
}

const char *d1_mailbox_accept(const uint8_t *msg,size_t len,uint32_t *accepted)
{
    if (!accepted) return "argument";
    *accepted=0;
    uint8_t clean[D1_RENDER_MAX_TEXT];
    size_t n=0;
    unsigned replaced=0;
    d1_render_result_t rc=d1_render_normalize(clean,&n,msg,len,&replaced);
    const char *why=rc==D1_RENDER_OK ? receive_text(clean,n,accepted) : d1_render_reason(rc);
    d1_wipe(clean,sizeof(clean));
    return why;
}

void d1_mailbox_receipt(uint32_t accepted,bool *shown,bool *saved)
{
    if (shown) *shown=false;
    if (saved) *saved=false;
    if (!accepted || !control || xSemaphoreTake(control,pdMS_TO_TICKS(100))!=pdTRUE) return;
    d1_display_status_t d;
    d1_display_status(&d);
    if (accepted==mailbox_id && d.incoming_id==accepted && automatic_text && !local && d.cloud) {
        // A dark save restarts playback with a new scan ID. Confirm the
        // original message first, then the current *base* frame's commit.
        // An overlay may have committed with the very same scan ID.
        if (saved) *saved=storage_ok && !queued_len && !unsaved_message &&
            d1_store_restored() && !d1_store_phone_text();
        if (shown && greeting_active && !greeting_wait && !show_clock && !show_game &&
            !intro_pending && !dim_prompt && !preview_level && panel.kind==D1_UI_NONE &&
            !d.overlay_busy && !d.pending && !d.paused && !d.selftest &&
            d.content_id && d.content_id==d.committed_id) {
            d1_scan_stats_t st;
            d1_power_status_t p;
            d1_scan_get_stats(&st);
            d1_power_get_status(&p);
            *shown=boot_ok && scanner_init && power_init && !d1_ota_busy() &&
                p.ledpwr && !p.usb_paused && !p.fault_latched && !p.fault_count &&
                p.power_session==greeting_session && p.arm_fb==1 && p.pwr_pg==1 &&
                st.running && !st.faulted && st.brightness && st.brightness<=8;
        }
    }
    xSemaphoreGive(control);
}

bool d1_http_command(char *line,char *out,size_t n)
{
    if (n<sizeof(response) || !control ||
        xSemaphoreTake(control,pdMS_TO_TICKS(300))!=pdTRUE) return false;
    out[0]=0;
    http_target=out;
    dispatch(line);
    http_target=NULL;
    xSemaphoreGive(control);
    return out[0]!=0;
}
const char *d1_http_bitmap(const uint8_t *data,size_t bytes,const d1_scroll_params_t *p)
{
    if (!control || xSemaphoreTake(control,pdMS_TO_TICKS(300))!=pdTRUE) return "busy";
    d1_scan_stats_t st;
    d1_scan_get_stats(&st);
    if (greeting_wait || greeting_active || st.brightness==15) {xSemaphoreGive(control);return "blank_first";}
    demo_candidate=false;
    const char *err=d1_display_bitmap(p->width,data,bytes);
    if (!err) {
        d1_display_motion(p->speed,p->right,p->force);
        local_scene();
    }
    xSemaphoreGive(control);
    return err;
}
