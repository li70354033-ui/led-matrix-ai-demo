// Deterministic host-only Wi-Fi, HTTP gate, SNTP and verified-TLS I/O fakes.
// No external I/O, Wi-Fi driver, account, wall-clock wait or fixture secrets.
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
typedef struct { unsigned reason; } wifi_event_sta_disconnected_t;
enum { WIFI_REASON_NO_AP_FOUND=201, WIFI_REASON_AUTH_FAIL=202,
       WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT=15, WIFI_REASON_HANDSHAKE_TIMEOUT=204 };
#ifdef _WIN32
typedef ptrdiff_t ssize_t;
struct timeval { long tv_sec, tv_usec; };
#else
#include <sys/time.h>
#include <sys/types.h>
#endif

#define CONFIG_MBEDTLS_CERTIFICATE_BUNDLE 1
#define CONFIG_MBEDTLS_HAVE_TIME_DATE 1
#define ESP_TLS_ERR_SSL_WANT_READ (-2)
#define ESP_TLS_ERR_SSL_WANT_WRITE (-3)
#define IPSTR "%u"
#define IP2STR(ipaddr) ((ipaddr)->addr)
typedef int esp_err_t, portMUX_TYPE, esp_netif_t, esp_event_base_t, esp_tls_t;
typedef enum {ESP_TLS_INIT,ESP_TLS_CONNECTING,ESP_TLS_HANDSHAKE,ESP_TLS_FAIL,ESP_TLS_DONE} esp_tls_conn_state_t;
#include "d1_power.h"
enum {
    ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_INVALID_ARG = -2, ESP_ERR_NO_MEM = -3,
    ESP_ERR_INVALID_STATE = -4, ESP_ERR_WIFI_NOT_STARTED = -5,
    ESP_MAC_WIFI_STA, ESP_MAC_WIFI_SOFTAP, GPIO_MODE_OUTPUT, GPIO_MODE_INPUT,
    ESP_LOG_NONE, WIFI_IF_AP, WIFI_IF_STA, WIFI_MODE_AP, WIFI_MODE_STA, WIFI_MODE_APSTA,
    WIFI_ALL_CHANNEL_SCAN, WIFI_CONNECT_AP_BY_SIGNAL, WIFI_PS_NONE, WIFI_PS_MIN_MODEM,
    WIFI_STORAGE_RAM, WIFI_AUTH_OPEN, WIFI_AUTH_WPA2_PSK, WIFI_EVENT, IP_EVENT, WIFI_EVENT_AP_STADISCONNECTED,
    WIFI_EVENT_STA_DISCONNECTED, IP_EVENT_STA_GOT_IP, IP_EVENT_STA_LOST_IP,
    pdPASS = 1, portMUX_INITIALIZER_UNLOCKED = 0
};
#define portENTER_CRITICAL(x) assert(!(*(x))++)
#define portEXIT_CRITICAL(x) assert(!--(*(x)))
#define pdMS_TO_TICKS(x) (x)
#define tskIDLE_PRIORITY 0
#define ESP_LOGI(tag,...) ((void)0)
#define ESP_NETIF_DEFAULT_WIFI_STA() {0}
#define ESP_NETIF_DEFAULT_WIFI_AP() {1}
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(name) {true,NULL}
#define WIFI_INIT_CONFIG_DEFAULT() {1}
#define esp_crt_bundle_attach 101
typedef struct { int iface; } esp_netif_config_t;
typedef struct { uint64_t pin_bit_mask; int mode; } gpio_config_t;
typedef struct { int nvs_enable; } wifi_init_config_t;
typedef struct { struct { unsigned addr; } ip; } esp_netif_ip_info_t;
typedef struct { unsigned char ssid[33]; int primary, rssi; } wifi_ap_record_t;
typedef struct { int num; } wifi_sta_list_t;
typedef union {
    struct {
        unsigned char ssid[32], password[64], ssid_len;
        int max_connection, authmode, channel;
    } ap;
    struct {
        unsigned char ssid[32], password[64];
        int scan_method,sort_method;
        struct { int authmode; } threshold;
        struct { bool capable; } pmf_cfg;
    } sta;
} wifi_config_t;
typedef struct { bool wait_for_sync; void (*sync_cb)(struct timeval *tv); } esp_sntp_config_t;
typedef struct {
    int crt_bundle_attach;
    const char *common_name;
    bool skip_common_name, non_block;
    int timeout_ms;
} esp_tls_cfg_t;

