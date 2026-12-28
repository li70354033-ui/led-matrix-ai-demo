// Host boundary for d1_store.c. Real render + cloud inbox + policy validators,
// deterministic flash and hash vectors, simulated network trial completion.
#define _CRT_SECURE_NO_WARNINGS
#define D1_RENDER_HOST_TEST 1
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include "vectors.h"

typedef int esp_err_t, SemaphoreHandle_t, nvs_handle_t, TickType_t;
enum { ESP_OK=0, ESP_FAIL, ESP_ERR_NVS_NOT_FOUND, ESP_ERR_NVS_INVALID_LENGTH,
       ESP_ERR_INVALID_STATE, ESP_ERR_INVALID_ARG, ESP_ERR_NVS_NOT_ENOUGH_SPACE,
       NVS_READWRITE=1, portMAX_DELAY=100, pdPASS=1, PSA_SUCCESS=0, PSA_ALG_SHA_256=256 };
static int64_t clock_us=1;
static int64_t esp_timer_get_time(void) { return clock_us; }
static bool open_error,read_error,write_error,commit_error,hash_error,crypto_error,no_mutex;
static unsigned locked;
#define xSemaphoreCreateMutex() (!no_mutex)
#define xSemaphoreTake(m,t) assert((m) && !locked++)
#define xSemaphoreGive(m) assert((m) && --locked==0)
#define xTaskCreatePinnedToCore(fn,n,z,p,h,t,c) ((void)(fn),pdPASS)
static void vTaskDelay(int ticks) { (void)ticks; abort(); }
typedef struct {
    size_t length;
    uint8_t data[1100];
} blob_t;
static blob_t durable[6], staged;
static int target=-1;
static unsigned writes,commits;
static int key_index(const char *key)
{
    if (!strcmp(key,"cloud_txt")) return 0;
    if (!strcmp(key,"snake_v1")) return 2;
    if (!strcmp(key,"pong_v1")) return 3;
    if (!strcmp(key,"brick_v1")) return 4;
    if (!strcmp(key,"race_v1")) return 5;
    assert(!strcmp(key,"binding"));
    return 1;
}
static int nvs_open(const char *ns,int mode,nvs_handle_t *out)
{
    assert(mode==NVS_READWRITE && !strcmp(ns,"matrix_d1"));
    if (open_error) return ESP_FAIL;
    *out=1;
    return ESP_OK;
}
static int nvs_get_blob(int h,const char *key,void *out,size_t *n)
{
    assert(h);
    if (read_error) return ESP_FAIL;
    const blob_t *b=&durable[key_index(key)];
    if (!b->length) return ESP_ERR_NVS_NOT_FOUND;
    if (*n<b->length) { *n=b->length; return ESP_ERR_NVS_INVALID_LENGTH; }
    memcpy(out,b->data,b->length);
    *n=b->length;
    return ESP_OK;
}
static int nvs_set_blob(int h,const char *key,const void *data,size_t n)
{
    assert(h && locked && n<=sizeof(staged.data) && target==-1);
    writes++;
    if (write_error) return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    target=key_index(key);
    memcpy(staged.data,data,n);
    staged.length=n;
    return ESP_OK;
}
static int nvs_commit(int h)
{
    assert(h && locked && target>=0);
    int idx=target;
    target=-1;
    if (commit_error) return ESP_FAIL;
    durable[idx]=staged;
    commits++;
    return ESP_OK;
}
static uint32_t esp_crc32_le(uint32_t seed,const uint8_t *p,size_t n)
{
    uint32_t v=~seed;
    while(n--) {
        v^=*p++;
        for(int i=0;i<8;++i) v=(v>>1)^((v&1)?0xedb88320u:0u);
    }
    return ~v;
}
static int psa_crypto_init(void) { return crypto_error?ESP_FAIL:PSA_SUCCESS; }
static int psa_hash_compute(int alg,const uint8_t *p,size_t n,uint8_t *out,size_t cap,size_t *len)
{
    assert(alg==PSA_ALG_SHA_256 && n==32 && cap==32);
    if (hash_error) return ESP_FAIL;
    const uint8_t *expected=!memcmp(p,TOKEN0,32)?sha0:!memcmp(p,TOKEN1,32)?sha1:
                            !memcmp(p,TOKEN2,32)?sha2:NULL;
    if (!expected) return ESP_FAIL;
    memcpy(out,expected,32);
    *len=32;
    return PSA_SUCCESS;
}
const uint8_t *d1_test_matrix16;
size_t d1_test_matrix16_bytes;
#include "d1_render.c"
#include "d1_pattern.c"
#include "d1_display.c"
#include "d1_policy.c"
static bool alloc_error;
static void *record_alloc(size_t n) { return alloc_error ? NULL : malloc(n); }
#define malloc record_alloc
#include "d1_store.c"
#undef malloc

static d1_power_status_t power;
static d1_scan_stats_t stats;
static d1_network_config_t got, trial;
static bool reject_trial;
static unsigned trials;
static const uint8_t hello[]="欢迎", news[]="欢迎您进入AI时代";
void d1_power_get_status(d1_power_status_t *out) { *out=power; }
void d1_scan_get_stats(d1_scan_stats_t *out) { *out=stats; }
esp_err_t d1_scan_set_refresh(uint16_t hz) { stats.refresh_hz=hz; return ESP_OK; }
void d1_scan_mark(const char *s,bool on) { (void)s; (void)on; }
esp_err_t d1_scan_submit_tagged(const uint8_t f[96],uint32_t id,uint32_t *ticket)
{
    (void)f; (void)id; (void)ticket; return ESP_OK;
}
uint32_t d1_scan_committed(uint32_t *id) { if(id) *id=0; return 0; }
// Network boundary only. The actual Wi-Fi agent calls the save callback
// after success. Reject malformed fixtures, never launch a radio here.
#include "network_validator.inc"
static esp_err_t try_config(const d1_network_config_t *c)
{
    assert(locked && d1_network_config_valid(c));
    if (reject_trial) return ESP_FAIL;
    trial=*c;
    trials++;
    return ESP_OK;
}

esp_err_t d1_network_configure(const d1_network_config_t *c)
{
    if (!c || !*c->ap_password) return ESP_ERR_INVALID_ARG;
    return try_config(c);
}
esp_err_t d1_network_configure_phone(const d1_network_config_t *c)
{
    assert(*c->ssid && !*c->ap_password);
    return try_config(c);
}
esp_err_t d1_network_configure_usb(const d1_network_config_t *c)
{
    if (!c || !*c->ssid || !d1_network_config_valid(c)) return ESP_ERR_INVALID_ARG;
    return try_config(c);
}

