// Exercises the real setup state machine without a radio or stored credentials.
// No snapshots or diagnostics of the phone token, PIN or hotspot passphrase.
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int esp_err_t, portMUX_TYPE, esp_event_base_t;
enum { ESP_OK=0, ESP_FAIL=-1, ESP_ERR_INVALID_STATE=2, ESP_ERR_INVALID_ARG,
       ESP_ERR_NO_MEM, ESP_MAC_WIFI_SOFTAP, WIFI_EVENT, WIFI_EVENT_SCAN_DONE };
#define portMUX_INITIALIZER_UNLOCKED 0
static int nesting;
#define portENTER_CRITICAL(m) assert(!nesting++ && !(*(m))++)
#define portEXIT_CRITICAL(m) assert(--nesting==0 && --(*(m))==0)
#include "network_validator.inc"
#include "d1_policy.c"
#include "d1_setup.h"
#include "d1_store.h"

static int64_t test_ms=100000;
static int64_t esp_timer_get_time(void) { return test_ms*1000; }
static bool entropy, radio;
static void bootloader_random_enable(void) { assert(!entropy && !nesting); entropy=true; }
static void bootloader_random_disable(void) { assert(entropy && !nesting); entropy=false; }
// Deterministic fixture. No hardware RNG or connection to a real network.
static void esp_fill_random(void *out,size_t n)
{
    static unsigned counter;
    uint8_t *p=out;
    assert(!nesting && (entropy || radio));
    for (size_t i=0;i<n;++i) p[i]=(uint8_t)(17*++counter);
}
typedef void (*esp_event_handler_t)(void *,esp_event_base_t,int32_t,void *);
static esp_event_handler_t scan_handler;
static void *handler_ctx;
static esp_err_t esp_event_handler_register(esp_event_base_t base,int32_t type,esp_event_handler_t fn,void *arg)
{
    assert(!nesting && base==WIFI_EVENT && type==WIFI_EVENT_SCAN_DONE && fn);
    scan_handler=fn;
    handler_ctx=arg;
    return ESP_OK;
}
typedef struct { uint32_t status; uint8_t number,scan_id; } wifi_event_sta_scan_done_t;
typedef struct {
    uint8_t channel;
    bool show_hidden;
    int scan_type;
    struct { struct { uint32_t min,max; } active; uint32_t passive; } scan_time;
    uint8_t home_chan_dwell_time;
} wifi_scan_config_t;
enum { WIFI_SCAN_TYPE_ACTIVE, WIFI_SCAN_TYPE_PASSIVE };
enum { WIFI_AUTH_OPEN, WIFI_AUTH_WEP, WIFI_AUTH_WPA_PSK, WIFI_AUTH_WPA2_PSK,
       WIFI_AUTH_WPA_WPA2_PSK, WIFI_AUTH_WPA2_ENTERPRISE, WIFI_AUTH_WPA3_PSK,
       WIFI_AUTH_WPA2_WPA3_PSK };