static int64_t clock_ms;
static bool power, down, active, reject_commit, wrong_ssid, bad_tls, bad_read_len;
static int mode, saves, starts, short_reads, attempts;
static int source_ma, applied_ps, ps_calls, signal_dbm=-65, channel=9, signal_reads;
static bool reject_ps, missing_signal;
static char router[33];
static uint8_t stream[8192], sent[2048];
static size_t stream_len, from, sent_len, split;
static int64_t esp_timer_get_time(void) { return clock_ms * 1000; }
static uint32_t esp_random(void) { return 0; }
static int calibration_ms;
static void vTaskDelay(int ms) {
    clock_ms += ms;
    if (calibration_ms>0 && !power && (calibration_ms-=ms)<=0) power=true;
}
void d1_power_get_status(d1_power_status_t *p) {
    *p=(d1_power_status_t){.power_state="off",.pwr_pg=1,.wifi_allowed=power,.cc_ma=source_ma,
        .usb_state=power ? D1_USB_ACTIVE : D1_USB_UNKNOWN,.reason=power ? NULL : "usb_unknown"};
}
bool d1_power_wifi_allowed(void) { return power; }
static int gpio_get_level(int pin) { assert(pin == 13); return !down; }
static int gpio_set_level(int pin,int high) { assert(pin == 38 && high <= 1); return ESP_OK; }
static int gpio_config(const gpio_config_t *p) { assert(p->pin_bit_mask); return ESP_OK; }
static int esp_read_mac(uint8_t m[6],int type) { memset(m,type==ESP_MAC_WIFI_SOFTAP?0xaa:0xbb,6); return ESP_OK; }
static void esp_log_level_set(const char *s,int n) { assert(*s && n == ESP_LOG_NONE); }
static int esp_netif_init(void) { return ESP_OK; }
static int esp_event_loop_create_default(void) { return ESP_OK; }
static int esp_event_handler_register(int b,int e,void (*fn)(void *,int,int32_t,void *),void *a)
{ assert(b && e && fn && !a); return ESP_OK; }
static esp_netif_t *esp_netif_new(const esp_netif_config_t *cfg)
{ static int ids[] = {1,2}; return &ids[cfg->iface]; }
static int esp_netif_attach_wifi_station(int *s) { assert(*s==1); return ESP_OK; }
static int esp_netif_attach_wifi_ap(int *a) { assert(*a==2); return ESP_OK; }
static int esp_wifi_set_default_wifi_sta_handlers(void) { return ESP_OK; }
static int esp_wifi_set_default_wifi_ap_handlers(void) { return ESP_OK; }
static bool esp_netif_is_netif_up(int *s) { return *s==1 && active; }
static int esp_netif_get_ip_info(int *s,esp_netif_ip_info_t *i) { assert(*s==1); i->ip.addr=57; return ESP_OK; }
static void esp_netif_sntp_deinit(void) {}
static int esp_netif_sntp_init(const esp_sntp_config_t *s) { assert(!s->wait_for_sync && s->sync_cb); return ESP_OK; }
static int esp_wifi_init(const wifi_init_config_t *w) { assert(!w->nvs_enable); return ESP_OK; }
static int esp_wifi_set_storage(int which) { assert(which==WIFI_STORAGE_RAM); return ESP_OK; }
static int esp_wifi_set_mode(int m) { assert(!active); mode=m; return ESP_OK; }
static int esp_wifi_set_ps(int ps)
{
    assert(active && power);
    assert(ps==WIFI_PS_MIN_MODEM || (mode==WIFI_MODE_STA && source_ma>=1500 && ps==WIFI_PS_NONE));
    ++ps_calls;
    if (reject_ps) return ESP_FAIL;
    applied_ps=ps;
    return ESP_OK;
}
static int esp_wifi_set_config(int iface,const wifi_config_t *w)
{
    if (mode==WIFI_MODE_STA) {
        assert(w->sta.scan_method==WIFI_ALL_CHANNEL_SCAN && w->sta.sort_method==WIFI_CONNECT_AP_BY_SIGNAL);
        assert(iface==WIFI_IF_STA && w->sta.threshold.authmode==WIFI_AUTH_WPA2_PSK);
        memcpy(router,w->sta.ssid,32);
    } else if (mode==WIFI_MODE_APSTA) {
        if (iface==WIFI_IF_STA) {
            assert(!w->sta.ssid[0] && !w->sta.password[0]);
            memset(router,0,sizeof(router));
        } else {
            assert(!router[0] && iface==WIFI_IF_AP && w->ap.max_connection==1);
            assert(w->ap.authmode==WIFI_AUTH_OPEN && w->ap.ssid_len==7);
            assert(!memcmp(w->ap.ssid,"D1-",3) && !w->ap.password[12]);
            assert(!w->ap.password[0]);
        }
    } else {
        assert(mode==WIFI_MODE_AP && iface==WIFI_IF_AP && w->ap.max_connection==4);
        assert(w->ap.authmode==WIFI_AUTH_WPA2_PSK && w->ap.password[11]);
    }
    return ESP_OK;
}
static int esp_wifi_start(void) {
    assert(!active && power); ++starts; active=true;
    if (calibration_ms>0) power=false;
    return ESP_OK;
}
static int esp_wifi_stop(void) { active=false; return ESP_OK; }
static int esp_wifi_connect(void) { assert(active && mode==WIFI_MODE_STA); return ESP_OK; }
static int esp_wifi_ap_get_sta_list(wifi_sta_list_t *list) { list->num=2; return ESP_OK; }
static int esp_wifi_sta_get_ap_info(wifi_ap_record_t *info)
{
    ++signal_reads;
    if (missing_signal) return ESP_FAIL;
    memcpy(info->ssid,router,33);
    if (wrong_ssid) info->ssid[0]^=1;
    info->primary=channel; info->rssi=signal_dbm; return ESP_OK;
}
static int xTaskCreatePinnedToCore(void (*fn)(void *),const char *name,int stack,
                                   void *arg,int priority,void *ret,int core)
{ assert(fn && name && stack && (priority>0 || (!strcmp(name,"d1_tls") && !priority)) && !arg && !ret && !core); return pdPASS; }
static int tcp_ms, handshake_ms, tls_work_ms, rx_ms;
static int64_t handshake_done;
static bool bad_phase, cut_power, cancel_epoch;
static void tls_probe(const char *state);
static esp_tls_t *esp_tls_init(void) { static int sock; sock=ESP_TLS_INIT; return &sock; }
static esp_err_t esp_tls_get_conn_state(esp_tls_t *s,esp_tls_conn_state_t *phase)
{
    if (bad_phase) return ESP_FAIL;
    *phase=(esp_tls_conn_state_t)*s;
    return ESP_OK;
}
static int esp_tls_conn_new_async(const char *host,int len,int port,const esp_tls_cfg_t *c,int *sock)
{
    assert(sock && port==9503 && (size_t)len==strlen(host));
    assert(!strcmp(host,c->common_name) && c->non_block && !c->skip_common_name);
    assert(c->crt_bundle_attach==esp_crt_bundle_attach && c->timeout_ms>0);
    ++attempts;
    if (bad_tls) return -1;
    if (*sock==ESP_TLS_INIT) {
        tls_probe("tcp");
        if (tcp_ms>=c->timeout_ms) {
            clock_ms+=c->timeout_ms;
            *sock=ESP_TLS_CONNECTING;
            return 0;
        }
        clock_ms+=tcp_ms;
        *sock=ESP_TLS_HANDSHAKE;
        handshake_done=clock_ms+handshake_ms;
        return 0;
    }
    // A timed-out CONNECTING call must never reuse its emptied fd_sets.
    assert(*sock==ESP_TLS_HANDSHAKE);
    tls_probe("tls");
    clock_ms+=tls_work_ms;
    if (clock_ms<handshake_done) return 0;
    *sock=ESP_TLS_DONE;
    return 1;
}
static void esp_tls_conn_destroy(int *sock) { assert(sock); }
static ssize_t esp_tls_conn_write(int *sock,const uint8_t *p,size_t n)
{
    assert(sock && n && power);
    if (n>7) n=7;
    assert(sent_len+n<=sizeof(sent));
    memcpy(sent+sent_len,p,n);
    sent_len+=n;
    return (ssize_t)n;
}
static ssize_t esp_tls_conn_read(int *sock,uint8_t *b,size_t capacity)
{
    assert(sock);
    if (bad_read_len) return (ssize_t)capacity+1;
    if (from==stream_len) return short_reads ? ESP_TLS_ERR_SSL_WANT_READ : 0;
    clock_ms+=rx_ms;
    size_t n=stream_len-from;
    if (n>capacity) n=capacity;
    if (split && n>split) n=split;
    memcpy(b,stream+from,n);
    from+=n;
    return (ssize_t)n;
}

#include "d1_cloud.c"
#include "d1_setup.h"

static void tls_probe(const char *state)
{
    assert(!strcmp(cloud.state,state));
    if (cut_power) power=false;
    if (cancel_epoch && !strcmp(state,"tls")) d1_cloud_set(NULL);
}

static unsigned sessions, disconnects, ticks, preparations, cancelled;
void d1_store_cancel_phone(void) { ++cancelled; }
static int64_t expires;
static bool setup_active, setup_ready, preparing = true;
bool d1_control_prepare_radio(void)
{
    d1_network_status_t state = {0};
    d1_network_get_status(&state);
    assert(state.first_radio && !active);
    ++preparations;
    return preparing;
}
bool d1_setup_open(void)
{
    assert(!setup_active && !setup_ready);
    expires = clock_ms + 300000;
    ++sessions;
    return setup_active = true;
}
void d1_setup_close(void) {
    assert(!setup_ready);
    setup_active = false;
}
bool d1_setup_active(void) { return setup_active; }
bool d1_setup_expired(void) { return !setup_active || clock_ms >= expires; }
bool d1_setup_ap(char name[33],char password[64]) {
    assert(setup_active && !setup_ready);
    snprintf(name,33,"D1-%04u",sessions);
    memset(password,0,64);
    return true;
}
void d1_setup_radio(bool ready) {
    assert(setup_active && ready != setup_ready);
    setup_ready = ready;
}
void d1_setup_disconnected(void) { ++disconnects; }
void d1_setup_tick(void) {
    assert(setup_ready && active && mode == WIFI_MODE_APSTA);
    ++ticks;
}
#include "d1_network.c"
#define D1_RENDER_HOST_TEST
#include "d1_render.c"
const uint8_t *d1_test_matrix16;
size_t d1_test_matrix16_bytes;