static bool reboot(void)
{
    // Reset volatile state; only the mock NVS key bytes survive.
    assert(!locked);
    target=-1;
    binding=(binding_t){0};
    inbox=(inbox_t){0};
    state="disabled"; available=false;
    storage=0; db=0; test.id=0; probe=false; from_cloud=false;
    power=(d1_power_status_t){.power_state="off",.pwr_pg=1};
    stats=(d1_scan_stats_t){.refresh_hz=200};
    clock_us=1;
    bool fail=no_mutex;
    no_mutex=false; assert(d1_display_init(true)); no_mutex=fail;
    memset(&got,0x5a,sizeof got);
    return d1_store_init(&got);
}
static void check_message(const uint8_t *msg,size_t n)
{
    assert(d1_store_restored() && d1_store_same(msg,n));
    uint8_t expected[D1_RENDER_TEXT_STORAGE], current[D1_RENDER_TEXT_STORAGE];
    d1_render_image_t got_text;
    d1_render_motion_t m;
    unsigned width;
    assert(d1_render_text(&got_text,expected,sizeof(expected),msg,n)==D1_RENDER_OK);
    assert(d1_display_snapshot(current,sizeof(current),&width,&m));
    assert(width==got_text.width && !memcmp(expected,current,got_text.bytes));
    // The controller applies the saved motion after storage initialization.
    assert(m.speed==30 && m.gap==(width<=48?6u:53u) && !m.force && !m.right);
    d1_display_status_t d;
    d1_display_status(&d);
    assert(d.cloud && !d.selftest && !d.paused && !d1_display_local_busy());
    assert(!strcmp(d.mode,width<=48?"static":"scroll"));
    assert(!power.ledpwr && !power.led_in_en && !power.display_arm && !stats.brightness);
}
static void expect_fallback(void)
{
    d1_display_status_t d;
    d1_display_status(&d);
    uint8_t expected[96];
    assert(!d1_store_restored() && !d.cloud && !d.selftest && d.width==32);
    assert(d1_render_welcome(expected) && !memcmp(expected,d.frame,96));
    assert(!power.ledpwr && !power.led_in_en && !power.display_arm && !stats.brightness);
}
static void inbox_case(void)
{
    assert(reboot() && !strcmp(d1_store_status(),"default"));
    expect_fallback();
    // No read of the legacy scene key is allowed by key_index(). Local
    // bitmaps, test patterns and brightness changes must not reach cloud_txt.
    uint8_t frame[96]={0};
    assert(!d1_display_bitmap(48,frame,sizeof(frame)));
    d1_store_changed();
    assert(!d1_display_test("checker")); d1_store_changed();
    assert(!d1_display_restore() && d1_display_probe_begin());
    uint32_t ticket=0;
    assert(d1_display_probe_submit(frame,&ticket));
    d1_display_probe_end(); d1_store_changed();
    assert(!writes && !commits);
    assert(!d1_display_cloud_text(hello,sizeof(hello)-1));
    assert(d1_store_message(hello,sizeof(hello)-1));
    assert(!strcmp(d1_store_status(),"saved") && writes==1 && commits==1);
    assert(reboot() && !strcmp(d1_store_status(),"restored"));
    check_message(hello,sizeof(hello)-1);
    assert(!d1_display_text("local")); d1_store_changed();
    assert(reboot() && writes==1); check_message(hello,sizeof(hello)-1);
    assert(d1_store_message(news,sizeof(news)-1));
    assert(reboot() && writes==2 && commits==2);
    check_message(news,sizeof(news)-1);
    uint8_t limit[D1_RENDER_MAX_TEXT];
    memset(limit,'Z',sizeof(limit));
    assert(d1_store_message(limit,sizeof(limit)));
    assert(!d1_store_same(limit,sizeof(limit)-1));
    assert(reboot() && durable[0].length==10+sizeof(limit));
    check_message(limit,sizeof(limit));
    assert(d1_store_message(limit,sizeof(limit)) && writes==3 && commits==3);
    assert(!d1_store_message(NULL,1) && !d1_store_message(limit,0));
    assert(!d1_store_message(limit,sizeof(limit)+1) && writes==3);
}
static void migration_case(void)
{
    // Reconstruct the old 156-byte disk ABI independently of the new struct,
    // including non-zero tail padding that V1 included in its checksum.
    static const uint8_t header[]={ 'D','I','N','1',144,0 };
    blob_t old={.length=156};
    memcpy(old.data+4,header,sizeof(header));
    for (size_t i=0;i<144;i+=3) memcpy(old.data+10+i,"欢",3);
    old.data[154]=0xa1;
    old.data[155]=0x1b;
    uint32_t hash=esp_crc32_le(0,old.data+4,152);
    memcpy(old.data,&hash,sizeof(hash));
    durable[0]=old;
    assert(reboot() && !strcmp(d1_store_status(),"restored"));
    check_message(old.data+10,144);
    assert(d1_store_message(old.data+10,144) && !writes && !commits);
    for (int i=0;i<5;i++) {
        durable[0]=old;
        if (i==0) durable[0].data[155]^=1;
        if (i==1) durable[0].length--;
        if (i==2) durable[0].data[8]=145;
        if (i==3) durable[0].data[7]='2';
        if (i==4) durable[0].length++;
        if (i) {
            hash=esp_crc32_le(0,durable[0].data+4,durable[0].length-4);
            memcpy(durable[0].data,&hash,sizeof(hash));
        }
        assert(reboot() && !strcmp(d1_store_status(),"invalid_message"));
        expect_fallback();
    }
    durable[0]=old;
    assert(reboot() && !writes && !commits);
    uint8_t long_text[1025];
    for (size_t i=0;i<1023;i+=3) memcpy(long_text+i,"迎",3);
    long_text[1023]='A'; long_text[1024]='B';
    assert(!d1_store_message(long_text,1025) && !writes);
    alloc_error=true;
    assert(!d1_store_message(long_text,1024) && !strcmp(d1_store_status(),"no_memory"));
    assert(d1_store_same(old.data+10,144) && !writes);
    alloc_error=false;
    commit_error=true;
    assert(!d1_store_message(long_text,1024) && !commits);
    commit_error=false;
    assert(reboot()); check_message(old.data+10,144);
    assert(d1_store_message(long_text,1024) && commits==1 && durable[0].length==1034);
    assert(reboot()); check_message(long_text,1024);
    assert(d1_store_message(long_text,1024) && writes==2 && commits==1);
    assert(d1_store_message(long_text,1023) && commits==2);
    assert(reboot()); check_message(long_text,1023);
    assert(d1_store_message(long_text+1023,1) && durable[0].length==11);
    assert(reboot()); check_message(long_text+1023,1);
    // A settings-only save migrates DIN1 directly and strips its padding.
    durable[0]=old;
    d1_play_t p={4,50,true,true};
    assert(reboot() && !d1_store_has_prefs() && d1_store_play(NULL,0,&p,true));
    assert(reboot() && durable[0].length==157 && !memcmp(durable[0].data+4,"DIN3",4));
    assert(d1_store_has_prefs() && d1_store_play_same(old.data+10,144,&p,false));
    check_message(old.data+10,144);
}
static void replacement_case(void)
{
    uint8_t mixed[D1_RENDER_MAX_TEXT]="欢\xf0\x9f\x90\x8d迎";
    static const uint8_t shown[]="欢?迎";
    unsigned replacements=0;
    size_t n=0;
    assert(reboot());
    assert(d1_render_normalize(mixed,&n,mixed,10,&replacements)==D1_RENDER_OK);
    assert(replacements==1 && n==sizeof(shown)-1 && !memcmp(mixed,shown,n));
    assert(d1_store_message(mixed,n) && durable[0].length==10+n);
    assert(reboot()); check_message(shown,n);
    assert(d1_store_message(shown,n) && writes==1 && commits==1);
}
static void writes_case(void)
{
    assert(reboot());
    const size_t n=sizeof(hello)-1,k=sizeof(news)-1;
    power.pwr_pg=0; assert(!d1_store_message(hello,n));
    power.pwr_pg=1; power.fault_latched=true; assert(!d1_store_message(hello,n));
    power.fault_latched=false; power.power_state="ready"; assert(!d1_store_message(hello,n));
    power.power_state="ramping"; assert(!d1_store_message(hello,n));
    power.power_state="off"; power.led_in_en=true; assert(!d1_store_message(hello,n));
    power.led_in_en=false; power.arm_fb=1; assert(!d1_store_message(hello,n));
    power.arm_fb=-1; assert(!d1_store_message(hello,n));
    power.arm_fb=0;
    assert(!writes && !commits && d1_store_message(hello,n));
    power.power_state="ready";
    assert(d1_store_message(hello,n) && writes==1 && commits==1); // no flash write
    power.power_state="off";
    write_error=true;
    assert(!d1_store_message(news,k) && !strcmp(d1_store_status(),"write_failed"));
    assert(d1_store_same(hello,n) && !d1_store_same(news,k));
    write_error=false;
    assert(reboot()); check_message(hello,n);
    commit_error=true;
    assert(!d1_store_message(news,k) && !strcmp(d1_store_status(),"write_failed"));
    assert(d1_store_same(hello,n) && commits==1);
    commit_error=false;
    assert(reboot()); check_message(hello,n);
    assert(d1_store_message(news,k) && commits==2);
    assert(reboot()); check_message(news,k);
}
static void invalid_case(void)
{
    assert(!d1_store_init(NULL));
    no_mutex=true; assert(!reboot()); no_mutex=false;
    open_error=true; assert(!reboot()); d1_store_changed();
    assert(!d1_store_message(hello,sizeof(hello)-1) && !writes);
    open_error=false; crypto_error=true; assert(!reboot()); crypto_error=false;
    assert(reboot() && d1_store_message(hello,sizeof(hello)-1));
    blob_t old=durable[0];
    for (int i=0;i<10;++i) {
        durable[0]=old;
        inbox_t r={0}; memcpy(&r,old.data,old.length);
        switch(i) {
        case 0: r.magic=0; break;
        case 1: r.size=D1_RENDER_MAX_TEXT+1; break;
        case 2: r.size=0; break;
        case 3: r.size=2; break; // truncated UTF-8
        case 4: r.size=2; memcpy(r.text," \t",2); break;
        case 5: r.size=4; memcpy(r.text,"\xf0\x9f\x90\x8d",4); break;
        case 6: r.size=1; r.text[0]=0; break;
        case 7: durable[0].length--; break;
        case 8: durable[0].length=sizeof(r)+1; break;
        case 9: r.size=3; memcpy(r.text,"　",3); break;
        }
        // Keep the length and CRC correct in content tests so a format
        // rejection cannot hide a regression in UTF-8 or glyph validation.
        if ((i>=3 && i<=6) || i==9) durable[0].length=10u+r.size;
        if (durable[0].length<=sizeof(r)) r.crc=crc(&r,durable[0].length);
        memcpy(durable[0].data,&r,sizeof(r));
        assert(reboot() && !strcmp(d1_store_status(),"invalid_message"));
        expect_fallback();
    }
    durable[0]=old; durable[0].data[offsetof(inbox_t,text)]^=1;
    assert(reboot() && !strcmp(d1_store_status(),"invalid_message"));
    expect_fallback();
    read_error=true; assert(reboot() && !d1_store_paired()); expect_fallback();
    assert(writes==1 && commits==1);
}

