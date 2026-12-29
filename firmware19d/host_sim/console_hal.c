// Host transport and device mock. The command parser, patterns, text renderer,
// motion and framebuffer below are compiled directly from device sources.
#define _CRT_SECURE_NO_WARNINGS
#define D1_RENDER_HOST_TEST 1
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#ifdef _MSC_VER
#define strtok_r strtok_s
#define __attribute__(x)
static int pop(unsigned n){int k=0;while(n){k+=n&1;n>>=1;}return k;}
#define __builtin_popcount pop
#endif
#define ESP_OK 0
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_INVALID_STATE 2
#define CONFIG_D1_ALLOW_LED_POWER 1
#define ESP_RST_POWERON 1
#define ESP_RST_EXT 2
#define ESP_RST_SW 3
#define ESP_RST_USB 4
typedef int esp_reset_reason_t;
#define pdMS_TO_TICKS(t) (t)
#define pdPASS 1
#define portMAX_DELAY 999
#define MALLOC_CAP_SPIRAM 0
#define ESP_OTA_IMG_UNDEFINED 42
#define FW_TEST 1
typedef unsigned TickType_t;
typedef int SemaphoreHandle_t, esp_err_t, esp_log_level_t, esp_ota_img_states_t;
typedef struct {const char *label;} esp_partition_t;
typedef struct {int tx_buffer_size,rx_buffer_size;} usb_serial_jtag_driver_config_t;
static int64_t now=1000000;
static int64_t esp_timer_get_time(void){return now;}
#define ESP_LOG_WARN 2
#define ESP_LOG_NONE 0
#define pdTRUE 1
static int fake_take(int a,int b){(void)a;(void)b;return 1;}
#define xSemaphoreTake(a,b) fake_take(a,b)
#define xSemaphoreGive(a) ((void)0)
#define xSemaphoreCreateMutex() 1
#define xTaskCreatePinnedToCore(a,b,c,d,e,f,g) ((void)&a,pdPASS)
#define vTaskDelay(a) ((void)(now+=(int64_t)(a)*1000))
#define usb_serial_jtag_driver_install(a) ((void)(a),ESP_OK)
#define usb_serial_jtag_vfs_use_driver() ((void)0)
static jmp_buf boot_done;
static int first_read(void){longjmp(boot_done,1);return 0;}
#define usb_serial_jtag_read_bytes(a,b,c) first_read()
#define usb_serial_jtag_write_bytes(a,b,c) fwrite(a,1,b,stdout)
#define usb_serial_jtag_wait_tx_done(x) ((void)0)
#define esp_restart() abort()
#define esp_ota_get_running_partition() NULL
#define esp_ota_get_next_update_partition(x) NULL
#define esp_ota_get_state_partition(a,b) (*(b)=0,0)
#define esp_log_level_set(a,b) ((void)0)
#define esp_get_idf_version() "mock"
#define esp_reset_reason() 1
#define esp_get_free_heap_size() 0u
#define esp_get_minimum_free_heap_size() 0u
#define heap_caps_get_free_size(x) 0u
#define heap_caps_get_minimum_free_size(x) 0u
#define heap_caps_get_largest_free_block(x) 0u
#include "d1_power.h"
#include "d1_scan.h"
static bool flow, rail, ota, fault, denied, trial;
static int cc=3000;
static bool paused_by_usb, awake;
static unsigned pauses,hold_pct;
#include <time.h>
static time_t wall_time;
static time_t simulated_clock(time_t *out){if(out)*out=wall_time;return wall_time;}
static uint32_t current_session, committed, ticket;
static d1_scan_stats_t scan={.refresh_hz=200,.spi_hz=10000000};
void d1_power_get_status(d1_power_status_t *out)
{
    *out=(d1_power_status_t){.power_state="off",.reason="usb_default",.usb_current="default",
        .attached_snk=-1,.cc_age_ms=-1,.reg08=-1,.reg09=-1,.sample_age_ms=-1};
    if (flow) *out=(d1_power_status_t){.power_state=rail?"ready":"off",.usb_current="3A",
        .usb_state=paused_by_usb&&!awake?D1_USB_SUSPENDED:D1_USB_ACTIVE,
        .usb_paused=paused_by_usb,.usb_pauses=pauses,
        .power_session=current_session,.ina219=true,.wifi_allowed=!denied&&(!paused_by_usb||awake),
        .greeting_allowed=!current_session,.cc_ma=cc,.pwr_pg=1,.arm_fb=rail,.ledpwr=rail,
        .led_in_en=rail,.led_pwr_en=rail,.display_arm=rail,.fault_latched=fault,.fault_count=fault};
}
esp_err_t d1_power_request(bool on){
    if(on)return ESP_ERR_INVALID_STATE;
    paused_by_usb=false;rail=scan.running=false;scan.brightness=0;return ESP_OK;
}
esp_err_t d1_power_start_greeting(d1_usb_state_t source){
    if(!flow||rail||fault||source!=D1_USB_ACTIVE||scan.brightness)return ESP_ERR_INVALID_STATE;
    ++current_session;rail=scan.running=true;return ESP_OK;
}
esp_err_t d1_power_resume_screen(d1_usb_state_t source,uint32_t session){
    if(!session||current_session!=session)return ESP_ERR_INVALID_STATE;
    if(paused_by_usb&&(!awake||cc!=3000||fault))return ESP_ERR_INVALID_STATE;
    paused_by_usb=false;
    return d1_power_start_greeting(source);
}
static unsigned heartbeats;
bool d1_power_keep_greeting(uint32_t session){
    if (!rail||fault||current_session!=session) return false;
    ++heartbeats;return true;
}
bool d1_power_test_suspend(void){
    if(!rail||fault||pauses)return false;
    paused_by_usb=true;awake=rail=scan.running=false;scan.brightness=0;++pauses;
    return true;
}
static bool interrupt_save;
bool d1_power_test_storage_suspend(void){
    interrupt_save=rail&&!fault&&!pauses;return interrupt_save;
}
esp_err_t d1_power_storage_stop(uint32_t session){
    if(!rail||fault||current_session!=session)return ESP_ERR_INVALID_STATE;
    if(interrupt_save){
        interrupt_save=false;
        return d1_power_test_suspend()?ESP_OK:ESP_ERR_INVALID_STATE;
    }
    return d1_power_request(false);
}
esp_err_t d1_power_reset(void){return 1;}
int d1_power_take_peak_ua(void){return -1;}
bool d1_power_next_fault(uint32_t seq,d1_power_fault_t *out){
    if(seq||flow) return false;
    *out=(d1_power_fault_t){.seq=1,.reason="arm_fell",.prior_state="ready",
        .time_ms=110,.sample_ms=105,.sample_pg=1,.sample_arm_fb=1,.sample_cc_ma=1500,.arm_fall_count=1};
    return true;
}
void d1_scan_get_stats(d1_scan_stats_t *out){*out=scan;}
esp_err_t d1_scan_set_brightness(uint8_t n){
    if(n&&(!rail||(n>8&&n!=15)))return ESP_ERR_INVALID_STATE;
    scan.brightness=n;return ESP_OK;
}
esp_err_t d1_scan_set_refresh(uint16_t n){return n<100 || n>400;}
esp_err_t d1_scan_set_la(bool on){(void)on;return ESP_OK;}
esp_err_t d1_scan_submit(const uint8_t frame[96]){(void)frame;return ESP_OK;}
const uint8_t *d1_test_matrix16;
size_t d1_test_matrix16_bytes;
#include "d1_pattern.c"
#include "d1_render.c"
#include "d1_display.c"
#include "d1_policy.c"
#include "d1_store.h"
#include "d1_web.h"
#include "d1_selftest.h"
#include "network_validator.inc"
esp_err_t d1_scan_submit_tagged(const uint8_t f[96],uint32_t id,uint32_t *t){
    if((from_cloud||ui.kind!=D1_UI_NONE)&&scan.brightness>8) abort();
    committed=id; ++ticket; ++scan.swaps;
    if(t)*t=ticket;return d1_scan_submit(f);
}
uint32_t d1_scan_committed(uint32_t *id){if(id)*id=committed;return ticket;}
void d1_scan_mark(const char *tag,bool on){(void)tag;(void)on;}
const char *d1_scan_set_dbgpin(const char *m){return strcmp(m,"off")?"invalid":NULL;}
const char *d1_scan_dbgpin(void){return "off";}
const char *d1_selftest_run(d1_selftest_result_t *r){(void)r;return "not_authorized";}
static uint8_t saved[D1_RENDER_MAX_TEXT];
static size_t saved_len;
static unsigned writes;
static d1_play_t saved_play;
static bool saved_prefs,saved_phone,fail_store;
static d1_network_config_t profile;
const char *d1_store_status(void){return saved_len||saved_prefs?"saved":"default";}
bool d1_store_paired(void){return false;}
bool d1_store_bound(void){return profile.topic[0]!=0;}
bool d1_store_pair(char *s){(void)s;return false;}
void d1_store_changed(void){}
bool d1_store_restored(void){return saved_len!=0;}
bool d1_store_same(const uint8_t *s,size_t n){return s&&n&&n==saved_len&&!memcmp(s,saved,n);}
bool d1_store_has_prefs(void){return saved_prefs;}
bool d1_store_phone_text(void){return saved_phone;}
d1_play_t d1_store_prefs(void){return saved_prefs?saved_play:D1_PLAY_DEFAULT;}
static bool equal_prefs(const d1_play_t *p,d1_play_t a){
    return d1_play_valid(p)&&p->bright==a.bright&&p->speed==a.speed&&p->right==a.right&&p->force==a.force;
}
bool d1_store_play_same(const uint8_t *s,size_t n,const d1_play_t *p,bool phone){
    if(!equal_prefs(p,d1_store_prefs()))return false;
    return s?(phone==saved_phone&&d1_store_same(s,n)):(!n&&(saved_prefs||saved_len));
}
bool d1_store_play(const uint8_t *s,size_t n,const d1_play_t *p,bool phone){
    if(!d1_play_valid(p)||n>sizeof(saved)||!!s!=!!n)return false;
    if(d1_store_play_same(s,n,p,phone))return true;
    // A simulated flash write with live scan or LED rails is itself a test failure.
    if(rail||scan.running||scan.brightness||fault)abort();
    if(fail_store)return false;
    if(s){
        uint8_t check[D1_RENDER_MAX_TEXT];size_t len=0;unsigned replaced=0;
        if(d1_render_normalize(check,&len,s,n,&replaced)!=D1_RENDER_OK||replaced||len!=n)abort();
        memcpy(saved,s,n);saved_len=n;saved_phone=phone;
    }
    saved_prefs=saved_prefs||phone||!s||!equal_prefs(p,D1_PLAY_DEFAULT);
    saved_play=*p;
    ++writes;
    return true;
}
bool d1_store_message(const uint8_t *s,size_t n){
    d1_play_t p=d1_store_prefs();
    return s&&n&&d1_store_play(s,n,&p,false);
}
esp_err_t d1_store_usb(d1_network_config_t *c){
    if(rail||scan.running||!d1_network_config_valid(c))abort();
    profile=*c;trial=true;return ESP_OK;
}
esp_err_t d1_store_save_config(const d1_network_config_t *c){
    if(rail||scan.running||!d1_network_config_valid(c))abort();
    profile=*c;trial=false;return ESP_OK;
}
#include "d1_setup.h"
static d1_setup_view_t fake_setup;
static bool live_panel, provisioned;
static unsigned clicked,grants,exits,clients;
static unsigned mailbox_releases;
static bool mailbox_on, mailbox_live;
bool d1_mailbox_enabled(void){return mailbox_on;}
bool d1_mailbox_provision(char *params){(void)params;return false;}
void d1_mailbox_request(void){mailbox_live=true;}
void d1_mailbox_cancel(void){mailbox_live=false;}
bool d1_mailbox_overlay(char text[7]){
    if(mailbox_live) memcpy(text,"001234",7);
    return mailbox_live;
}
void d1_network_get_status(d1_network_status_t *s){
    *s=(d1_network_status_t){.mode=fake_setup.active?"ap":flow?"sta":"off",.reason="mock",.cloud="off",.trial=trial,
        .has_wifi=provisioned,.connected=provisioned&&!fake_setup.active,.hold_pct=hold_pct,.short_seq=clicked,.allowed=flow&&!denied,.clients=clients,
        .mailbox_seq=mailbox_releases,.mailbox_window=hold_pct>=30&&hold_pct<80,
        .last_trial=trial?"pending":"none"};
    if (provisioned) {
        strcpy(s->topic,"LED002");
        strcpy(s->host,"mqtt.bemfa.com");
        s->binding_error="not_authorized";
    }
    s->rssi=-83;
    if (s->connected) {
        s->ps_none=true;
        s->ip_ms=2301;
        s->times=(struct d1_link_times){.start=3164,.first=177,.calls=5,.total=531,
            .longest=290,.auth=3779,.ack=3812,.sub=3848};
    }
    if(fake_setup.active)strcpy(s->ap_ssid,"D1-1234");
}
bool d1_setup_active(void){return fake_setup.active;}
bool d1_setup_ready(void){return fake_setup.ready;}
void d1_setup_view(d1_setup_view_t *a){*a=fake_setup;}
bool d1_network_pause_for_pairing(void){return true;}
esp_err_t d1_network_enter_ap(void){return 1;}
esp_err_t d1_network_exit_ap(void){
    if(fake_setup.active){memset(&fake_setup,0,sizeof(fake_setup));++exits;}
    return ESP_OK;
}
esp_err_t d1_network_off(void){return ESP_OK;}
bool d1_power_wifi_allowed(void){return !denied;}
bool d1_power_ota_allowed(void){return false;}
bool d1_ota_busy(void){return ota;}
bool d1_ota_armed(void){return false;}
bool d1_ota_arm(const char *s){(void)s;return false;}
bool d1_ota_reboot_due(void){return false;}
void d1_ota_cancel(void){}
// Small mock of the SDK decoder, retaining exact binary lengths including NULs.
static int mbedtls_base64_decode(uint8_t *dst,size_t cap,size_t *len,const uint8_t *src64,size_t n){
    const char *chars="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if(n%4)return -1;
    unsigned v=0,bits=0,pad=0;*len=0;
    for(size_t i=0;i<n;i++){
        if(src64[i]=='='){if(++pad>2)return -1;continue;}
        const char *p=strchr(chars,src64[i]);
        if(!p||pad)return -1;
        v=(v<<6)|(unsigned)(p-chars);bits+=6;
        if(bits>=8){
            bits-=8;if(*len>=cap)return -1;
            dst[(*len)++]=(uint8_t)(v>>bits);
        }
    }
    return 0;
}
unsigned d1_sof_edge(void){return 0;}
void d1_sof_counts(unsigned *a,unsigned *b){*a=0;*b=0;}
#include "d1_pad.h"
static d1_pad_status_t joy={.state="idle"};
static bool joy_enabled;
bool d1_pad_init(void){return true;}
void d1_pad_enable(bool v){
    joy_enabled=v;joy.initialized=v;joy.searching=v;joy.state=v?"searching":"idle";
    if(!v){joy.connected=false;joy.buttons=0;}
}
void d1_pad_get(d1_pad_status_t*p){*p=joy;}
bool d1_pad_forget(void){if(!joy_enabled)return false;joy.bonded=false;return true;}
static uint8_t hi;
uint8_t d1_store_best(void){return hi;}
bool d1_store_save_best(uint8_t v){
    if(rail||scan.running||scan.brightness||fault)abort();
    if(fail_store)return false;
    hi=v;return true;
}
static uint16_t games_hi[4];
uint16_t d1_store_game_best(unsigned id){return id==0?hi:games_hi[id];}
bool d1_store_save_game_best(unsigned id,uint16_t v){
    if(!id)return d1_store_save_best((uint8_t)v);
    if(id>=4||rail||scan.running||scan.brightness||fault)abort();
    if(fail_store)return false;
    games_hi[id]=v;return true;
}
#define time simulated_clock
#include "d1_console.c"
#undef time
// Host events exercise the real boot, console, display and inbox supervisor.
// Jump out only at the first simulated USB read, never while holding the mutex.
static void boot_host(void)
{
    if(!setjmp(boot_done)) d1_console_run(true,true,true,true);
}
// No USB command is added to the device. Hex here preserves the exact bytes
// from the phone, including the two flag bytes and rejected malformed text.
static void mock_nearby(char *action)
{
    if(!strcmp(action,"play")){
        char out[D1_RESPONSE_BYTES];
        size_t n=d1_control_play(out,sizeof(out));
        if(n>=sizeof(out))abort();
        if(n){putchar('@');fwrite(out,1,n,stdout);putchar('\n');}
        else {start("play","busy");finish();}
        return;
    }
    uint8_t packet[4+D1_RENDER_MAX_TEXT+1];
    char *hex=strchr(action,' ');
    size_t n=0;
    if(hex){
        *hex++=0;
        n=strlen(hex)/2;
        if(n>sizeof(packet)||!d1_hex(hex,packet,n))abort();
    }
    unsigned count=0;
    const char *why=d1_control_nearby(action,n?packet:NULL,n,&count);
    start(action,why);put("\"replaced\":%u",count);finish();
}
static int transports(bool restore)
{
    uint32_t accepted=0;
    char buf[D1_RESPONSE_BYTES],line[2*D1_RENDER_MAX_TEXT+100];
    flow=true;
    if(restore){
        if(!fgets(line,sizeof(line),stdin))return 31;
        saved_len=strcspn(line,"\n");
        if(saved_len>sizeof(saved))return 32;
        memcpy(saved,line,saved_len);
        if(d1_display_cloud_text(saved,saved_len))return 33;
    }
    boot_host();
    intro_pending=false;
    while(fgets(line,sizeof(line),stdin)){
        line[strcspn(line,"\n")]=0;
        if(!strncmp(line,":tick ",6)||!strncmp(line,":stall ",7)){
            bool stall=line[1]=='s';
            int ms=atoi(line+(stall?7:6));
            now+=(int64_t)ms*1000;
            if(!stall&&rail)scan.frames+=(uint32_t)ms/5;
            publish();save_inbox();greeting_tick();if(live_panel)panel_tick();status("tick");
        } else if(!strncmp(line,":panel ",7)) {
            char *arg=line+7;
            if(!strncmp(arg,"phone ",6)){mock_nearby(arg+6);continue;}
            if(!live_panel){live_panel=true;intro_pending=true;}
            if(!strcmp(arg,"bound"))provisioned=true;
            if(!strcmp(arg,"key"))++clicked;
            if(!strcmp(arg,"enable_mailbox"))mailbox_on=true;
            if(!strcmp(arg,"release")){hold_pct=0;++mailbox_releases;}
            if(!strcmp(arg,"expire"))mailbox_live=false;
            if(!strncmp(arg,"pad ",4)){
                if(!joy_enabled)abort();
                joy.connected=true;joy.buttons=(uint8_t)atoi(arg+4);++joy.seq;
                joy.searching=false;joy.state="connected";
            }
            if(!strcmp(arg,"lost")){joy.connected=false;joy.buttons=0;++joy.disconnects;}
            if(!strcmp(arg,"pad_dark")&&!d1_control_pad_dark())abort();
            if(!strcmp(arg,"pad_release"))d1_control_pad_release();
            if(!strcmp(arg,"ap"))fake_setup=(d1_setup_view_t){.name="D1-1234",.active=true,.ready=true};
            if(!strcmp(arg,"claim_lost")){fake_setup.granted=false;fake_setup.challenge=++grants;clients=0;}
            if(!strcmp(arg,"grant")){
                if(!fake_setup.ready)abort();
                fake_setup.granted=true;fake_setup.challenge=++grants;clients=1;
            }
            if(!strncmp(arg,"time ",5))wall_time=(time_t)strtoll(arg+5,NULL,10);
            if(!strncmp(arg,"hold ",5))hold_pct=(unsigned)atoi(arg+5);
            if(!strcmp(arg,"suspend")){
                if(!rail||!current_session||fault)abort();
                paused_by_usb=true;awake=rail=scan.running=false;scan.brightness=0;++pauses;
            }
            if(!strcmp(arg,"awake"))awake=true;
            if(!strcmp(arg,"interrupt_save"))interrupt_save=true;
            if(!strcmp(arg,"fail_save"))fail_store=true;
            if(!strcmp(arg,"recover"))fail_store=false;
            if(!strcmp(arg,"client"))clients=1;
            if(!strcmp(arg,"exit"))memset(&fake_setup,0,sizeof(fake_setup));
            if(!strcmp(arg,"radio")&&!d1_control_prepare_radio())abort();
            panel_tick();status("panel");
        } else if(!strncmp(line,":mail ",6)){
            const char *err=d1_mailbox_accept((const uint8_t*)line+6,strlen(line+6),&accepted);
            start("mail",err);finish();
        } else if(!strcmp(line,":receipt")){
            bool shown,saved_ok;
            d1_mailbox_receipt(accepted,&shown,&saved_ok);
            start("receipt",NULL);put("\"shown\":%s,\"saved\":%s",tf(shown),tf(saved_ok));finish();
        } else if(!strncmp(line,":msg ",5)){
            const char *err=d1_cloud_receive((const uint8_t*)line+5,strlen(line+5));
            start("message",err);finish();
        } else if(!strncmp(line,":http ",6)){
            if(!d1_http_command(line+6,buf,sizeof(buf)))return 21;
            putchar('@');puts(buf);
        } else if(!strcmp(line,":bitmap")){
            uint8_t bitmap[96];
            for(unsigned i=0;i<96;++i) bitmap[i]=(uint8_t)(i*37+128);
            d1_scroll_params_t p={.width=48,.speed=80,.right=true};
            const char *why=d1_http_bitmap(bitmap,sizeof(bitmap),&p);
            start("bitmap",why);finish();
        } else if(!strcmp(line,":cfg")){
            esp_err_t rc=d1_control_save_config(&profile);
            start("cfg",rc?"save_failed":NULL);finish();
        } else if(!strcmp(line,":stats")){
            d1_play_t pref=d1_store_prefs();
            start("mock",NULL);
            put("\"heartbeats\":%u,",heartbeats);
            put("\"prefs\":%s,\"phone\":%s,\"bright\":%u,\"speed\":%u,\"right\":%s,\"force\":%s,\"exits\":%u,",
                tf(saved_prefs),tf(saved_phone),pref.bright,pref.speed,tf(pref.right),tf(pref.force),exits);
            put("\"width\":%u,\"gap\":%u,\"frames\":%u,\"swaps\":%u,\"writes\":%u,"
                "\"stored_bytes\":%u,\"session\":%u,\"bound\":%s",
                (unsigned)src.width,(unsigned)motion.gap,(unsigned)scan.frames,(unsigned)scan.swaps,
                writes,(unsigned)saved_len,(unsigned)current_session,tf(d1_store_bound()));
            finish();
        } else if(!strncmp(line,":ota ",5)){ota=line[5]=='1';status("mock");}
        else if(!strcmp(line,":denied")){denied=true;status("mock");}
        else if(!strcmp(line,":fault")){fault=true;status("mock");}
        else if(!strcmp(line,":cc")){cc=1500;status("mock");}
        else{
            for(const char *p=line;*p;p++)consume((uint8_t)*p);
            consume('\n');
        }
    }
    return 0;
}
int main(int argc,char **argv)
{
    static uint8_t font[245560];
    FILE *fp=fopen("matrix16.bin","rb");
    if(!fp || fread(font,1,sizeof(font),fp)!=sizeof(font))return 2;
    fclose(fp);
    d1_test_matrix16=font;
    d1_test_matrix16_bytes=sizeof(font);
    if(!d1_display_init(true))return 3;
    boot_ok=storage_ok=true;
    if(!d1_console_init())return 4;
    if(argc==2)return transports(!strcmp(argv[1],"--restore"));
    status("boot");events();events();
    int c;
    while((c=getchar())!=EOF)consume((uint8_t)c);
    return 0;
}