static unsigned delivered;
static bool busy;
static const char *receive(const uint8_t *p,size_t n)
{
    const uint8_t welcome[]={0xe6,0xac,0xa2,0xe8,0xbf,0x8e};
    assert(power && cloud.subscribed && n==sizeof(welcome) && !memcmp(p,welcome,n));
    if (busy) return "local_busy";
    ++delivered;
    return NULL;
}
static d1_network_config_t committed;
static esp_err_t save(const d1_network_config_t *cfg)
{
    assert(power && (cfg->ap_password[0] || cfg->ssid[0]));
    if (reject_commit) return ESP_FAIL;
    ++saves;
    committed = *cfg;
    return ESP_OK;
}
static void fill(char *s,size_t n,int c) { memset(s,c,n); s[n]=0; }
static d1_network_config_t fixture(void)
{
    d1_network_config_t c={0};
    fill(c.ap_password,20,'x');
    fill(c.ssid,32,'s');
    fill(c.password,8,'p');
    strcpy(c.host,"example.bemfa.com");
    strcpy(c.topic,"matrixAtext");
    fill(c.appid,12,'a');
    fill(c.secret,24,'z');
    return c;
}
static void config_test(void)
{
    d1_network_config_t c={0};
    assert(d1_network_config_valid(&c) && !d1_network_config_valid(NULL));
    c=fixture(); assert(d1_network_config_valid(&c));
    c.ssid[32]='x'; assert(!d1_network_config_valid(&c));
    c=fixture(); c.password[7]=0; assert(!d1_network_config_valid(&c));
    fill(c.password,64,'F'); assert(d1_network_config_valid(&c));
    c.password[63]='Z'; assert(!d1_network_config_valid(&c));
    c=fixture(); c.ap_password[11]=0; assert(!d1_network_config_valid(&c));
    c=fixture(); c.uid[0]='u'; assert(!d1_network_config_valid(&c));
    c=fixture(); c.topic[4]='/'; assert(!d1_network_config_valid(&c));
    c=fixture(); c.topic[4]='#'; assert(!d1_network_config_valid(&c));
    c=fixture(); c.appid[0]=0; assert(!d1_network_config_valid(&c));
    c=fixture(); c.secret[0]=0; assert(!d1_network_config_valid(&c));
    c=fixture();
    const char *bad[]={"bemfa.com.example.com","notbemfa.com","192.0.2.1","*.bemfa.com",
        "x.bemfa.com:9501","a..bemfa.com","-a.bemfa.com","a-.bemfa.com","x/a.bemfa.com"};
    for (size_t i=0;i<sizeof(bad)/sizeof(bad[0]);++i) {
        strcpy(c.host,bad[i]); assert(!d1_network_config_valid(&c));
    }
    d1_key_t k={0};
    assert(sample_key(&k,true,0)==NO_KEY && sample_key(&k,false,10)==NO_KEY);
    assert(sample_key(&k,true,20)==NO_KEY && sample_key(&k,true,50)==NO_KEY);
    assert(sample_key(&k,true,5049)==NO_KEY && sample_key(&k,true,5050)==LONG_KEY);
    assert(sample_key(&k,true,6050)==NO_KEY && sample_key(&k,false,6060)==NO_KEY);
    assert(sample_key(&k,false,6100)==NO_KEY);
    assert(sample_key(&k,true,6200)==NO_KEY && sample_key(&k,true,6250)==NO_KEY);
    assert(sample_key(&k,false,6300)==NO_KEY && sample_key(&k,false,6330)==SHORT_KEY);
    assert(k.began==6200);
    assert(sample_key(&k,true,6500)==NO_KEY && sample_key(&k,true,6530)==NO_KEY);
    assert(sample_key(&k,false,7500)==NO_KEY && sample_key(&k,false,7530)==NO_KEY);
    static const int ms[]={599,600,1499,1500,2000,3999,4000,4999};
    for (unsigned i=0;i<sizeof(ms)/sizeof(ms[0]);++i) {
        d1_key_t button={0};
        assert(sample_key(&button,true,0)==NO_KEY && sample_key(&button,true,30)==NO_KEY);
        assert(sample_key(&button,false,ms[i])==NO_KEY);
        key_event_t expected=ms[i]<600?SHORT_KEY:ms[i]>=1500 && ms[i]<4000?MAILBOX_KEY:NO_KEY;
        assert(sample_key(&button,false,ms[i]+30)==expected);
        assert(sample_key(&button,false,ms[i]+80)==NO_KEY);
    }
}

static d1_network_status_t advance(int ms)
{
    clock_ms+=ms;
    step(clock_ms);
    publish();
    d1_network_status_t s;
    d1_network_get_status(&s);
    assert(s.mode && s.reason && s.cloud);
    assert(!(active && mode==WIFI_MODE_STA && shared.http));
    return s;
}
static void load_font(void)
{
    static uint8_t font[FONT_BYTES];
    FILE *fp=fopen("matrix16.bin","rb");
    assert(fp && fread(font,1,sizeof(font),fp)==sizeof(font) && fgetc(fp)==EOF);
    fclose(fp);
    d1_test_matrix16=font;
    d1_test_matrix16_bytes=sizeof(font);
}

static void init_test(bool paired)
{
    d1_network_status_t s={0};
    d1_network_get_status(&s);
    assert(!strcmp(s.mode,"off") && s.reason && s.cloud);
    d1_network_config_t c={0};
    if (paired) fill(c.ap_password,20,'x');
    assert(d1_network_init(&c,receive,save)==ESP_OK);
    s=advance(1000);
    assert(!active && !s.allowed && !led_on(&s,1000));
    assert(d1_network_enter_ap()!=ESP_OK);
    power=true;
    s=advance(1000);
    assert(!active); // Even a paired device never opens a service AP by itself.
    if (paired) {
        assert(d1_network_enter_ap()==ESP_OK);
        s=advance(10);
        assert(active && !strcmp(s.mode,"ap") && !strcmp(s.ip,"192.168.4.1"));
        assert(!strcmp(s.ap_ssid,"LED-Demo-AAAA"));
        assert(led_on(&s,0) && !led_on(&s,510));
    } else assert(!active && !strcmp(s.mode,"off"));
}
static void pairing(void)
{
    init_test(false);
    d1_network_config_t c={0};
    fill(c.ap_password,20,'w');
    assert(d1_network_configure(&c)==ESP_OK);
    advance(10); assert(!active && saves==1);
    down=true; advance(50); advance(30); advance(5000);
    assert(active && mode==WIFI_MODE_APSTA && starts==1);
    advance(300000); assert(!active && starts==1);
    advance(3000); assert(!active && starts==1);
    down=false; advance(50); advance(50);
    assert(d1_network_enter_ap()==ESP_OK); advance(10);
    assert(active && mode==WIFI_MODE_AP && starts==2 && d1_network_exit_ap()==ESP_OK);
    assert(!d1_network_pause_for_pairing());
    advance(10); assert(!active);
    assert(d1_network_pause_for_pairing() && d1_network_pause_for_pairing());
    assert(d1_network_enter_ap()!=ESP_OK && d1_network_configure(&c)!=ESP_OK);
    assert(!d1_network_http_active(true));
    down=true; advance(50); advance(30); advance(5000);
    power=false; advance(100); power=true;
    assert(!strcmp(advance(100).reason,"pairing_reboot") && !active && starts==2);
}

static void provisioning(void)
{
    init_test(true);
    d1_network_config_t c=fixture();
    assert(d1_network_http_active(true));
    // Even a paired, active AP may not provision the account-level UID.
    d1_network_config_t account=c;
    account.appid[0]=account.secret[0]=0;
    fill(account.uid,32,'a');
    assert(d1_network_config_valid(&account));
    assert(d1_network_configure(&account)==ESP_ERR_INVALID_ARG);
    assert(d1_network_configure(&c)==ESP_OK);
    assert(d1_network_configure(&c)!=ESP_OK);
    advance(20);
    assert(advance(999).trial && active && mode==WIFI_MODE_AP);
    assert(!strcmp(advance(1).mode,"off") && !active && !saves);
    assert(!d1_network_pause_for_pairing());
    assert(!d1_network_http_active(true));
    advance(4999); assert(!active);
    assert(d1_network_http_active(false));
    advance(1); assert(active && mode==WIFI_MODE_STA && !saves);
    assert(!d1_network_pause_for_pairing());
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    wrong_ssid=true; advance(10); assert(!saves);
    wrong_ssid=false;
    d1_network_status_t s=advance(10);
    assert(s.connected && !s.trial && saves==1 && !cloud.enabled && !s.time_synced);
    assert(!strcmp(s.cloud,"waiting_time") && led_on(&s,250) && !led_on(&s,350));
    struct timeval tv={1735689600,0}; sync_event(&tv);
    s=advance(10); assert(cloud.enabled && s.time_synced && !s.subscribed);
    down=true; advance(50); advance(30); advance(5000);
    assert(active && mode==WIFI_MODE_APSTA && !cloud.enabled);
    down=false; advance(50); advance(50);
    assert(d1_network_exit_ap()==ESP_OK);
    advance(50); assert(active && mode==WIFI_MODE_STA && !cloud.enabled);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    advance(20); sync_event(&tv); advance(10); assert(cloud.enabled && saves==1);
    uint32_t epoch=cloud.epoch;
    s=advance(86400001); assert(!cloud.enabled && !valid(epoch) && !s.time_synced);
    sync_event(&tv); advance(10); assert(cloud.enabled);
    link_event(NULL,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,NULL);
    advance(10); assert(!cloud.enabled && !active);
    advance(999); assert(!active);
    advance(1); assert(active && mode==WIFI_MODE_STA);
    power=false;
    d1_network_get_status(&s); assert(!strcmp(s.mode,"off") && !s.allowed);
    advance(10); assert(!active && !cloud.enabled && saves==1);
    power=true; advance(50); assert(active && mode==WIFI_MODE_STA);
    link_event(NULL,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,NULL);
    advance(10); advance(10); assert(!active && !d1_network_pause_for_pairing());
    power=false; advance(10);
    assert(d1_network_pause_for_pairing());
    power=true; advance(5000); assert(!active && !cloud.enabled);
}