#define FIRST "AAAAAAAAAA1234567890"
#define NEXT "BBBBBBBBBB1234567890"
static char pair0[]=FIRST " " TOKEN0;
static char pair1[]=NEXT " " TOKEN1;
static void pair_case(void)
{
    assert(reboot() && !d1_store_paired() && !d1_store_bound());
    assert(!d1_store_pair(NULL) && d1_store_configure(NULL)==ESP_ERR_INVALID_ARG);
    assert(!d1_store_pair("short") && !d1_store_authorize(NULL));
    char bad[sizeof pair0];
    memcpy(bad,pair0,sizeof bad); bad[3]='!'; assert(!d1_store_pair(bad));
    memcpy(bad,pair0,sizeof bad); bad[24]='z'; assert(!d1_store_pair(bad));
    hash_error=true; assert(!d1_store_pair(pair0)); hash_error=false; assert(!writes);
    assert(d1_store_pair(pair0) && d1_store_paired() && !d1_store_bound());
    assert(d1_store_authorize(TOKEN0) && !d1_store_authorize(TOKEN2));
    assert(!d1_store_authorize("") && !d1_store_authorize(TOKEN1));
    assert(!memcmp(binding.verifier,sha0,32));
    for (size_t i=0;i+32<=durable[1].length;++i) assert(memcmp(durable[1].data+i,TOKEN0,32));
    hash_error=true; assert(!d1_store_authorize(TOKEN0)); hash_error=false;
    write_error=true; assert(!d1_store_pair(pair1)); write_error=false;
    assert(d1_store_authorize(TOKEN0) && !d1_store_authorize(TOKEN1));
    commit_error=true; assert(!d1_store_pair(pair1)); commit_error=false;
    assert(reboot() && d1_store_authorize(TOKEN0) && !strcmp(got.ap_password,FIRST));
    assert(d1_store_pair(pair1) && !d1_store_authorize(TOKEN0));
    assert(reboot() && d1_store_authorize(TOKEN1) && !strcmp(got.ap_password,NEXT));
    durable[1].data[8]^=1;
    assert(reboot() && !d1_store_paired() && !d1_store_authorize(TOKEN1));
    assert(!strcmp(d1_store_status(),"binding_invalid") && !got.ap_password[0]);
}
static void trial_case(void)
{
    d1_network_config_t cfg={.ssid="fixture1",.password="fixture-only",
        .ap_password="ignored",.topic="matrixAtext",.host="test.bemfa.com",
        .appid="fixture",.secret="fixture"};
    assert(reboot() && d1_store_configure(&cfg)==ESP_ERR_INVALID_STATE);
    assert(d1_store_pair(pair0));
    reject_trial=true; assert(d1_store_configure(&cfg)==ESP_FAIL && !trials);
    reject_trial=false;
    assert(d1_store_configure(&cfg)==ESP_OK && trials==1 && !strcmp(trial.ap_password,FIRST));
    // Only a successful trial sends the save callback.
    assert(!d1_store_bound() && commits==1);
    assert(d1_store_save_config(&trial)==ESP_OK && d1_store_bound());
    assert(d1_store_save_config(&trial)==ESP_ERR_INVALID_STATE); // one-shot callback
    assert(reboot() && !strcmp(got.ssid,"fixture1") && d1_store_authorize(TOKEN0));
    cfg.ssid[7]='2';
    assert(d1_store_configure(&cfg)==ESP_OK && !strcmp(trial.ssid,"fixture2"));
    assert(reboot() && !strcmp(got.ssid,"fixture1")); // trial failure, no callback
    assert(d1_store_configure(&cfg)==ESP_OK);
    write_error=true; assert(d1_store_save_config(&trial)!=ESP_OK); write_error=false;
    assert(d1_store_save_config(&trial)==ESP_ERR_INVALID_STATE);
    assert(reboot() && !strcmp(got.ssid,"fixture1"));
    assert(d1_store_configure(&cfg)==ESP_OK);
    assert(d1_store_pair(pair1));
    assert(d1_store_save_config(&trial)==ESP_ERR_INVALID_STATE); // stale callback
    assert(reboot() && !strcmp(got.ssid,"fixture1") && !strcmp(got.ap_password,NEXT));
    assert(d1_store_configure(&cfg)==ESP_OK && d1_store_save_config(&trial)==ESP_OK);
    assert(reboot() && !strcmp(got.ssid,"fixture2") && d1_store_authorize(TOKEN1));
}