typedef struct {
    uint8_t ssid[33],primary;
    int8_t rssi;
    int authmode;
} wifi_ap_record_t;
static unsigned attempts, scans, reads, clears, stops;
static bool fail_scan,fail_read;
static esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *cfg,bool block)
{
    (void)cfg;
    assert(!nesting && radio && !block);
    ++attempts;
    if (fail_scan) return ESP_FAIL;
    ++scans;
    return ESP_OK;
}
static esp_err_t esp_wifi_scan_stop(void)
{
    assert(!nesting);
    ++stops;
    return ESP_OK;
}
static esp_err_t esp_wifi_clear_ap_list(void)
{
    assert(!nesting);
    ++clears;
    return ESP_OK;
}
static const wifi_ap_record_t fixtures[]={
    {"Workroom",6,-30,WIFI_AUTH_WPA2_PSK},
    {"Open",1,-35,WIFI_AUTH_OPEN},
    {"A\"B\\C",11,-42,WIFI_AUTH_WPA2_PSK},
    {"灯牌",6,-44,WIFI_AUTH_WPA2_PSK},
    {"Workroom",1,-48,WIFI_AUTH_WPA2_PSK},
    {"",1,-53,WIFI_AUTH_WPA2_PSK},
    {"line\nbreak",1,-60,WIFI_AUTH_WPA2_PSK},
    {"\xc0\x80",1,-61,WIFI_AUTH_WPA2_PSK},
    {"\xe0",1,-62,WIFI_AUTH_WPA2_PSK},
    {"\xf4\x90\x80\x80",1,-63,WIFI_AUTH_WPA2_PSK},
    {"\xed\xa0\x80",1,-64,WIFI_AUTH_WPA2_PSK},
    {"Enterprise",1,-65,WIFI_AUTH_WPA2_ENTERPRISE},
    {"0123456789abcdef0123456789abcdef",1,-70,WIFI_AUTH_WPA2_PSK}
};
static esp_err_t esp_wifi_scan_get_ap_records(uint16_t *count,wifi_ap_record_t *out)
{
    assert(!nesting && radio && out && count && *count);
    ++reads;
    if (fail_read) return ESP_FAIL;
    if (*count>sizeof(fixtures)/sizeof(fixtures[0])) *count=sizeof(fixtures)/sizeof(fixtures[0]);
    memcpy(out,fixtures,*count*sizeof(*out));
    return ESP_OK;
}
static bool bound,fail_save,has_router;
bool d1_network_use_saved_wifi(d1_network_config_t *cfg)
{
    assert(!nesting && cfg->uid[0] && !cfg->ssid[0] && !cfg->password[0]);
    if (!has_router) return false;
    strcpy(cfg->ssid,"Desk Test");
    strcpy(cfg->password,"fixture-only");
    return true;
}
static d1_network_config_t received;
static unsigned submitted;
bool d1_store_bound(void) { assert(!nesting); return bound; }
esp_err_t d1_store_phone(const d1_network_config_t *cfg)
{
    assert(!nesting && radio && d1_network_config_valid(cfg) && !cfg->ap_password[0]);
    ++submitted;
    if (fail_save) return ESP_ERR_INVALID_STATE;
    received=*cfg;
    return ESP_OK;
}
void d1_network_get_status(d1_network_status_t *out)
{
    assert(!nesting);
    *out=(d1_network_status_t){.mode=radio?"ap":"off",.allowed=true,.clients=1};
    if (bound) {
        strcpy(out->topic,"LED002");
        strcpy(out->host,"mqtt.bemfa.com");
        out->before_ap="online";
        out->binding_error="subscribe_failed";
    }
}
#include "d1_setup.c"

static char phone_token[33];
static unsigned shown_challenge;
static const char wifi_only[]="ssid=Desk+Test&password=space%26and%2B";
static const char with_cloud[]="ssid=Desk+Test&password=space%26and%2B"
                              "&host=bemfa.com&topic=LED001&uid=abcdef0123456789abcdef0123456789";
static void advance(int64_t dt)
{
    test_ms+=dt;
    d1_setup_tick();
}
static void finish_scan(void)
{
    assert(scan_handler);
    wifi_event_sta_scan_done_t event={.status=0,.number=sizeof(fixtures)/sizeof(fixtures[0])};
    scan_handler(handler_ctx,WIFI_EVENT,WIFI_EVENT_SCAN_DONE,&event);
    advance(10);
}
static void open_radio(void)
{
    assert(d1_setup_open());
    assert(d1_setup_active() && !d1_setup_expired() && !d1_setup_ready());
    char name[33],pass[64];
    assert(d1_setup_ap(name,pass));
    assert(!strncmp(name,"D1-",3) && strlen(name)==7 && strspn(name+3,"0123456789")==4);
    assert(!pass[0]);
    radio=true;
    d1_setup_radio(true);
    assert(d1_setup_ready());
}
static void claim(void)
{
    assert(d1_setup_claim(phone_token));
    assert(strlen(phone_token)==32 && strspn(phone_token,"0123456789abcdefABCDEF")==32);
    assert(d1_setup_auth(phone_token)==2);
    d1_setup_view_t local;
    d1_setup_view(&local);
    assert(local.active && local.ready && !local.pending && local.granted);
    assert(!local.code[0] && !local.password[0] && local.name[0]);
    shown_challenge=local.challenge;
}
static void grant(void)
{
    assert(d1_setup_auth(phone_token)==2);
    assert(d1_setup_scan(phone_token));
}
static void start_granted(void)
{
    open_radio();
    claim();
    grant();
}