static void radio_updates(void)
{
    // The recovery AP and phone APSTA keep power saving even with a 3 A source.
    source_ma=3000;
    init_test(true);
    assert(mode==WIFI_MODE_AP && applied_ps==WIFI_PS_MIN_MODEM && ps_calls==1);
    d1_network_config_t c=fixture();
    assert(d1_network_configure(&c)==ESP_OK);
    advance(1);
    d1_network_status_t s=advance(1000);
    assert(active && mode==WIFI_MODE_STA && applied_ps==WIFI_PS_NONE && s.ps_none);
    assert(ps_calls==2 && !s.connected && !s.ip_ms);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    s=advance(50);
    const unsigned ip=(unsigned)clock_ms;
    assert(s.connected && s.ip_ms==ip && s.channel==9 && s.rssi==-65 && signal_reads==1);
    signal_dbm=-88; channel=7;
    s=advance(999);
    assert(s.rssi==-65 && s.channel==9 && signal_reads==1);
    s=advance(1);
    assert(s.rssi==-88 && s.channel==7 && signal_reads==2 && s.ip_ms==ip && ps_calls==2);
    missing_signal=true;
    s=advance(1000);
    assert(s.connected && !s.rssi && s.ip_ms==ip);
    missing_signal=false; signal_dbm=-57;
    source_ma=0;
    s=advance(1000);
    assert(!s.ps_none && applied_ps==WIFI_PS_MIN_MODEM && ps_calls==3 && s.rssi==-57);
    source_ma=-1;
    s=advance(1000);
    assert(!s.ps_none && ps_calls==3);
    source_ma=1500; reject_ps=true;
    s=advance(1000);
    assert(!s.ps_none && ps_calls==4 && applied_ps==WIFI_PS_MIN_MODEM);
    reject_ps=false;
    s=advance(1000);
    assert(s.ps_none && applied_ps==WIFI_PS_NONE && ps_calls==5 && s.ip_ms==ip);
    down=true; advance(50); advance(30); s=advance(5000);
    assert(active && mode==WIFI_MODE_APSTA && applied_ps==WIFI_PS_MIN_MODEM);
    assert(!s.connected && !s.ps_none && !s.ip_ms && !s.rssi);
    down=false; advance(50); advance(50);
    assert(d1_network_exit_ap()==ESP_OK);
    s=advance(50);
    assert(mode==WIFI_MODE_STA && s.ps_none && applied_ps==WIFI_PS_NONE && !s.ip_ms);
    power=false; s=advance(1000);
    assert(!active && !s.allowed && !s.ps_none && !s.ip_ms && !s.rssi);
}

static void rollback(void)
{
    init_test(true);
    d1_network_config_t c=fixture();
    assert(d1_network_http_active(true) && d1_network_configure(&c)==ESP_OK);
    advance(1); advance(1000);
    d1_network_status_t s=advance(5000);
    assert(!active && !s.trial && !saves && !strcmp(s.reason,"http_busy"));
    assert(d1_network_http_active(false));
    advance(1); assert(active && mode==WIFI_MODE_AP);
    assert(d1_network_configure(&c)==ESP_OK);
    advance(1); advance(1000); advance(30000);
    assert(active && mode==WIFI_MODE_AP && !saves && !net.active.ssid[0]);
    assert(d1_network_configure(&c)==ESP_OK);
    advance(1); advance(1000);
    reject_commit=true;
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    advance(1); advance(1);
    assert(active && mode==WIFI_MODE_AP && !saves && !net.active.ssid[0]);
    reject_commit=false;
    assert(d1_network_configure(&c)==ESP_OK);
    advance(1); advance(1000); power=false;
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    advance(1); assert(!active && !saves && !net.active.ssid[0]);
}

static void usb_only(void)
{
    init_test(false);
    d1_network_config_t c=fixture(), blank={0};
    memset(c.ap_password,0,sizeof(c.ap_password));
    strcpy(c.topic,"LED001");
    strcpy(c.ssid,"USB-fixture");
    assert(d1_network_config_valid(&c));
    assert(d1_network_configure(&c)==ESP_ERR_INVALID_ARG);
    assert(d1_network_configure_usb(NULL)==ESP_ERR_INVALID_ARG);
    assert(d1_network_configure_usb(&blank)==ESP_ERR_INVALID_ARG);
    power=false;
    assert(d1_network_configure_usb(&c)==ESP_ERR_INVALID_STATE);
    power=true;
    assert(d1_network_configure_usb(&c)==ESP_OK);
    d1_network_status_t s=advance(1);
    assert(!strcmp(s.last_trial,"pending") && s.trial && active && mode==WIFI_MODE_STA);
    assert(!saves && d1_network_off()==ESP_ERR_INVALID_STATE);
    assert(d1_network_configure_usb(&c)==ESP_ERR_INVALID_STATE);
    assert(!d1_network_http_active(true) && d1_network_enter_ap()==ESP_ERR_INVALID_STATE);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    wrong_ssid=true;
    advance(1); assert(!saves && !cloud.enabled);
    wrong_ssid=false;
    s=advance(1);
    assert(!strcmp(s.last_trial,"saved") && !s.trial && s.connected && saves==1);
    assert(!strcmp(s.topic,"LED001") && !strcmp(s.cloud,"waiting_time"));
    struct timeval tv={1735689600,0}; sync_event(&tv); advance(5);
    assert(cloud.enabled && !net.active.ap_password[0] && !shared.paired);
    // An unpaired wired command cannot open the AP. A 5 s button hold can.
    assert(d1_network_enter_ap()==ESP_ERR_INVALID_STATE);
    down=true; advance(10); advance(40); s=advance(5100);
    assert(active && mode==WIFI_MODE_APSTA && !s.connected && setup_ready);
    assert(d1_network_enter_ap()==ESP_ERR_INVALID_STATE && !d1_network_pause_for_pairing());
    assert(d1_network_off()==ESP_OK && !d1_network_pause_for_pairing());
    s=advance(1);
    assert(!strcmp(s.mode,"off") && !strcmp(s.reason,"pairing_reboot"));
    assert(!s.allowed && !s.connected && !active && !cloud.enabled && !net.clock);
    assert(d1_network_pause_for_pairing());
    assert(d1_network_configure_usb(&c)==ESP_ERR_INVALID_STATE);
    assert(d1_network_exit_ap()==ESP_ERR_INVALID_STATE);
    assert(!advance(60000).allowed && !active);
}

static void press_sw1(int duration)
{
    down=true; advance(1); advance(35);
    if (duration>=5000) {
        assert(advance(2500).hold_pct==50);
        assert(advance(duration-2500).hold_pct==100);
    } else advance(duration);
    down=false; advance(1);
    assert(advance(35).hold_pct==0);
}

static d1_network_config_t phone_wifi(void)
{
    d1_network_config_t c={0};
    strcpy(c.ssid,"test-router");
    strcpy(c.password,"test-setup");
    return c;
}

static d1_network_config_t phone_uid(void)
{
    d1_network_config_t c=phone_wifi();
    strcpy(c.host,"bemfa.com");
    strcpy(c.topic,"LED001");
    fill(c.uid,32,'a');
    return c;
}

static void phone_post(const d1_network_config_t *c)
{
    assert(setup_ready && d1_network_http_active(true));
    assert(d1_network_configure_phone(c)==ESP_OK);
    assert(d1_network_configure_phone(c)==ESP_ERR_INVALID_STATE);
    advance(1);
    assert(advance(999).trial && setup_ready && active);
    advance(1);
    assert(!setup_ready && !active && setup_active && !shared.paused);
    assert(d1_network_http_active(false));
    advance(1);
    assert(mode==WIFI_MODE_STA && active && !cloud.enabled);
}