static void usb_case(void)
{
    d1_network_config_t c={.ssid="fixture1",.password="fixture-only",.ap_password="ignored",
        .topic="LED001",.host="test.bemfa.com",.appid="fixture",.secret="fixture"},empty={0};
    assert(reboot() && !d1_store_paired() && !d1_store_bound());
    assert(d1_store_usb(NULL)==ESP_ERR_INVALID_ARG && d1_store_usb(&empty)==ESP_ERR_INVALID_ARG);
    reject_trial=true;
    assert(d1_store_usb(&c)==ESP_FAIL && !trials && !trial_queued);
    reject_trial=false;
    assert(d1_store_usb(&c)==ESP_OK && trials==1 && !trial.ap_password[0] && !writes);
    assert(!d1_store_bound() && !d1_store_paired() && !d1_store_authorize(TOKEN0));
    assert(d1_store_save_config(&trial)==ESP_OK && commits==1);
    assert(d1_store_save_config(&trial)==ESP_ERR_INVALID_STATE);
    assert(reboot() && d1_store_bound() && !d1_store_paired() && !got.ap_password[0]);
    assert(!strcmp(got.ssid,"fixture1") && !strcmp(got.topic,"LED001"));
    assert(!d1_store_authorize(TOKEN0) && d1_store_configure(&c)!=ESP_OK);
    strcpy(c.ssid,"fixture2");
    assert(d1_store_usb(&c)==ESP_OK && writes==1);
    assert(reboot() && !strcmp(got.ssid,"fixture1") && commits==1); // no success callback
    assert(d1_store_usb(&c)==ESP_OK);
    commit_error=true; assert(d1_store_save_config(&trial)!=ESP_OK); commit_error=false;
    assert(reboot() && !strcmp(got.ssid,"fixture1") && !d1_store_paired());
    assert(d1_store_usb(&c)==ESP_OK && d1_store_pair(pair0));
    assert(d1_store_save_config(&trial)==ESP_ERR_INVALID_STATE);
    assert(reboot() && d1_store_authorize(TOKEN0) && !strcmp(got.ssid,"fixture1"));
    assert(d1_store_usb(&c)==ESP_OK && !strcmp(trial.ap_password,FIRST));
    assert(d1_store_save_config(&trial)==ESP_OK);
    assert(reboot() && d1_store_paired() && d1_store_bound() && d1_store_authorize(TOKEN0));
    assert(!strcmp(got.ssid,"fixture2") && !strcmp(got.ap_password,FIRST));
}