static void challenge(void)
{
    char other[33]={0},buf[8193];
    assert(!d1_setup_active() && !d1_setup_claim(other));
    open_radio();
    d1_setup_view_t v;
    d1_setup_view(&v);
    assert(v.ready && !strncmp(v.name,"D1-",3) && !v.password[0] && !v.code[0]);
    claim();
    assert(!d1_setup_auth(NULL) && !d1_setup_auth("short"));
    memcpy(other,phone_token,sizeof(other));
    other[31]=other[31]=='1'?'0':'1';
    assert(!d1_setup_auth(other));
    d1_setup_cancel(other);
    advance(50);
    assert(d1_setup_auth(phone_token)==2 && !scans);
    memcpy(other,phone_token,sizeof(other));
    unsigned previous=shown_challenge;
    claim();
    assert(previous!=shown_challenge && !d1_setup_auth(other));
    d1_setup_view(&v);
    assert(v.granted && v.challenge==shown_challenge && !v.pending && !v.password[0] && !v.code[0]);
    assert(!d1_setup_scan(other) && !d1_setup_list(other,buf,sizeof(buf)));
    assert(d1_setup_submit(other,wifi_only) && !submitted);
    d1_setup_disconnected();
    assert(!d1_setup_auth(phone_token) && d1_setup_ready());
    claim();
    d1_setup_cancel(phone_token);
    assert(!d1_setup_auth(phone_token));
    advance(100);
    assert(!scans);
    d1_setup_view(&v);
    assert(!v.granted && !v.pending && v.name[0] && !v.password[0] && !v.code[0]);
}
static void timers(void)
{
    start_granted();
    advance(5);
    finish_scan();
    // Status polls must not keep an unattended AP alive.
    advance(299984);
    assert(!d1_setup_expired() && d1_setup_auth(phone_token)==2);
    advance(1);
    assert(d1_setup_expired() && !d1_setup_ready() && !d1_setup_auth(phone_token));
    d1_setup_view_t v;
    d1_setup_view(&v);
    assert(!v.active && !v.code[0] && !v.password[0]);
    assert(d1_setup_submit(phone_token,wifi_only) && !submitted);
    d1_setup_close();
    int64_t opened=test_ms;
    start_granted();
    advance(1);
    finish_scan();
    for (unsigned i=0;i<2;++i) {
        advance(240000);
        assert(d1_setup_scan(phone_token));
        advance(10);
        finish_scan();
    }
    advance(opened+599999-test_ms);
    assert(!d1_setup_expired() && d1_setup_auth(phone_token)==2);
    advance(1);
    assert(d1_setup_expired() && !d1_setup_auth(phone_token));
}
static void display_activity(void)
{
    start_granted();
    d1_setup_finish("wrong");
    assert(d1_setup_touch(phone_token));
    d1_setup_finish(phone_token);
    assert(!d1_setup_touch(phone_token) && !d1_setup_auth(phone_token));
    assert(d1_setup_submit(phone_token,wifi_only) && !submitted);
    d1_setup_close();
    int64_t opened=test_ms;
    open_radio();
    claim();
    assert(d1_setup_touch(phone_token));
    grant();
    advance(1);
    finish_scan();
    for (int i=0;i<2;i++) {
        advance(240000);
        assert(d1_setup_touch(phone_token));
        d1_setup_view_t v;
        d1_setup_view(&v);
        assert(v.ready && v.granted && v.challenge==shown_challenge);
    }
    advance(opened+599999-test_ms);
    assert(d1_setup_touch(phone_token));
    advance(1);
    assert(!d1_setup_touch(phone_token) && d1_setup_expired());
    d1_setup_close();
    start_granted();
    advance(1);
    finish_scan();
    advance(299988);
    assert(!d1_setup_touch(NULL) && !d1_setup_touch("wrong"));
    assert(d1_setup_auth(phone_token)==2);
    advance(1);
    assert(!d1_setup_touch(phone_token) && d1_setup_expired());
    d1_setup_close();
    start_granted();
    d1_setup_cancel(phone_token);
    assert(!d1_setup_touch(phone_token));
}
static void radio_cycle(void)
{
    open_radio();
    char previous[64],current[64],ssid[33],stale[33];
    assert(d1_setup_ap(ssid,previous) && !previous[0]);
    char old_name[33]; memcpy(old_name,ssid,33);
    claim();
    grant();
    memcpy(stale,phone_token,33);
    advance(5);
    assert(scans==1);
    d1_setup_radio(false);
    radio=false;
    assert(!d1_setup_ready() && !d1_setup_auth(stale) && stops==1 && clears==1);
    finish_scan(); // late callback after radio stop cannot publish old records
    assert(!reads);
    radio=true;
    d1_setup_radio(true);
    assert(d1_setup_ap(ssid,current) && !current[0] && !strcmp(ssid,old_name));
    assert(!d1_setup_auth(stale));
    claim();
    assert(strcmp(stale,phone_token));
    d1_setup_close();
    radio=false;
    assert(!d1_setup_active() && !d1_setup_ready() && !d1_setup_ap(ssid,current));
    d1_setup_view_t v;
    memset(&v,0xa5,sizeof(v));
    d1_setup_view(&v);
    assert(!v.active && !v.ready && !v.code[0] && !v.password[0]);
    open_radio();
    assert(d1_setup_ap(ssid,current) && !current[0] && strcmp(ssid,old_name));
    assert(!d1_setup_auth(phone_token));
}
static void list_aps(void)
{
    bound=true;
    start_granted();
    char buf[8193];
    assert(!d1_setup_list(phone_token,buf,32));
    assert(d1_setup_list(phone_token,buf,sizeof(buf)) && strstr(buf,"\"busy\":true"));
    advance(20);
    assert(scans==1 && !reads);
    (void)d1_setup_scan(phone_token);
    advance(30);
    assert(scans==1);
    finish_scan();
    assert(reads==1);
    size_t n=d1_setup_list(phone_token,buf,sizeof(buf));
    assert(n && n==strlen(buf) && !strstr(buf,phone_token));
    assert(fwrite(buf,1,n,stdout)==n);
}
static void recover(void)
{
    start_granted();
    fail_scan=true;
    advance(20);
    fail_scan=false;
    assert(attempts==1 && !scans && clears);
    assert(d1_setup_scan(phone_token));
    advance(20);
    assert(scans==1);
    advance(7100); // missing scan-done callback
    assert(stops>=1 && clears>=2 && !reads);
    assert(d1_setup_scan(phone_token));
    advance(20);
    fail_read=true;
    finish_scan();
    fail_read=false;
    assert(reads==1 && clears>=3);
    assert(d1_setup_scan(phone_token));
    advance(20);
    finish_scan();
    char buf[8193];
    assert(reads==2 && d1_setup_list(phone_token,buf,sizeof(buf)));
    assert(strstr(buf,"Workroom"));
    d1_setup_cancel(phone_token);
    assert(!d1_setup_list(phone_token,buf,sizeof(buf)));
}
static void invalid_forms(void)
{
    start_granted();
    const char *bad[]={
        NULL,"","ssid=desk&password=abcd","ssid=desk&password=12345678&ssid=A",
        "ssid=a%00b&password=12345678","ssid=desk&password=12345678&uid=abc",
        "ssid=desk&password=12345678&ap_password=123456789012",
        "ssid=desk&password=12345678&host=bemfa.com&topic=LED001&uid=abc",
        "ssid=desk&password=12345678&host=example.org&topic=LED001&uid=abcdef0123456789abcdef0123456789",
        "ssid=desk&password=12345678&host=bemfa.com&topic=LED001&appid=id&secret=key",
    };
    for (size_t i=0;i<sizeof(bad)/sizeof(bad[0]);++i)
        assert(d1_setup_submit(phone_token,bad[i]) && !submitted && d1_setup_auth(phone_token)==2);
    char longform[1538];
    memset(longform,'x',sizeof(longform)-1);
    longform[sizeof(longform)-1]=0;
    assert(d1_setup_submit(phone_token,longform) && !submitted);
    fail_save=true;
    assert(d1_setup_submit(phone_token,wifi_only) && submitted==1 && d1_setup_auth(phone_token)==2);
    fail_save=false;
    assert(!d1_setup_submit(phone_token,wifi_only) && submitted==2);
    assert(!strcmp(received.ssid,"Desk Test") && !strcmp(received.password,"space&and+"));
    assert(!received.ap_password[0] && !received.uid[0] && !received.topic[0]);
    assert(d1_setup_submit(phone_token,wifi_only) && submitted==2);
}
static void cloud_form(void)
{
    start_granted();
    assert(!d1_setup_submit(phone_token,with_cloud) && submitted==1);
    assert(!strcmp(received.ssid,"Desk Test") && !strcmp(received.password,"space&and+"));
    assert(!strcmp(received.host,"bemfa.com") && !strcmp(received.topic,"LED001"));
    assert(!strcmp(received.uid,"abcdef0123456789abcdef0123456789") && !received.ap_password[0]);
    assert(!d1_setup_auth(phone_token) && !d1_setup_ready());
    assert(d1_setup_submit(phone_token,with_cloud) && submitted==1);
    d1_setup_close();
    start_granted();
    const char *only=strstr(with_cloud,"host=");
    assert(!strcmp(d1_setup_submit(phone_token,only),"invalid_wifi") && submitted==1);
    has_router=true;
    assert(!d1_setup_submit(phone_token,only) && submitted==2);
    assert(!strcmp(received.ssid,"Desk Test") && !strcmp(received.password,"fixture-only"));
    assert(!strcmp(received.topic,"LED001") && !received.ap_password[0]);
}
int main(int argc,char **argv)
{
    assert(argc==2);
    d1_setup_init();
    assert(!entropy);
    if (!strcmp(argv[1],"challenge")) challenge();
    else if (!strcmp(argv[1],"timers")) timers();
    else if (!strcmp(argv[1],"display")) display_activity();
    else if (!strcmp(argv[1],"radio")) radio_cycle();
    else if (!strcmp(argv[1],"list")) list_aps();
    else if (!strcmp(argv[1],"recover")) recover();
    else if (!strcmp(argv[1],"forms")) invalid_forms();
    else if (!strcmp(argv[1],"cloud")) cloud_form();
    else return 2;
    d1_setup_close();
    assert(!nesting && !entropy);
    return 0;
}