static void phone_keys(void)
{
    init_test(false);
    d1_network_config_t c=phone_wifi();
    assert(d1_network_configure_phone(&c)==ESP_ERR_INVALID_STATE);
    press_sw1(70);
    assert(advance(1).short_seq==1 && !active);
    press_sw1(1200);
    assert(advance(1).short_seq==1 && !active);
    preparing=false;
    press_sw1(5000);
    assert(!active && !setup_ready && setup_active && preparations==1);
    preparing=true;
    d1_network_status_t s=advance(1000);
    assert(setup_ready && active && sessions==1 && preparations==2);
    assert(!strcmp(s.mode,"ap") && !strcmp(s.ap_ssid,"D1-0001") && ticks);
    assert(!d1_network_pause_for_pairing());
    link_event(NULL,WIFI_EVENT,WIFI_EVENT_AP_STADISCONNECTED,NULL);
    assert(disconnects==1 && !shared.lost);
    press_sw1(75);
    assert(advance(1).short_seq==1 && !active && !setup_active && !saves);
    press_sw1(1700);
    press_sw1(3000);
    press_sw1(4900);
    assert(!active && sessions==1 && advance(1).short_seq==1);
    assert(advance(1).mailbox_seq==2);
    assert(d1_network_enter_ap()==ESP_ERR_INVALID_STATE);
    press_sw1(5000);
    assert(!strcmp(advance(1).ap_ssid,"D1-0002") && sessions==2 && preparations==2);
    expires=clock_ms+600000;
    advance(300001); assert(setup_ready);
    advance(300000); assert(!setup_active && !active && !saves);
    press_sw1(5200); assert(setup_active);
    power=false;
    advance(1);
    assert(!setup_active && !active && !saves);
    power=true;
    press_sw1(5200);
    phone_post(&c);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    s=advance(1);
    assert(s.connected && s.has_wifi && !s.topic[0] && !s.cloud_trial && !s.trial && !setup_active);
    assert(!led_on(&s,0) && !cloud.enabled && saves==1 && !memcmp(&committed,&c,sizeof(c)));
    assert(net.clock); // Wi-Fi-only clock mode must still start SNTP.
    struct timeval tv={1735689600,0}; sync_event(&tv);
    assert(advance(1).time_synced && !cloud.enabled);
    d1_network_config_t bind=phone_uid();
    memset(bind.ssid,0,sizeof(bind.ssid));
    memset(bind.password,0,sizeof(bind.password));
    assert(!d1_network_use_saved_wifi(&bind));
    press_sw1(5000);
    assert(d1_network_use_saved_wifi(&bind));
    assert(!strcmp(bind.ssid,c.ssid) && !strcmp(bind.password,c.password) && !bind.ap_password[0]);
    assert(!d1_network_use_saved_wifi(&bind));
    press_sw1(85);
    assert(active && mode==WIFI_MODE_STA && !setup_active && advance(1).short_seq==1);

}

static void phone_rollback(void)
{
    power=true;
    d1_network_config_t old=fixture();
    assert(d1_network_init(&old,receive,save)==ESP_OK);
    assert(advance(1).has_wifi);
    press_sw1(5000);
    d1_network_config_t c=phone_wifi();
    assert(d1_network_configure_phone(&old)==ESP_ERR_INVALID_ARG);
    assert(d1_network_configure_usb(&c)==ESP_ERR_INVALID_STATE);
    phone_post(&c);
    wifi_event_sta_disconnected_t auth={WIFI_REASON_AUTH_FAIL};
    link_event(NULL,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,&auth);
    advance(5); advance(1000);
    d1_network_status_t s=advance(29000);
    assert(setup_ready && !s.trial && !saves && sessions==1 && cancelled==1);
    assert(!strcmp(s.trial_reason,"wifi_auth") && !strcmp(s.ap_ssid,"D1-0001"));
    assert(!memcmp(&old,&net.active,sizeof(old)));
    phone_post(&c);
    reject_commit=true;
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    s=advance(1); advance(1);
    assert(!saves && setup_ready && sessions==1 && !strcmp(s.trial_reason,"save_failed") && cancelled==2);
    reject_commit=false;
    phone_post(&c);
    press_sw1(5000);
    assert(!setup_active && !saves && !strcmp(router,old.ssid) && mode==WIFI_MODE_STA);
    assert(!strcmp(advance(1).trial_reason,"cancelled") && cancelled==3);
    press_sw1(5000);
    phone_post(&c);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    s=advance(1);
    assert(s.connected && !s.cloud_trial && !s.trial && saves==1 && !setup_active);
    assert(!strcmp(committed.ssid,c.ssid) && !strcmp(committed.password,c.password));
    assert(!strcmp(committed.ap_password,old.ap_password));
    assert(!strcmp(committed.host,old.host) && !strcmp(committed.topic,old.topic));
    assert(!strcmp(committed.appid,old.appid) && !strcmp(committed.secret,old.secret));
    // A first, never-committed cloud candidate is not a binding.
    c=phone_uid();
    press_sw1(5000);
    phone_post(&c);
    expires=clock_ms+1000;
    advance(30000);
    assert(!setup_active && mode==WIFI_MODE_STA && saves==1 && !net.pending.uid[0] && cancelled==4);
    press_sw1(5000);
    assert(d1_network_configure_phone(&c)==ESP_OK);
    power=false;
    advance(1);
    assert(!setup_active && !active && saves==1 && cancelled==5);
}

static void phone_account(void)
{
    init_test(false);
    press_sw1(5000);
    d1_network_config_t c=phone_uid();
    phone_post(&c);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    d1_network_status_t s=advance(1);
    assert(s.connected && s.cloud_trial && !s.trial && s.has_wifi && !setup_active);
    assert(!strcmp(s.cloud_result,"pending") && !s.topic[0] && !s.host[0]);
    assert(!strcmp(s.cloud,"waiting_time"));
    assert(saves==1 && !committed.topic[0] && !committed.uid[0] && !committed.ap_password[0]);
    assert(!cloud.enabled && d1_network_enter_ap()==ESP_ERR_INVALID_STATE);
    struct timeval tv={1735689600,0};
    sync_event(&tv);
    assert(advance(1).time_synced && cloud.enabled && !strcmp(cloud.cfg.uid,c.uid));
    report(cloud.epoch,"online",true,false);
    assert(!strcmp(cloud.receive((const uint8_t*)"欢迎",6),"local_busy") && delivered==0);
    s=advance(1);
    assert(s.subscribed && !s.cloud_trial && !strcmp(s.cloud_result,"saved"));
    assert(!strcmp(s.topic,c.topic) && !strcmp(s.host,c.host) && !s.binding_error);
    assert(saves==2 && !strcmp(committed.uid,c.uid) && !committed.ap_password[0]);
    assert(!cloud.receive((const uint8_t*)"欢迎",6) && delivered==1);
    const d1_network_config_t old=committed;
    c=phone_wifi();
    press_sw1(5000);
    assert(!strcmp(advance(1).before_ap,"online"));
    phone_post(&c);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    s=advance(1);
    assert(!s.cloud_trial && s.connected && saves==3 && !memcmp(&old,&committed,sizeof(old)));
    // New router plus new account: preserve the verified old account on
    // authorization failure, timeout, storage error, power loss or cancel.
    c=phone_uid(); fill(c.uid,32,'b'); strcpy(c.ssid,"new-router");
    strcpy(c.topic,"LED002");
    strcpy(c.host,"mqtt.bemfa.com");
    const char *errors[]={"not_authorized","time_timeout","save_failed","power","interrupted",
                          "tls_failed","subscribe_failed","link_lost","bind_timeout"};
    for (int i=0;i<9;i++) {
        press_sw1(5000); phone_post(&c);
        link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
        s=advance(1);
        assert(s.cloud_trial && !strcmp(committed.uid,old.uid) && !strcmp(committed.ssid,c.ssid));
        assert(!strcmp(s.topic,old.topic) && !strcmp(s.host,old.host));
        if (i!=1) { sync_event(&tv); advance(1); assert(cloud.enabled && !strcmp(cloud.cfg.uid,c.uid)); }
        switch (i) {
        case 0: report(cloud.epoch,"not_authorized",false,true); break;
        case 1: advance(60001); break;
        case 2: reject_commit=true; report(cloud.epoch,"online",true,false); break;
        case 3: power=false; break;
        case 4: press_sw1(5000); break;
        case 5: report(cloud.epoch,"tls_failed",false,true);
                report(cloud.epoch,"tcp",false,false); advance(60001); break;
        case 6: report(cloud.epoch,"subscribe_failed",false,true); break;
        case 7: link_event(NULL,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,NULL); break;
        default: advance(60001); break;
        }
        s=advance(1);
        reject_commit=false; power=true;
        assert(!s.cloud_trial && !strcmp(s.cloud_result,"failed") && saves==4+i);
        assert(s.binding_error && !strcmp(s.binding_error,errors[i]));
        assert(!strcmp(s.topic,old.topic) && !strcmp(s.host,old.host));
        assert(!strcmp(committed.uid,old.uid) && !net.pending.uid[0] && cancelled==(unsigned)i+1);
        if (cloud.enabled) assert(!strcmp(cloud.cfg.uid,old.uid));
        assert(!strcmp(advance(1).binding_error,errors[i]));
    }
    press_sw1(5000); phone_post(&c);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    advance(1); sync_event(&tv); advance(1);
    report(cloud.epoch,"online",true,false);
    s=advance(1);
    assert(!s.binding_error && !strcmp(s.cloud_result,"saved"));
    assert(!strcmp(s.topic,c.topic) && !strcmp(s.host,c.host));
}