// Use distinct synthetic profiles. Exercise the same two callbacks as the
// network task: router with OLD account first, then exact SUBACK candidate.
static const d1_network_config_t mobile={
    .ssid="router-one",.password="password-one",.host="bemfa.com",
    .topic="LED001",.uid="aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
};
static const d1_network_config_t previous={
    .ssid="router-zero",.password="password-zero",.host="old.bemfa.com",
    .topic="LED002",.appid="old-id",.secret="old-secret"
};
static d1_network_config_t wifi_commit(const d1_network_config_t *active)
{
    d1_network_config_t c=*active;
    memcpy(c.ssid,trial.ssid,sizeof(c.ssid));
    memcpy(c.password,trial.password,sizeof(c.password));
    return c;
}
static d1_network_config_t account_commit(const d1_network_config_t *active)
{
    d1_network_config_t c=trial;
    memcpy(c.ap_password,active->ap_password,sizeof(c.ap_password));
    return c;
}
static void expect_goal_clear(void)
{
    d1_network_config_t empty={0};
    assert(!trial_queued && !second_commit && !memcmp(&phone_goal,&empty,sizeof(empty)));
}
static void assert_saved_binding(const d1_network_config_t *expect)
{
    assert(!memcmp(&binding.cfg,expect,sizeof(*expect)));
    binding_t flash={0};
    assert(durable[1].length==sizeof(flash));
    memcpy(&flash,durable[1].data,sizeof(flash));
    assert(flash.magic==BIND_V1 && flash.crc==crc(&flash,sizeof(flash)));
    assert(!memcmp(&flash.cfg,expect,sizeof(*expect)));
}
static void phone_first_case(void)
{
    assert(reboot() && !d1_store_bound() && !d1_store_paired());
    d1_network_config_t c={0};
    assert(d1_store_phone(NULL)==ESP_ERR_INVALID_ARG && d1_store_phone(&c)==ESP_ERR_INVALID_ARG);
    c=mobile; strcpy(c.ap_password,FIRST);
    assert(d1_store_phone(&c)==ESP_ERR_INVALID_ARG);
    c=mobile; c.uid[31]='x';
    assert(d1_store_phone(&c)==ESP_ERR_INVALID_ARG);
    c=mobile; strcpy(c.host,"bemfa.com.example");
    assert(d1_store_phone(&c)==ESP_ERR_INVALID_ARG);
    reject_trial=true; assert(d1_store_phone(&mobile)==ESP_FAIL && !trials);
    reject_trial=false;
    expect_goal_clear();
    assert(d1_store_phone(&mobile)==ESP_OK && !writes && trials==1);
    assert(!memcmp(&trial,&mobile,sizeof(trial)));
    d1_network_config_t via_wifi=wifi_commit(&got);
    assert(d1_store_save_config(&mobile)==ESP_ERR_INVALID_STATE && !writes);
    assert(d1_store_save_config(&via_wifi)==ESP_OK && !d1_store_bound() && !d1_store_paired());
    assert_saved_binding(&via_wifi);
    assert(trial_queued && second_commit && commits==1);
    assert(reboot() && !memcmp(&got,&via_wifi,sizeof(got)) && !d1_store_bound());
    expect_goal_clear();
    assert(d1_store_save_config(&mobile)==ESP_ERR_INVALID_STATE);
    assert(d1_store_phone(&mobile)==ESP_OK && d1_store_save_config(&via_wifi)==ESP_OK);
    assert(d1_store_save_config(&mobile)==ESP_OK && commits==3);
    assert(d1_store_save_config(&mobile)==ESP_ERR_INVALID_STATE);
    expect_goal_clear();
    assert_saved_binding(&mobile);
    assert(reboot() && d1_store_bound() && !d1_store_paired() && !memcmp(&got,&mobile,sizeof(got)));
}
static void phone_replace_case(void)
{
    d1_network_config_t old=previous;
    assert(reboot() && d1_store_pair(pair0));
    assert(d1_store_usb(&old)==ESP_OK && d1_store_save_config(&trial)==ESP_OK);
    assert(reboot() && d1_store_authorize(TOKEN0) && d1_store_bound());
    assert(d1_store_message(news,sizeof(news)-1));
    assert(d1_store_phone(&mobile)==ESP_OK && !trial.ap_password[0]);
    d1_network_config_t first=wifi_commit(&got), second=account_commit(&got);
    unsigned before=writes;
    assert(!strcmp(first.ap_password,FIRST) && !strcmp(second.ap_password,FIRST));
    for (int phase=0;phase<2;phase++) {
        const d1_network_config_t *expected=phase ? &second : &first;
        for (int i=0;i<8;i++) {
            d1_network_config_t bad=*expected;
            switch(i) {
                case 0: bad.ssid[0]='b'; break;
                case 1: bad.password[0]='b'; break;
                case 2: strcpy(bad.ap_password,NEXT); break;
                case 3: strcpy(bad.host,"other.bemfa.com"); break;
                case 4: strcpy(bad.topic,"LED003"); break;
                case 5: if (phase) bad.uid[0]='b'; else bad.appid[0]='b'; break;
                case 6: if (phase) bad.uid[31]='b'; else bad.secret[0]='b'; break;
                default: bad=phase ? first : second; break;
            }
            assert(d1_network_config_valid(&bad));
            assert(d1_store_save_config(&bad)==ESP_ERR_INVALID_STATE && writes==before);
        }
        reject_trial=true;
        assert(d1_store_phone(&previous)==ESP_FAIL && writes==before);
        reject_trial=false;
        assert(d1_store_save_config(expected)==ESP_OK);
        ++before;
        assert_saved_binding(expected);
        assert(d1_store_authorize(TOKEN0) && !d1_store_authorize(TOKEN1));
        assert(writes==before && commits==before);
    }
    expect_goal_clear();
    assert(reboot() && d1_store_bound() && d1_store_authorize(TOKEN0));
    assert(!memcmp(&got,&second,sizeof(got)));
    check_message(news,sizeof(news)-1);
}
static void phone_wifi_case(void)
{
    d1_network_config_t c=mobile;
    assert(reboot() && d1_store_usb(&c)==ESP_OK && d1_store_save_config(&trial)==ESP_OK);
    assert(reboot() && d1_store_bound());
    d1_network_config_t wifi={.ssid="replacement",.password="replacement-pw"};
    assert(d1_store_phone(&wifi)==ESP_OK);
    d1_network_config_t keep=wifi_commit(&got);
    assert(d1_store_save_config(&wifi)==ESP_ERR_INVALID_STATE);
    assert(d1_store_save_config(&keep)==ESP_OK);
    expect_goal_clear();
    assert(d1_store_save_config(&keep)==ESP_ERR_INVALID_STATE && commits==2);
    assert(reboot() && d1_store_bound() && !memcmp(&got,&keep,sizeof(got)));
    assert(d1_store_phone(&keep)==ESP_OK && d1_store_save_config(&keep)==ESP_OK);
    expect_goal_clear();
    assert(commits==3 && d1_store_save_config(&keep)==ESP_ERR_INVALID_STATE);
}
static void phone_cancel_case(void)
{
    assert(reboot());
    d1_network_config_t first=mobile;
    memset(first.uid,0,sizeof(first.uid));
    memset(first.topic,0,sizeof(first.topic));
    memset(first.host,0,sizeof(first.host));
    // Cancellation before IP, between IP and SUBACK, and after failed cloud authorization.
    assert(d1_store_phone(&mobile)==ESP_OK);
    d1_store_cancel_phone();
    expect_goal_clear();
    assert(d1_store_save_config(&first)==ESP_ERR_INVALID_STATE && !writes);
    assert(d1_store_phone(&mobile)==ESP_OK && d1_store_save_config(&first)==ESP_OK);
    assert(second_commit && trial_queued);
    d1_store_cancel_phone(); d1_store_cancel_phone();
    expect_goal_clear();
    assert(d1_store_save_config(&mobile)==ESP_ERR_INVALID_STATE && commits==1);
    assert(reboot() && !d1_store_bound() && !memcmp(&got,&first,sizeof(first)));
    // A stale phone cancellation must not revoke a newer wired configuration.
    d1_network_config_t wired=previous;
    assert(d1_store_phone(&mobile)==ESP_OK && d1_store_save_config(&first)==ESP_OK);
    assert(d1_store_usb(&wired)==ESP_OK);
    d1_store_cancel_phone();
    assert(d1_store_save_config(&wired)==ESP_OK);
    assert(reboot() && d1_store_bound() && !memcmp(&got,&wired,sizeof(wired)));
}

