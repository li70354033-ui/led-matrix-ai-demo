// Physically opened, single-client commissioning. The random token fences
// browser requests, not RF access. This open AP provides no link encryption.
#include "d1_setup.h"
#include "d1_store.h"
#include "d1_policy.h"
#include "freertos/FreeRTOS.h"
#include "bootloader_random.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NETS=16, IDLE_MS=300000, HARD_MS=600000 };
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
#define TAKE() portENTER_CRITICAL(&mux)
#define GIVE() portEXIT_CRITICAL(&mux)
typedef struct { char ssid[33]; int rssi; } access_t;
static struct {
    bool on, radio, grant, submit, scan, running, done, closing;
    int64_t start, touched, scan_at;
    char token[33], name[33];
    unsigned count;
    access_t list[NETS];
} session;
static char next_name[33];
static unsigned generation;
static bool handler;
static int64_t now_ms(void) {return esp_timer_get_time()/1000;}
static void digits(char *out,size_t n)
{
    for (size_t i=0;i<n;i++) {
        uint8_t b;
        do {esp_fill_random(&b,1);} while (b>=250);
        out[i]=(char)('0'+b%10);
    }
    out[n]=0;
}
void d1_setup_init(void)
{
    // Called once, before starting Wi-Fi or any ADC consumers.
    bootloader_random_enable();
    memcpy(next_name,"D1-",3);
    digits(next_name+3,4);
    bootloader_random_disable();
}
static void revoke(void)
{
    session.grant=false;
    d1_wipe(session.token,sizeof(session.token));
    session.scan=false;
    session.count=0;
    d1_wipe(session.list,sizeof(session.list));
}
static bool valid(int64_t t)
{
    if (!session.on || t-session.start>=HARD_MS || t-session.touched>=IDLE_MS) return false;
    return true;
}
static bool same(const char *token)
{
    return *session.token && token && strlen(token)==32 &&
        d1_safe_equal((const uint8_t*)token,(const uint8_t*)session.token,32);
}
static bool accept(const char *token,int64_t t)
{
    return valid(t) && session.radio && !session.submit && !session.closing && same(token) && session.grant;
}
bool d1_setup_open(void)
{
    int64_t t=now_ms();
    TAKE();
    bool ok=!session.on && *next_name;
    if (ok) {
        d1_wipe(&session,sizeof(session));
        session.on=true;
        session.start=session.touched=t;
        memcpy(session.name,next_name,sizeof(session.name));
    }
    GIVE();
    return ok;
}
bool d1_setup_active(void) {TAKE();bool r=session.on;GIVE();return r;}
bool d1_setup_expired(void) {int64_t t=now_ms();TAKE();bool r=!valid(t);GIVE();return r;}
bool d1_setup_ready(void)
{
    int64_t t=now_ms();
    TAKE();bool r=valid(t) && session.radio && !session.submit;GIVE();return r;
}
bool d1_setup_ap(char out[33],char pass[64])
{
    int64_t t=now_ms();
    TAKE();
    bool ok=valid(t);
    if (ok) {memcpy(out,session.name,33);memset(pass,0,64);}
    GIVE();
    return ok;
}
static void completed(void *arg,esp_event_base_t base,int32_t event,void *data)
{
    (void)arg;(void)base;(void)event;(void)data;
    TAKE(); if (session.running) session.done=true; GIVE();
}
void d1_setup_radio(bool ready)
{
    if (ready) {
        // Rotate the next session name. Preserve this name on failed trials.
        char fresh[5];
        digits(fresh,4);
        if (!strcmp(fresh,next_name+3))
            fresh[3]=fresh[3]=='9'?'0':(char)(fresh[3]+1);
        memcpy(next_name+3,fresh,5);
        if (!handler) handler=esp_event_handler_register(WIFI_EVENT,WIFI_EVENT_SCAN_DONE,completed,NULL)==ESP_OK;
    }
    TAKE();
    bool stop=session.running;
    session.radio=ready && session.on;
    session.closing=session.submit=session.running=session.scan=session.done=false;
    session.count=0;
    revoke();
    GIVE();
    if (stop) {esp_wifi_scan_stop();esp_wifi_clear_ap_list();}
}
void d1_setup_close(void)
{
    d1_setup_radio(false);
    TAKE();d1_wipe(&session,sizeof(session));GIVE();
}
void d1_setup_disconnected(void)
{
    TAKE();
    if (session.radio && !session.submit && !session.closing) revoke();
    GIVE();
}
bool d1_setup_claim(char out[33])
{
    uint8_t bytes[16];
    if (!d1_setup_ready()) return false;
    esp_fill_random(bytes,sizeof(bytes));
    static const char hex[]="0123456789abcdef";
    int64_t t=now_ms();
    TAKE();
    bool ok=valid(t) && session.radio && !session.submit && !session.closing;
    if (ok) {
        // A reload or a handoff from the captive browser starts a new epoch.
        ++generation;
        session.grant=true;
        session.touched=t;
        for (int i=0;i<16;i++) {
            session.token[i*2]=hex[bytes[i]>>4];
            session.token[i*2+1]=hex[bytes[i]&15];
        }
        session.token[32]=0;
        memcpy(out,session.token,33);
    }
    GIVE();
    d1_wipe(bytes,sizeof(bytes));
    return ok;
}
int d1_setup_auth(const char *token)
{
    int64_t t=now_ms();
    TAKE();
    int r=accept(token,t)?2:0;
    GIVE();
    return r;
}
bool d1_setup_touch(const char *token)
{
    int64_t t=now_ms();
    TAKE();
    bool ok=accept(token,t);
    if (ok) session.touched=t;
    GIVE();
    return ok;
}
void d1_setup_finish(const char *token)
{
    int64_t t=now_ms();
    TAKE();
    if (accept(token,t)) session.closing=true;
    GIVE();
}
void d1_setup_cancel(const char *token)
{
    TAKE();if (!session.submit && !session.closing && same(token)) revoke();GIVE();
}
bool d1_setup_scan(const char *token)
{
    int64_t t=now_ms();
    TAKE();
    bool ok=accept(token,t);
    if (ok && !session.running) {session.scan=true;session.touched=t;}
    GIVE();
    return ok;
}
void d1_setup_view(d1_setup_view_t *v)
{
    int64_t t=now_ms();
    memset(v,0,sizeof(*v));
    TAKE();
    v->active=valid(t);
    v->ready=v->active && session.radio && !session.submit;
    if (v->ready) {
        v->granted=session.grant;
        v->challenge=generation;
        memcpy(v->name,session.name,33);
    }
    GIVE();
}
// Only return UTF-8 SSIDs suitable for typing into the same form.
static bool readable(const unsigned char *s)
{
    if (!*s) return false;
    while (*s) {
        unsigned c=*s++;
        if (c<32 || c==127) return false;
        if (c<128) continue;
        if (c<194 || c>244 || (c==224 && *s<160) || (c==237 && *s>=160) ||
            (c==240 && *s<144) || (c==244 && *s>=144)) return false;
        for (int i=c<224?1:c<240?2:3;i>0;i--) if ((*s++&192)!=128) return false;
    }
    return true;
}
void d1_setup_tick(void)
{
    int64_t t=now_ms();
    TAKE();
    bool start=session.scan && valid(t) && session.radio && session.grant && !session.running;
    if (start) {
        session.scan=false;
        session.scan_at=t;
        session.done=false;
        session.running=handler;
    }
    bool finish=session.running && session.done;
    bool abort=session.running && (!session.grant || t-session.scan_at>7000);
    GIVE();
    if (start && handler) {
        wifi_scan_config_t cfg={0};
        cfg.scan_time.active.min=30;
        cfg.scan_time.active.max=80;
        if (esp_wifi_scan_start(&cfg,false)!=ESP_OK) abort=true;
    }
    if (!finish && !abort) return;
    access_t seen[NETS]={0};
    unsigned n=0;
    uint16_t count=NETS;
    wifi_ap_record_t *aps=abort?NULL:calloc(NETS,sizeof(*aps));
    if (abort) esp_wifi_scan_stop();
    if (aps && esp_wifi_scan_get_ap_records(&count,aps)==ESP_OK) {
        for (unsigned i=0;i<count && i<NETS;i++) {
            wifi_ap_record_t *a=aps+i;
            a->ssid[32]=0;
            if ((a->authmode!=WIFI_AUTH_WPA2_PSK && a->authmode!=WIFI_AUTH_WPA_WPA2_PSK &&
                a->authmode!=WIFI_AUTH_WPA2_WPA3_PSK) || !readable(a->ssid)) continue;
            unsigned k=0;
            while (k<n && strcmp(seen[k].ssid,(char*)a->ssid)) k++;
            if (k==n) {memcpy(seen[n].ssid,a->ssid,33);seen[n++].rssi=a->rssi;}
        }
    } else esp_wifi_clear_ap_list();
    free(aps);
    TAKE();
    session.running=session.done=false;
    session.count=n;
    memcpy(session.list,seen,sizeof(seen));
    GIVE();
}
size_t d1_setup_list(const char *token,char *buf,size_t cap)
{
    int64_t t=now_ms();
    access_t seen[NETS];
    TAKE();
    bool ok=accept(token,t);
    unsigned count=session.count;
    bool busy=session.running || session.scan;
    if (ok) memcpy(seen,session.list,sizeof(seen));
    GIVE();
    if (!ok || !buf || cap<64) return 0;
    size_t pos=0;
#define ADD(...) do {int w=snprintf(buf+pos,cap-pos,__VA_ARGS__); if(w<0 || (size_t)w>=cap-pos) return 0; pos+=(size_t)w;} while(0)
    d1_network_status_t net={0};
    d1_network_get_status(&net);
    // This list is gated by the active setup session above. Topic and host have
    // already passed the alphanumeric and DNS validators in d1_network.c.
    bool bound=d1_store_bound();
    ADD("{\"busy\":%s,\"bound\":%s,\"has_wifi\":%s,\"reason\":\"%s\",",busy?"true":"false",
        bound?"true":"false",net.has_wifi?"true":"false",net.trial_reason?net.trial_reason:"none");
    ADD("\"topic\":\"%s\",\"host\":\"%s\",\"cloud_state\":\"%s\",\"cloud_error\":\"%s\",\"nets\":[",
        bound?net.topic:"",bound?net.host:"",net.before_ap?net.before_ap:"off",
        net.binding_error?net.binding_error:"none");
    for (unsigned i=0;i<count;i++) {
        char esc[65];unsigned n=0;
        for (char *p=seen[i].ssid;*p;p++) {
            if (*p=='"' || *p=='\\') esc[n++]='\\';
            esc[n++]=*p;
        }
        esc[n]=0;
        ADD("%s{\"ssid\":\"%s\",\"rssi\":%d}",i?",":"",esc,seen[i].rssi);
    }
    ADD("]}");
#undef ADD
    return pos;
}
const char *d1_setup_submit(const char *token,const char *form)
{
    if (d1_setup_auth(token)!=2) return "unauthorized";
    if (!form || !*form || strlen(form)>1536) return "invalid_form";
    size_t len=strlen(form)+1;
    char *copy=malloc(len);
    if (!copy) return "busy";
    memcpy(copy,form,len);
    d1_network_config_t cfg;
    bool parsed=d1_phone_form(copy,&cfg);
    d1_wipe(copy,len);free(copy);
    if (parsed && !*cfg.ssid && !d1_network_use_saved_wifi(&cfg)) {
        d1_wipe(&cfg,sizeof(cfg));
        return "invalid_wifi";
    }
    const char *why="invalid_form";
    if (parsed && d1_network_config_valid(&cfg)) {
        int64_t t=now_ms();
        TAKE();
        bool ok=accept(token,t);
        if (ok) {session.submit=true;session.touched=t;}
        GIVE();
        why="unauthorized";
        if (ok) {
            esp_err_t rc=d1_store_phone(&cfg);
            TAKE();
            if (same(token)) {
                if (rc==ESP_OK) revoke();
                else session.submit=false;
            }
            GIVE();
            why=rc==ESP_OK?NULL:"busy";
        }
    } else if (parsed) why=*cfg.uid?"invalid_cloud":"invalid_wifi";
    d1_wipe(&cfg,sizeof(cfg));
    return why;
}