static void usb_calibration(void)
{
    init_test(false);
    d1_network_config_t c=fixture();
    memset(c.ap_password,0,sizeof(c.ap_password));
    calibration_ms=55;
    assert(d1_network_configure_usb(&c)==ESP_OK);
    d1_network_status_t s=advance(1);
    assert(s.trial && !active && !saves && s.radio_waits==1 && power);
    s=advance(1100);
    assert(s.trial && active && starts==2);
    calibration_ms=55; power=false;
    s=advance(22);
    assert(!active && !saves && s.trial && s.radio_waits==2);
    s=advance(200);
    assert(s.trial && active && starts==3);
    wifi_event_sta_disconnected_t d={WIFI_REASON_NO_AP_FOUND};
    link_event(NULL,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,&d);
    advance(10);
    s=advance(30000);
    assert(!s.trial && !active && !saves && !strcmp(s.trial_reason,"no_ap"));
    calibration_ms=800;
    assert(d1_network_configure_usb(&c)==ESP_OK);
    advance(1); s=advance(22);
    assert(!active && !saves && !s.trial && !s.allowed && !strcmp(s.trial_reason,"power"));
}
static void usb_rollback(void)
{
    init_test(false);
    d1_network_config_t c=fixture();
    memset(c.ap_password,0,sizeof(c.ap_password));
    strcpy(c.ssid,"known"); strcpy(c.topic,"LED001");
    assert(d1_network_configure_usb(&c)==ESP_OK); advance(1);
    d1_network_status_t s=advance(30000);
    assert(!strcmp(s.last_trial,"failed") && !s.trial && !active && !saves);
    assert(!net.active.ssid[0] && !net.active.ap_password[0]);
    assert(d1_network_configure_usb(&c)==ESP_OK); advance(1);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL); s=advance(1);
    assert(saves==1 && s.connected && !strcmp(s.last_trial,"saved"));
    strcpy(c.ssid,"candidate"); strcpy(c.topic,"LED002");
    for (int i=0;i<3;i++) {
        assert(d1_network_configure_usb(&c)==ESP_OK);
        s=advance(1);
        assert(s.trial && !strcmp(s.last_trial,"pending") && !strcmp(router,"candidate"));
        if (i==0) s=advance(30000);
        else if (i==1) {
            reject_commit=true;
            link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL); s=advance(1);
            reject_commit=false;
        } else {
            power=false; s=advance(1);
            assert(!s.allowed && !active);
            power=true;
        }
        assert(!s.trial && !strcmp(s.last_trial,"failed") && saves==1 && !cloud.enabled);
        assert(!strcmp(net.active.ssid,"known") && !strcmp(net.active.topic,"LED001"));
        advance(10);
        assert(active && mode==WIFI_MODE_STA && !strcmp(router,"known"));
        link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL); s=advance(1);
        assert(s.connected && !strcmp(s.topic,"LED001") && !strcmp(s.last_trial,"failed"));
        assert(!d1_network_http_active(true) && saves==1);
    }
}

static const uint8_t acks[]={0x20,2,0,0,0x90,3,0,1,0};
static const uint8_t publish_data[]={0x30,19,0,11,'m','a','t','r','i','x','A','t','e','x','t',
                                    0xe6,0xac,0xa2,0xe8,0xbf,0x8e};
static void append(const uint8_t *p,size_t len)
{
    assert(stream_len+len<=sizeof(stream));
    memcpy(stream+stream_len,p,len); stream_len+=len;
}
static const char *run_session(void)
{
    d1_network_config_t cfg=fixture();
    d1_cloud_set(&cfg);
    unsigned retry_count=8;
    from=sent_len=0;
    esp_tls_t *tls=esp_tls_init();
    const char *reason=session(cloud.epoch,tls,&cloud.cfg,client_id,&retry_count);
    esp_tls_conn_destroy(tls);
    stream_len=0;
    return reason;
}
static void codec(void)
{
    init_test(false);
    link_t c={0};
    uint8_t buf[TX_CAPACITY]={0};
    fill(c.appid,64,'a'); fill(c.secret,96,'z'); fill(c.topic,64,'c');
    size_t n=mqtt_connect(buf,&c,client_id);
    assert(n==193 && buf[0]==0x10 && buf[1]==0xbe && buf[2]==1 && buf[10]==0xc2);
    assert(mqtt_subscribe(buf,c.topic)==71 && buf[0]==0x82 && buf[70]==0);
    wipe(buf,sizeof(buf));
    for (size_t i=0;i<sizeof(buf);++i) assert(!buf[i]);
    packet_t p={0};
    const uint8_t *text=NULL;
    size_t len=0;
    for (size_t i=0;i<sizeof(publish_data);++i) {
        decode_t r=mqtt_byte(&p,publish_data[i]);
        assert(r==(i+1==sizeof(publish_data) ? COMPLETE : INCOMPLETE));
    }
    assert(mqtt_event(&p,"matrixAtext",&text,&len)==TEXT && len==6);
    assert(mqtt_event(&p,"matrixBtext",&text,&len)==REJECT);
    assert(!strcmp(p.reject,"wrong_topic"));
    p.length=13+1024; memset(p.body+13,'A',1024);
    assert(mqtt_event(&p,"matrixAtext",&text,&len)==TEXT && len==1024);
    ++p.length;
    assert(mqtt_event(&p,"matrixAtext",&text,&len)==REJECT && !strcmp(p.reject,"too_long") && len==1025);
    p.length=13; assert(mqtt_event(&p,"matrixAtext",&text,&len)==REJECT && !strcmp(p.reject,"empty"));
    // Body checks live in the UTF-8 normalizer. The transport remains length-delimited.
    p.length=14;
    for (int i=0;i<33;++i) {
        p.body[13]=(uint8_t)i;
        assert(mqtt_event(&p,"matrixAtext",&text,&len)==TEXT && len==1);
        size_t n=0;
        unsigned sub=0;
        assert(d1_render_normalize(p.body+13,&n,text,len,&sub)==(i<32?D1_RENDER_CONTROL:D1_RENDER_EMPTY));
    }
}

static void mqtt(void)
{
    init_test(false);
    split=1;
    append(acks,sizeof(acks)); append(publish_data,sizeof(publish_data));
    assert(!strcmp(run_session(),"disconnected") && delivered==1);
    assert(sent[0]==0x10 && sent[9]==0xc2 && sent[2+sent[1]]==0x82);
    assert(cloud.accepted==1 && cloud.last_bytes==6 && cloud.rejected==0);
    split=0;
    append(acks,4); append(publish_data,sizeof(publish_data)); // before SUBACK
    append(acks+4,5);
    uint8_t bad[sizeof(publish_data)];
    memcpy(bad,publish_data,sizeof(bad));
    const uint8_t flags[]={0x31,0x32,0x38};
    for (size_t i=0;i<sizeof(flags);++i) { bad[0]=flags[i]; append(bad,sizeof(bad)); }
    bad[0]=0x30; bad[10]='B'; append(bad,sizeof(bad));
    uint8_t large[303]={0x30,0xac,2};
    append(large,sizeof(large)); append(publish_data,sizeof(publish_data));
    assert(!strcmp(run_session(),"disconnected") && delivered==2 && cloud.rejected==6);
    busy=true; append(acks,sizeof(acks)); append(publish_data,sizeof(publish_data));
    assert(!strcmp(run_session(),"disconnected") && delivered==2 && cloud.rejected==7);
    assert(cloud.last_failed && !strcmp(cloud.last_reject,"local_busy") && cloud.rejected_bytes==6);
    busy=false;
    append(acks,sizeof(acks)); stream[3]=5; assert(!strcmp(run_session(),"not_authorized"));
    append(acks,sizeof(acks)); stream[3]=4; assert(!strcmp(run_session(),"credentials_refused"));
    append(acks,sizeof(acks)); stream[3]=3; assert(!strcmp(run_session(),"broker_unavailable"));
    append(acks,sizeof(acks)); stream[3]=2; assert(!strcmp(run_session(),"client_id_refused"));
    append(acks,sizeof(acks)); stream[3]=1; assert(!strcmp(run_session(),"protocol_refused"));
    append(acks,sizeof(acks)); stream[2]=1; assert(!strcmp(run_session(),"connack_session"));
    append(acks,sizeof(acks)); stream[8]=128; assert(!strcmp(run_session(),"subscribe_failed"));
    append(acks,sizeof(acks)); stream[7]=2; assert(!strcmp(run_session(),"subscribe_failed"));
    uint8_t malformed[]={0x30,0x80,0x80};
    append(malformed,3); assert(!strcmp(run_session(),"protocol"));
    malformed[2]=0; append(malformed,3); assert(!strcmp(run_session(),"protocol"));
    malformed[2]=33; append(malformed,3); assert(!strcmp(run_session(),"protocol"));
    short_reads=1;
    append(acks,sizeof(acks)); append(publish_data,2); assert(!strcmp(run_session(),"packet_timeout"));
    assert(!strcmp(run_session(),"ack_timeout"));
    append(acks,sizeof(acks)); assert(!strcmp(run_session(),"ping_timeout"));
    assert(sent[sent_len-2]==0xc0 && !sent[sent_len-1]);
    bad_read_len=true;
    assert(!strcmp(run_session(),"tls_failed") && delivered==2);
    bad_read_len=false;
    bad_tls=true;
    assert(!strcmp(run_session(),"tls_failed") && !sent_len);
    power=false;
    assert(!strcmp(run_session(),"off") && !sent_len && delivered==2);
}