static void phone_failure_case(void)
{
    d1_network_config_t old=previous;
    assert(reboot() && d1_store_usb(&old)==ESP_OK && d1_store_save_config(&trial)==ESP_OK);
    assert(reboot() && d1_store_bound());
    blob_t backup=durable[1];
    for (int stage=0;stage<2;stage++) for (int failure=0;failure<2;failure++) {
        durable[1]=backup;
        assert(reboot() && d1_store_phone(&mobile)==ESP_OK);
        d1_network_config_t first=wifi_commit(&got);
        if (stage) assert(d1_store_save_config(&first)==ESP_OK);
        const d1_network_config_t *last=stage ? &first : &old;
        unsigned before=commits;
        write_error=!failure; commit_error=!!failure;
        assert(d1_store_save_config(stage?&mobile:&first)!=ESP_OK);
        write_error=commit_error=false;
        expect_goal_clear();
        assert(commits==before);
        assert_saved_binding(last);
        assert(d1_store_save_config(&mobile)==ESP_ERR_INVALID_STATE);
        assert(reboot() && !memcmp(&got,last,sizeof(got)));
    }
    assert(d1_store_pair(pair0) && reboot());
    assert(d1_store_phone(&mobile)==ESP_OK);
    d1_network_config_t first=wifi_commit(&got), second=account_commit(&got);
    assert(d1_store_save_config(&first)==ESP_OK && second_commit);
    char rotated[]=FIRST " " TOKEN1;
    assert(d1_store_pair(rotated) && d1_store_authorize(TOKEN1));
    expect_goal_clear();
    assert(d1_store_save_config(&second)==ESP_ERR_INVALID_STATE);
    assert(reboot() && !memcmp(&first,&got,sizeof(first)) && d1_store_authorize(TOKEN1));
}

static void repair_case(void)
{
    assert(reboot() && d1_store_pair(pair0));
    assert(d1_store_message(hello,sizeof(hello)-1));
    durable[1].data[8]^=1;
    assert(reboot() && !d1_store_paired() && !strcmp(d1_store_status(),"binding_invalid"));
    check_message(hello,sizeof(hello)-1);
    assert(d1_store_message(news,sizeof(news)-1));
    assert(!strcmp(d1_store_status(),"binding_invalid"));
    assert(d1_store_pair(pair0) && !strcmp(d1_store_status(),"saved"));
    d1_network_config_t cfg={.ssid="future",.password="fixture-only"};
    assert(d1_store_configure(&cfg)==ESP_OK);
    char rotated[]=FIRST " " TOKEN1;
    assert(d1_store_pair(rotated) && d1_store_authorize(TOKEN1));
    assert(!d1_store_authorize(TOKEN0));
    assert(d1_store_save_config(&trial)==ESP_ERR_INVALID_STATE);
    assert(reboot() && !got.ssid[0] && d1_store_authorize(TOKEN1));
    assert(d1_store_configure(&cfg)==ESP_OK && d1_store_save_config(&trial)==ESP_OK);
    assert(reboot() && !strcmp(got.ssid,"future"));
}

static void expect_play(d1_play_t expected,bool phone)
{
    d1_play_t p=d1_store_prefs();
    assert(d1_store_has_prefs() && d1_store_phone_text()==phone);
    assert(p.bright==expected.bright && p.speed==expected.speed);
    assert(p.right==expected.right && p.force==expected.force);
    assert(d1_store_play_same(NULL,0,&expected,!phone));
}
static void play_blank_case(void)
{
    d1_play_t p=D1_PLAY_DEFAULT;
    assert(reboot() && !d1_store_has_prefs() && !d1_store_phone_text());
    assert(!d1_store_play_same(NULL,0,&p,true));
    assert(d1_store_play(NULL,0,&p,true) && durable[0].length==13);
    assert(reboot() && !strcmp(d1_store_status(),"default"));
    expect_fallback();
    expect_play(p,false);
    power.power_state="ready";
    assert(d1_store_play(NULL,0,&p,false) && writes==1 && commits==1);
    p=(d1_play_t){1,120,true,true};
    assert(!d1_store_play(NULL,0,&p,true) && writes==1);
    power.power_state="off";
    assert(d1_store_play(NULL,0,&p,true) && reboot());
    expect_fallback();
    expect_play(p,false);
    assert(d1_store_message(hello,sizeof(hello)-1) && reboot());
    check_message(hello,sizeof(hello)-1);
    expect_play(p,false);
    assert(writes==3 && commits==3);
}
static void seal_blob(blob_t *b)
{
    uint32_t sum=esp_crc32_le(0,b->data+4,b->length-4);
    memcpy(b->data,&sum,sizeof(sum));
}
static void play_migration_case(void)
{
    d1_network_config_t c=mobile;
    assert(reboot() && d1_store_usb(&c)==ESP_OK && d1_store_save_config(&trial)==ESP_OK);
    blob_t saved=durable[1];
    static const uint8_t header[]={'D','I','N','2',0,4};
    blob_t old={.length=1034};
    memcpy(old.data+4,header,sizeof(header));
    uint8_t *msg=old.data+10;
    memset(msg,'A',1024);
    seal_blob(&old);
    durable[0]=old;
    unsigned before=writes;
    assert(reboot() && !d1_store_has_prefs() && !d1_store_phone_text());
    check_message(msg,1024);
    assert(d1_store_message(msg,1024) && writes==before);
    d1_play_t p={1,120,true,false};
    assert(d1_store_play(NULL,0,&p,true) && reboot());
    assert(durable[0].length==1037 && !memcmp(durable[0].data+4,"DIN3",4));
    assert(!memcmp(durable[0].data+1034,(uint8_t[]){1,120,1},3));
    check_message(msg,1024);
    expect_play(p,false);
    assert(!d1_store_play_same(msg,1024,&p,true));
    assert(d1_store_play(msg,1024,&p,true) && reboot());
    expect_play(p,true);
    assert(d1_store_play_same(msg,1024,&p,true) && !d1_store_play_same(msg,1024,&p,false));
    assert(d1_store_play(msg,1024,&p,true) && writes==before+2);
    p.force=true;
    assert(d1_store_play(NULL,0,&p,false) && reboot());
    check_message(msg,1024);
    expect_play(p,true);
    assert(durable[0].data[1036]==7);
    assert(d1_store_message(msg,1024) && reboot());
    expect_play(p,false);
    assert(d1_store_message(msg,1024) && commits==before+4);
    assert(d1_store_message(news,sizeof(news)-1) && reboot());
    check_message(news,sizeof(news)-1);
    expect_play(p,false);
    assert(writes==before+5 && commits==writes);
    assert(!memcmp(&saved,&durable[1],sizeof(saved)) && !memcmp(&got,&mobile,sizeof(got)));
}
static void play_failure_case(void)
{
    const size_t n=sizeof(hello)-1,k=sizeof(news)-1;
    d1_play_t p={3,60,true,false},q={5,90,false,true};
    assert(reboot() && d1_store_play(hello,n,&p,true));
    blob_t old=durable[0];
    power.led_pwr_en=1;
    assert(!d1_store_play(news,k,&q,false));
    power.led_pwr_en=0; power.display_arm=1;
    assert(!d1_store_play(NULL,0,&q,false) && writes==1);
    power.display_arm=0;
    for (int i=0;i<3;i++) {
        alloc_error=i==0; write_error=i==1; commit_error=i==2;
        assert(!d1_store_play(news,k,&q,false));
        assert(d1_store_same(hello,n) && !d1_store_same(news,k));
        expect_play(p,true);
        alloc_error=write_error=commit_error=false;
        assert(commits==1 && !memcmp(&durable[0],&old,sizeof(old)));
        assert(reboot());
        check_message(hello,n);
        expect_play(p,true);
    }
    // Cut power at the fake NVS staging boundary. No mixed scene may survive.
    blob_t pending=staged;
    xSemaphoreTake(storage,portMAX_DELAY);
    assert(nvs_set_blob(db,"cloud_txt",pending.data,pending.length)==ESP_OK);
    xSemaphoreGive(storage);
    assert(target==0 && reboot());
    check_message(hello,n);
    expect_play(p,true);
    assert(d1_store_play(news,k,&q,false) && commits==2 && reboot());
    check_message(news,k);
    expect_play(q,false);
}
static void play_invalid_case(void)
{
    d1_play_t p={3,90,false,true};
    assert(reboot() && d1_store_play(hello,sizeof(hello)-1,&p,true));
    blob_t good=durable[0];
    for (int i=0;i<11;i++) {
        blob_t b=good;
        uint8_t *play=b.data+b.length-3;
        switch(i) {
            case 0: play[0]=0; break;
            case 1: play[0]=9; break;
            case 2: play[1]=29; break;
            case 3: play[1]=121; break;
            case 4: play[2]|=8; break;
            case 5: b.data[8]=0; b.length=13; memcpy(b.data+10,play,3); break;
            case 6: b.length--; break;
            case 7: b.length++; break;
            case 8: b.data[10]=0xff; break;
            case 9: b.data[9]=0xff; break;
            default: play[0]^=1; break;
        }
        if (i!=10) seal_blob(&b);
        durable[0]=b;
        assert(reboot() && !strcmp(d1_store_status(),"invalid_message"));
        expect_fallback();
        assert(!d1_store_has_prefs() && !d1_store_phone_text() && writes==1);
    }
}
static void play_guard_case(void)
{
    const size_t n=sizeof(hello)-1;
    d1_play_t p={6,35,false,false};
    assert(reboot() && d1_store_message(hello,n));
    assert(!d1_store_play(hello,n,NULL,true) && !d1_store_play(NULL,n,&p,true));
    assert(!d1_store_play(hello,0,&p,true) && !d1_store_play(hello,1025,&p,true));
    assert(!d1_store_play(NULL,0,&(d1_play_t){0,30,false,false},true));
    assert(!d1_store_play(hello,n,&(d1_play_t){1,121,false,false},true));
    assert(!d1_store_play((const uint8_t *)" ",1,&p,true));
    assert(!d1_store_play(hello,n-1,&p,true));
    uint8_t mixed[D1_RENDER_MAX_TEXT]="A\xf0\x9f\x90\x8d";
    assert(!d1_store_play(mixed+1,4,&p,true));
    assert(!d1_store_play(mixed,5,&p,true));
    assert(writes==1 && !d1_store_has_prefs() && d1_store_same(hello,n));
    unsigned replaced=0;
    size_t len=0;
    assert(d1_render_normalize(mixed,&len,mixed,5,&replaced)==D1_RENDER_OK && replaced==1);
    assert(d1_store_play(mixed,len,&p,true) && reboot());
    check_message((const uint8_t *)"A?",2);
    expect_play(p,true);
    assert(d1_store_play(mixed,len,&p,true) && writes==2 && commits==2);
}