static void link_metrics(void)
{
    init_test(false);
    unsigned start=(unsigned)clock_ms;
    tcp_ms=25; tls_work_ms=301; rx_ms=13; split=4;
    append(acks,sizeof(acks));
    assert(!strcmp(run_session(),"disconnected"));
    d1_network_status_t st={0};
    d1_cloud_status(&st);
    struct d1_link_times t=st.times;
    assert(t.start==start && t.calls==2 && t.first==25 && t.longest==301 && t.total==326);
    // Total counts only time inside esp_tls_conn_new_async, excluding poll delays.
    assert(t.auth==start+t.total+21);
    assert(t.ack==t.auth+13 && t.sub==t.ack+1+2*13+1);
    start=(unsigned)clock_ms;
    tcp_ms=9000;
    assert(!strcmp(run_session(),"tcp_timeout"));
    d1_cloud_status(&st);
    t=st.times;
    assert(t.start==start && t.calls==1 && t.first==7000 && t.total==7000 && t.longest==7000);
    assert(!t.auth && !t.ack && !t.sub);
    tcp_ms=0; cancel_epoch=true;
    assert(!strcmp(run_session(),"off"));
    d1_cloud_status(&st);
    t=st.times;
    assert(!t.start && !t.calls && !t.first && !t.total && !t.longest && !t.auth && !t.ack && !t.sub);
}

static void tls_deadlines(void)
{
    init_test(false);
    int64_t start=clock_ms;
    tcp_ms=10000;
    assert(!strcmp(run_session(),"tcp_timeout") && !sent_len);
    assert(attempts==1 && clock_ms-start==7000);
    // A slow, recoverable connection, then a full authenticated subscription.
    start=clock_ms;
    tcp_ms=5500; handshake_ms=41500;
    append(acks,sizeof(acks)); append(publish_data,sizeof(publish_data));
    assert(!strcmp(run_session(),"disconnected") && delivered==1 && cloud.accepted==1);
    assert(clock_ms-start>=47000 && clock_ms-start<47100);
    start=clock_ms;
    handshake_ms=50000;
    assert(!strcmp(run_session(),"tls_timeout") && !sent_len);
    assert(clock_ms-start>=50500 && clock_ms-start<50530);
    // The broker ACK budget starts after the handshake and CONNECT write.
    start=clock_ms;
    tcp_ms=0; handshake_ms=44000; short_reads=1;
    assert(!strcmp(run_session(),"ack_timeout") && sent_len && sent[0]==0x10);
    assert(clock_ms-start>=52000 && clock_ms-start<52100);
    short_reads=0;
    bad_phase=true;
    assert(!strcmp(run_session(),"tls_failed") && !sent_len);
    bad_phase=false;
    cut_power=true;
    assert(!strcmp(run_session(),"off") && !sent_len);
    cut_power=false; power=true;
    cancel_epoch=true;
    start=clock_ms;
    assert(!strcmp(run_session(),"off") && !cloud.enabled && !sent_len);
    assert(clock_ms-start<50 && delivered==1);
}

// The network boundary uses real MQTT bytes and the production renderer. The
// TLS transport, simulated clock, NVS commit and hardware scan remain fakes.
static uint8_t live_pixels[D1_RENDER_TEXT_STORAGE];
static d1_render_image_t live;
static const char *render_message(const uint8_t *p,size_t n)
{
    d1_network_status_t st={0};
    d1_network_get_status(&st);
    assert(st.connected && st.time_synced && st.subscribed && !strcmp(st.cloud,"online"));
    assert(!strcmp(st.topic,"LED001") && led_on(&st,500));
    d1_render_result_t rc=d1_render_text(&live,live_pixels,sizeof(live_pixels),p,n);
    return rc==D1_RENDER_OK ? NULL : d1_render_reason(rc);
}

static void push(const char *topic,const char *text)
{
    size_t t=strlen(topic),n=strlen(text);
    size_t total=2+t+n;
    assert(t<=64 && total<=4096);
    uint8_t fixed[]={0x30,(uint8_t)(total<128?total:((total&127)|128)),(uint8_t)(total>>7)};
    uint8_t head[]={0,(uint8_t)t};
    append(fixed,total<128?2:3);
    append(head,2);
    append((const uint8_t*)topic,t);
    append((const uint8_t*)text,n);
}

static void bemfa_uid(void)
{
    init_test(false);
    d1_network_config_t c=fixture();
    memset(c.ap_password,0,sizeof(c.ap_password));
    memset(c.appid,0,sizeof(c.appid)); memset(c.secret,0,sizeof(c.secret));
    strcpy(c.topic,"LED001");
    fill(c.uid,32,'0'); c.uid[0]='A'; c.uid[31]='f'; // synthetic test data only
    assert(d1_network_config_valid(&c));
    assert(d1_network_configure(&c)==ESP_ERR_INVALID_ARG);
    assert(d1_network_configure_usb(&c)==ESP_OK);
    advance(1);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    assert(advance(1).connected && !cloud.enabled && saves==1);
    struct timeval tv={1735689600,0};
    sync_event(&tv);
    assert(advance(1).time_synced && cloud.enabled && !strcmp(cloud.cfg.uid,c.uid));
    assert(!cloud.cfg.appid[0] && !cloud.cfg.secret[0]);
    assert(!strcmp(client_id,"d1BBBBBBBBBBBB"));
    unsigned retry=8;
    split=1;
    append(acks,sizeof(acks)); push("LED001","欢迎");
    assert(!strcmp(session(cloud.epoch,esp_tls_init(),&cloud.cfg,client_id,&retry),"disconnected"));
    assert(delivered==1 && cloud.accepted==1 && cloud.last_bytes==6 && retry==1);
    const uint8_t prefix[]={0x10,44,0,4,'M','Q','T','T',4,0x02,0,45,0,32};
    const uint8_t sub[]={0x82,11,0,1,0,6,'L','E','D','0','0','1',0};
    assert(sent_len==46+sizeof(sub) && !memcmp(sent,prefix,sizeof(prefix)));
    assert(!memcmp(sent+sizeof(prefix),c.uid,32) && !memcmp(sent+46,sub,sizeof(sub)));
    for (int test=0;test<4;test++) {
        from=sent_len=stream_len=0;
        append(acks,4); stream[2]=test==2?3:1;
        if (test==1) stream[3]=5;
        push("LED001","欢迎");
        append(acks+4,5);
        if (test==3) stream[stream_len-1]=128;
        push("LED001","欢迎");
        const char *why=session(cloud.epoch,esp_tls_init(),&cloud.cfg,client_id,&retry);
        const char *expect[]={"disconnected","not_authorized","connack_invalid","subscribe_failed"};
        assert(!strcmp(why,expect[test]) && delivered==2 && cloud.accepted==2);
        if (!test) assert(cloud.session_present && cloud.rejected==1);
    }
    d1_cloud_set(NULL);
    for (size_t i=0;i<sizeof(cloud.cfg.uid);++i) assert(!cloud.cfg.uid[i]);
    const d1_network_config_t base=c;
    for (int i=0;i<9;++i) {
        c=base;
        switch(i) {
        case 0: c.uid[31]=0; break;
        case 1: c.uid[32]='0'; break;
        case 2: c.uid[8]='G'; break;
        case 3: memset(c.uid,'a',sizeof(c.uid)); break;
        case 4: strcpy(c.appid,"mixed"); break;
        case 5: strcpy(c.secret,"mixed"); break;
        case 6: c.topic[0]=0; break;
        case 7: c.host[0]=0; break;
        case 8: c.topic[0]=c.host[0]=0; break;
        }
        assert(!d1_network_config_valid(&c));
        d1_cloud_set(&c); assert(!cloud.enabled);
    }
    c=fixture(); d1_cloud_set(&c);
    assert(cloud.enabled && !cloud.cfg.uid[0] && !strcmp(client_id,"d1BBBBBBBBBBBB"));
    assert(!strcmp(cloud.cfg.appid,c.appid) && !strcmp(cloud.cfg.secret,c.secret));
}