static void score_case(void)
{
    assert(reboot() && !d1_store_best());
    assert(d1_store_message(hello,sizeof(hello)-1));
    assert(!d1_store_save_best(24));
    power.ina219=true;
    assert(!d1_store_save_best(2) && !d1_store_save_best(129));
    power.display_arm=true; assert(!d1_store_save_best(24));
    power.display_arm=false; power.usb_paused=true; assert(!d1_store_save_best(24));
    power.usb_paused=false;
    assert(d1_store_save_best(24) && commits==2 && writes==2);
    assert(reboot() && d1_store_best()==24);
    power.ina219=true;
    assert(d1_store_save_best(24) && d1_store_save_best(3) && writes==2);
    write_error=true; assert(!d1_store_save_best(25)); write_error=false;
    commit_error=true; assert(!d1_store_save_best(25)); commit_error=false;
    assert(reboot() && d1_store_best()==24);
    power.ina219=true;
    assert(d1_store_save_best(128) && reboot() && d1_store_best()==128);
    durable[2].data[2]^=1;
    assert(reboot() && !d1_store_best());
    check_message(hello,sizeof(hello)-1);
}
static void assert_blob_eq(const blob_t *a,const blob_t *b)
{
    // The mock reuses staging space beyond the bytes written to NVS.
    assert(a->length==b->length && !memcmp(a->data,b->data,b->length));
}
static void arcade_case(void)
{
    // Independent little-endian snake_v1 fixture from the legacy record layout.
    blob_t legacy={.length=8,.data={0,0,0,0,24,'K','N','S'}};
    seal_blob(&legacy);
    durable[2]=legacy;
    assert(reboot() && d1_store_best()==24 && d1_store_game_best(0)==24);
    d1_network_config_t c=mobile;
    assert(d1_store_usb(&c)==ESP_OK && d1_store_save_config(&trial)==ESP_OK);
    assert(d1_store_message(hello,sizeof(hello)-1));
    blob_t msg=durable[0], account=durable[1];
    power.ina219=true;
    const uint16_t limit[]={128,5,60,1000};
    assert(!d1_store_save_game_best(4,1) && !d1_store_game_best(4));
    assert(!d1_store_save_game_best(0,300)); // No wraparound through the uint8_t API.
    for (unsigned id=1;id<=3;id++) {
        assert(!d1_store_game_best(id) && !d1_store_save_game_best(id,0));
        assert(!d1_store_save_game_best(id,(uint16_t)(limit[id]+1)));
        assert(d1_store_save_game_best(id,limit[id]));
        assert(d1_store_save_game_best(id,limit[id]) && d1_store_save_game_best(id,1));
        assert(d1_store_game_best(id)==limit[id]);
    }
    assert(commits==5 && writes==5 && reboot());
    assert_blob_eq(&durable[2],&legacy);
    power.ina219=true;
    assert(d1_store_save_game_best(0,128) && d1_store_best()==128 && reboot());
    legacy.data[4]=128;
    seal_blob(&legacy);
    assert_blob_eq(&durable[2],&legacy);
    for (unsigned id=0;id<=3;id++) assert(d1_store_game_best(id)==limit[id]);
    assert_blob_eq(&durable[0],&msg);
    assert_blob_eq(&durable[1],&account);
    assert_saved_binding(&mobile);
    check_message(hello,sizeof(hello)-1);
}
static void arcade_invalid_case(void)
{
    assert(reboot());
    power.ina219=true;
    for (unsigned id=1;id<=3;id++) assert(d1_store_save_game_best(id,5));
    blob_t good=durable[4];
    for (unsigned i=0;i<6;i++) {
        blob_t b=good;
        switch (i) {
            case 0: b.data[0]^=1; break;
            case 1: b.length--; seal_blob(&b); break;
            case 2: b.length++; seal_blob(&b); break;
            case 3: b.data[4]=0; seal_blob(&b); break;
            case 4: b.data[4]=61; seal_blob(&b); break;
            default: b=durable[3]; break; // valid CRC and range but wrong game
        }
        durable[4]=b;
        assert(reboot() && !d1_store_game_best(2));
        assert(d1_store_game_best(1)==5 && d1_store_game_best(3)==5);
    }
    assert(writes==3 && commits==3);
}
static void arcade_guard_case(void)
{
    assert(reboot());
    power.ina219=true;
    assert(d1_store_save_game_best(3,260));
    d1_power_status_t ok=power;
    for (unsigned i=0;i<10;i++) {
        power=ok;
        switch (i) {
            case 0: power.fault_latched=true; break;
            case 1: power.fault_count=1; break;
            case 2: power.usb_paused=true; break;
            case 3: power.pwr_pg=0; break;
            case 4: power.led_in_en=true; break;
            case 5: power.led_pwr_en=true; break;
            case 6: power.display_arm=true; break;
            case 7: power.arm_fb=1; break;
            case 8: power.ina219=false; break;
            default: power.power_state="ready"; break;
        }
        assert(!d1_store_save_game_best(3,261) && d1_store_game_best(3)==260);
    }
    assert(writes==1 && commits==1);
    power=ok;
    write_error=true;
    assert(!d1_store_save_game_best(3,261) && d1_store_game_best(3)==260);
    write_error=false; commit_error=true;
    assert(!d1_store_save_game_best(3,261) && d1_store_game_best(3)==260);
    commit_error=false;
    assert(reboot() && commits==1 && d1_store_game_best(3)==260);
    power=ok;
    assert(d1_store_save_game_best(3,261) && reboot() && d1_store_game_best(3)==261);
}
int main(int argc,char **argv)
{
    assert(argc==2);
    FILE *file=fopen("font.bin","rb"); assert(file);
    uint8_t *font=malloc(FONT_BYTES); assert(font);
    assert(fread(font,1,FONT_BYTES,file)==FONT_BYTES);
    fclose(file);
    d1_test_matrix16=font; d1_test_matrix16_bytes=FONT_BYTES;
    if (!strcmp(argv[1],"invalid")) invalid_case();
    else if (!strcmp(argv[1],"inbox")) inbox_case();
    else if (!strcmp(argv[1],"migration")) migration_case();
    else if (!strcmp(argv[1],"replacement")) replacement_case();
    else if (!strcmp(argv[1],"writes")) writes_case();
    else if (!strcmp(argv[1],"pair")) pair_case();
    else if (!strcmp(argv[1],"trial")) trial_case();
    else if (!strcmp(argv[1],"usb")) usb_case();
    else if (!strcmp(argv[1],"repair")) repair_case();
    else if (!strcmp(argv[1],"phone_first")) phone_first_case();
    else if (!strcmp(argv[1],"phone_replace")) phone_replace_case();
    else if (!strcmp(argv[1],"phone_wifi")) phone_wifi_case();
    else if (!strcmp(argv[1],"phone_failure")) phone_failure_case();
    else if (!strcmp(argv[1],"phone_cancel")) phone_cancel_case();
    else if (!strcmp(argv[1],"play_blank")) play_blank_case();
    else if (!strcmp(argv[1],"play_migration")) play_migration_case();
    else if (!strcmp(argv[1],"play_failure")) play_failure_case();
    else if (!strcmp(argv[1],"play_invalid")) play_invalid_case();
    else if (!strcmp(argv[1],"snake")) score_case();
    else if (!strcmp(argv[1],"arcade")) arcade_case();
    else if (!strcmp(argv[1],"arcade_invalid")) arcade_invalid_case();
    else if (!strcmp(argv[1],"arcade_guard")) arcade_guard_case();
    else if (!strcmp(argv[1],"play_guard")) play_guard_case();
    else abort();
    assert(!locked);
    free(font);
    return 0;
}