static void deliver_stream(void)
{
    unsigned backoff=8;
    from=sent_len=0;
    const char *why=session(cloud.epoch,esp_tls_init(),&cloud.cfg,client_id,&backoff);
    assert(!strcmp(why,"disconnected") && backoff==1 && from==stream_len);
    report(cloud.epoch,why,false,true);
    stream_len=0;
    // Verify the credential placement and exact subscription on the wire;
    // neither /set nor /up is part of the device-side topic.
    const uint8_t want[]={
        0x10,66,0,4,'M','Q','T','T',4,0xc2,0,45,0,14,
        'd','1','B','B','B','B','B','B','B','B','B','B','B','B',
        0,12,'a','a','a','a','a','a','a','a','a','a','a','a',
        0,24,'z','z','z','z','z','z','z','z','z','z','z','z',
             'z','z','z','z','z','z','z','z','z','z','z','z',
        0x82,11,0,1,0,6,'L','E','D','0','0','1',0
    };
    assert(sent_len==sizeof(want) && !memcmp(sent,want,sizeof(want)));
}

static void bemfa(void)
{
    d1_network_config_t c=fixture(), paired={0};
    strcpy(c.topic,"LED001");
    strcpy(paired.ap_password,c.ap_password);
    assert(d1_network_init(&paired,render_message,save)==ESP_OK);
    power=true;
    assert(!strcmp(advance(1000).mode,"off"));
    assert(d1_network_enter_ap()==ESP_OK);
    assert(!strcmp(advance(1).mode,"ap"));
    assert(d1_network_configure(&c)==ESP_OK);
    advance(1); advance(1000);
    assert(active && mode==WIFI_MODE_STA && !cloud.enabled);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    assert(advance(1).connected && saves==1 && !cloud.enabled);
    struct timeval tv={1735689600,0};
    sync_event(&tv);
    assert(advance(1).time_synced && cloud.enabled);
    // One byte at a time, including the UTF-8 multibyte boundaries.
    split=1;
    append(acks,sizeof(acks)); push("LED001","欢迎");
    push("led001","wrong case"); push("LED002","wrong board");
    push("LED001/set","command"); push("LED001/up","upload");
    push("LED001","\xe6\xac"); push("LED001","　"); push("LED001","\xf0\x9f\x90\x8d");
    deliver_stream();
    assert(cloud.accepted==1 && cloud.rejected==7 && cloud.last_bytes==6);
    uint8_t frame[96],other[96],expected[96];
    assert(cloud.last_failed && !strcmp(cloud.last_reject,"missing_glyph") && cloud.rejected_bytes==4);
    assert(live.width==32 && d1_render_welcome(expected));
    assert(d1_render_frame(&live,NULL,900000,frame)==D1_RENDER_OK && !memcmp(frame,expected,96));
    // Drop Wi-Fi. Do not reuse the previous session or clock authorization.
    uint32_t epoch=cloud.epoch;
    link_event(NULL,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,NULL); advance(1);
    assert(!valid(epoch) && !cloud.enabled);
    assert(d1_render_frame(&live,NULL,1800000,frame)==D1_RENDER_OK && !memcmp(frame,expected,96));
    advance(1500);
    link_event(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    assert(advance(1).connected && !cloud.enabled && saves==1);
    sync_event(&tv);
    assert(advance(1).time_synced && cloud.enabled);
    split=0;
    append(acks,sizeof(acks)); push("LED001","欢迎您进入AI时代");
    deliver_stream();
    assert(cloud.accepted==2 && cloud.rejected==7 && cloud.last_bytes==23);
    assert(live.width>48 && d1_render_frame(&live,NULL,0,frame)==D1_RENDER_OK);
    assert(d1_render_frame(&live,NULL,300000,other)==D1_RENDER_OK && memcmp(frame,other,96));
    char max[1026];
    fill(max,1024,'Q');
    split=13;
    append(acks,sizeof(acks)); push("LED001",max); deliver_stream();
    assert(cloud.accepted==3 && cloud.last_bytes==1024 && !cloud.last_failed && live.width==8192);
    assert(d1_render_frame(&live,NULL,136400000,frame)==D1_RENDER_OK);
    fill(max,1025,'R');
    append(acks,sizeof(acks)); push("LED001",max); deliver_stream();
    assert(cloud.last_failed && cloud.rejected_bytes==1025 && !strcmp(cloud.last_reject,"too_long"));
    assert(live.width==8192 && cloud.accepted==3 && cloud.rejected==8);
    append(acks,sizeof(acks)); push("LED001","坏\xff"); deliver_stream();
    assert(cloud.last_failed && !strcmp(cloud.last_reject,"bad_utf8"));
    append(acks,sizeof(acks)); push("LED001","A\nB"); deliver_stream();
    assert(cloud.last_failed && !strcmp(cloud.last_reject,"control") && cloud.rejected_bytes==3);
    append(acks,sizeof(acks)); push("LED001"," "); deliver_stream();
    assert(cloud.last_failed && !strcmp(cloud.last_reject,"empty"));
    char big[4089]; fill(big,4088,'X');
    append(acks,sizeof(acks)); push("LED001",big); push("LED001","欢😀迎"); deliver_stream();
    d1_network_status_t st={0}; d1_cloud_status(&st);
    assert(!st.last_failed && st.accepted==4 && st.rejected==12 && st.last_bytes==10 && st.last_replaced==1);
    assert(st.reject_ms>0 && !strcmp(st.last_reject,"too_long") && st.rejected_bytes==4088);
    assert(live.width==40 && d1_render_frame(&live,NULL,0,frame)==D1_RENDER_OK);
    assert(d1_render_text(&live,live_pixels,sizeof(live_pixels),(const uint8_t*)"欢?迎",7)==D1_RENDER_OK);
    assert(d1_render_frame(&live,NULL,0,other)==D1_RENDER_OK && !memcmp(frame,other,96));
}

int main(int argc,char **argv)
{
    assert(argc==2);
    load_font();
    if (!strcmp(argv[1],"policy")) config_test();
    else if (!strcmp(argv[1],"pair")) pairing();
    else if (!strcmp(argv[1],"provision")) provisioning();
    else if (!strcmp(argv[1],"radio")) radio_updates();
    else if (!strcmp(argv[1],"metrics")) link_metrics();
    else if (!strcmp(argv[1],"rollback")) rollback();
    else if (!strcmp(argv[1],"codec")) codec();
    else if (!strcmp(argv[1],"mqtt")) mqtt();
    else if (!strcmp(argv[1],"tls_deadlines")) tls_deadlines();
    else if (!strcmp(argv[1],"bemfa")) bemfa();
    else if (!strcmp(argv[1],"uid")) bemfa_uid();
    else if (!strcmp(argv[1],"usb")) usb_only();
    else if (!strcmp(argv[1],"phone_keys")) phone_keys();
    else if (!strcmp(argv[1],"phone_rollback")) phone_rollback();
    else if (!strcmp(argv[1],"phone_account")) phone_account();
    else if (!strcmp(argv[1],"calibration")) usb_calibration();
    else if (!strcmp(argv[1],"usb_rollback")) usb_rollback();
    else return 2;
    return 0;
}
