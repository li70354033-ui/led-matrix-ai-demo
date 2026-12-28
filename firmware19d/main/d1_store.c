// Device-local configuration. No erase fallback, passwords in logs or writes
// from ISR context. NVS integrity checks are not physical flash encryption.
#include "d1_store.h"
#include "d1_display.h"
#include "d1_policy.h"
#include "d1_scan.h"
#include "d1_power.h"
#include "esp_timer.h"
#include "esp_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "psa/crypto.h"
#include <string.h>
#include <stddef.h>
#include <stdlib.h>

typedef struct {
    uint32_t crc;
    uint32_t magic;
    d1_network_config_t cfg;
    uint8_t verifier[32];
} binding_t;
enum { PLAY_BYTES=3, PLAY_RIGHT=1, PLAY_FORCE=2, PLAY_PHONE=4 };
typedef struct {
    uint32_t crc, magic;
    uint16_t size;
    uint8_t text[D1_RENDER_MAX_TEXT];
    uint8_t extra[PLAY_BYTES];
} inbox_t;
// V1 covered all 144 text bytes and the two tail padding bytes with the CRC.
// V2 stores only the common header and the exact number of UTF-8 bytes.
// DIN3 appends brightness, speed and flags immediately after the used bytes.
// The CRC covers magic, byte count, text and settings as one NVS transaction.
enum { BIND_V1=0x31424444, INBOX_V1=0x314e4944, INBOX_V2=0x324e4944,
       INBOX_V3=0x334e4944,
       INBOX_V1_MAX=144, INBOX_V1_BYTES=156, INBOX_HEADER=offsetof(inbox_t,text) };
_Static_assert(INBOX_HEADER==10 && sizeof(inbox_t)>=INBOX_V1_BYTES &&
               sizeof(inbox_t)>=INBOX_HEADER+D1_RENDER_MAX_TEXT+PLAY_BYTES &&
               D1_RENDER_MAX_TEXT<=UINT16_MAX,"Unexpected cloud_txt layout");
static binding_t binding;
static inbox_t inbox;
static SemaphoreHandle_t storage;
static nvs_handle_t db;
static bool available;
enum { SNAKE_V1=0x534E4B00u }; // low byte is 3..128
typedef struct {uint32_t crc, value;} score_t;
// Keep snake_v1 byte-for-byte compatible. The other records use the low
// 16 bits for the score and a distinct high word so mixed keys fail closed.
static const struct {
    const char *key;
    uint32_t tag;
    uint16_t min, max;
} score_slots[]={
    {"snake_v1", SNAKE_V1,   3, 128},
    {"pong_v1",  0x504F0000u,1, 5},
    {"brick_v1", 0x42520000u,1, 60},
    {"race_v1",  0x52430000u,1, 1000}
};
enum { SCORE_COUNT=sizeof(score_slots)/sizeof(score_slots[0]) };
static uint16_t scores[SCORE_COUNT];
static bool valid_score(unsigned id,uint16_t value)
{
    return id<SCORE_COUNT && value>=score_slots[id].min && value<=score_slots[id].max;
}
static bool binding_invalid;
// The network task permits a single trial. A successful pairing invalidates
// its callback even if the AP password itself was retained across re-pairing.
static bool trial_queued;
static d1_network_config_t phone_goal;
static bool second_commit;
static void reset_goal(void)
{
    second_commit=false;
    d1_wipe(&phone_goal,sizeof(phone_goal));
}
static bool same_cloud(const d1_network_config_t *a,const d1_network_config_t *b)
{
    return !strcmp(a->uid,b->uid) && !strcmp(a->topic,b->topic) &&
        !strcmp(a->host,b->host) && !strcmp(a->appid,b->appid) && !strcmp(a->secret,b->secret);
}
static const char *state="disabled";


static uint32_t crc(const void *p,size_t n) { return esp_crc32_le(0,(const uint8_t *)p+4,n-4); }
static const uint8_t *stored_play(void)
{
    return (const uint8_t *)&inbox+INBOX_HEADER+inbox.size;
}
bool d1_store_has_prefs(void){return inbox.magic==INBOX_V3;}
bool d1_store_phone_text(void)
{
    return d1_store_has_prefs() && inbox.size && (stored_play()[2]&PLAY_PHONE);
}
d1_play_t d1_store_prefs(void)
{
    if (!d1_store_has_prefs()) return D1_PLAY_DEFAULT;
    const uint8_t *p=stored_play();
    return (d1_play_t){.bright=p[0],.speed=p[1],.right=!!(p[2]&PLAY_RIGHT),.force=!!(p[2]&PLAY_FORCE)};
}
static bool same_play(d1_play_t a,d1_play_t b)
{
    return a.bright==b.bright && a.speed==b.speed && a.right==b.right && a.force==b.force;
}
static bool valid_record(size_t n)
{
    if (n<=INBOX_HEADER || n>sizeof(inbox) || inbox.size>sizeof(inbox.text) ||
        inbox.crc!=crc(&inbox,n)) return false;
    if (inbox.magic==INBOX_V1)
        return n==INBOX_V1_BYTES && inbox.size && inbox.size<=INBOX_V1_MAX;
    size_t end=(size_t)INBOX_HEADER+inbox.size;
    if (inbox.magic==INBOX_V2) return inbox.size && n==end;
    if (inbox.magic!=INBOX_V3 || n!=end+PLAY_BYTES) return false;
    unsigned flags=stored_play()[2];
    d1_play_t prefs=d1_store_prefs();
    return !(flags&~(PLAY_RIGHT|PLAY_FORCE|PLAY_PHONE)) && (inbox.size || !(flags&PLAY_PHONE)) &&
           d1_play_valid(&prefs);
}
static bool digest(const char *s,uint8_t out[32])
{
    size_t bytes=0;
    return psa_hash_compute(PSA_ALG_SHA_256,(const uint8_t *)s,32,out,32,&bytes)==PSA_SUCCESS && bytes==32;
}
static esp_err_t save_binding(binding_t *b)
{
    b->magic=BIND_V1;
    b->crc=crc(b,sizeof(*b));
    esp_err_t err=nvs_set_blob(db,"binding",b,sizeof(*b));
    if (err==ESP_OK) err=nvs_commit(db);
    if (err==ESP_OK) binding=*b;
    return err;
}
bool d1_store_init(d1_network_config_t *initial)
{
    if (!initial) return false;
    memset(initial,0,sizeof(*initial));
    memset(scores,0,sizeof(scores));
    available=binding_invalid=trial_queued=false;
    reset_goal();
    d1_wipe(&inbox,sizeof(inbox));
    state="disabled";
    storage=xSemaphoreCreateMutex();
    if (!storage || psa_crypto_init()!=PSA_SUCCESS || nvs_open("matrix_d1",NVS_READWRITE,&db)!=ESP_OK) return false;
    size_t n=sizeof(binding);
    esp_err_t err=nvs_get_blob(db,"binding",&binding,&n);
    if (err==ESP_OK && n==sizeof(binding) && binding.magic==BIND_V1 && binding.crc==crc(&binding,n)
        && memchr(binding.cfg.ap_password,0,sizeof(binding.cfg.ap_password))
        && (*binding.cfg.ap_password || *binding.cfg.ssid) && d1_network_config_valid(&binding.cfg)) {
        *initial=binding.cfg;
    } else {
        d1_wipe(&binding,sizeof(binding));
        binding_invalid=err!=ESP_ERR_NVS_NOT_FOUND;
    }
    // A legacy diagnostic bitmap, test pattern or duty level is never a cloud message.
    n=sizeof(inbox);
    err=nvs_get_blob(db,"cloud_txt",&inbox,&n);
    if (err==ESP_OK && valid_record(n) &&
        (!inbox.size || !d1_display_cloud_text(inbox.text,inbox.size))) state=inbox.size?"restored":"default";
    else {
        d1_wipe(&inbox,sizeof(inbox));
        state=err==ESP_ERR_NVS_NOT_FOUND?"default":"invalid_message";
    }
    for (unsigned id=0;id<SCORE_COUNT;id++) {
        score_t score={0};
        n=sizeof(score);
        if (nvs_get_blob(db,score_slots[id].key,&score,&n)!=ESP_OK || n!=sizeof(score) ||
            score.crc!=crc(&score,n)) continue;
        uint16_t value=id==0?(uint8_t)score.value:(uint16_t)score.value;
        if (valid_score(id,value) && score.value==(score_slots[id].tag|value)) scores[id]=value;
    }
    available=true;
    return true;
}
bool d1_store_pair(char *params)
{
    if (!available || !params || strlen(params)!=53 || params[20]!=' ') return false;
    for (unsigned i=0;i<20;i++) {
        char c=params[i];
        if (!((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9'))) return false;
    }
    uint8_t token[16];
    bool valid=d1_hex(params+21,token,sizeof(token));
    d1_wipe(token,sizeof(token));
    if (!valid) return false;
    xSemaphoreTake(storage,portMAX_DELAY);
    binding_t b=binding;
    memset(b.cfg.ap_password,0,sizeof(b.cfg.ap_password));
    memcpy(b.cfg.ap_password,params,20);
    bool ok=digest(params+21,b.verifier) && d1_network_config_valid(&b.cfg) && save_binding(&b)==ESP_OK;
    if (ok) {
        binding_invalid=false;
        trial_queued=false;
        reset_goal();
    }
    d1_wipe(&b,sizeof(b));
    xSemaphoreGive(storage);
    return ok;
}
bool d1_store_authorize(const char *token)
{
    if (!available || !token || strlen(token)!=32) return false;
    uint8_t h[32];
    if (!digest(token,h)) { d1_wipe(h,sizeof(h)); return false; }
    xSemaphoreTake(storage,portMAX_DELAY);
    bool ok=binding.magic==BIND_V1 && *binding.cfg.ap_password && d1_safe_equal(h,binding.verifier,32);
    xSemaphoreGive(storage);
    d1_wipe(h,sizeof(h));
    return ok;
}
static bool provisioned(bool cloud)
{
    if (!available) return false;
    xSemaphoreTake(storage,portMAX_DELAY);
    bool ok=binding.magic==BIND_V1 && (cloud ? binding.cfg.topic[0] : binding.cfg.ap_password[0]);
    xSemaphoreGive(storage);
    return ok;
}
bool d1_store_paired(void){return provisioned(false);}
bool d1_store_bound(void){return provisioned(true);}

esp_err_t d1_store_save_config(const d1_network_config_t *cfg)
{
    if (!available || !cfg || !d1_network_config_valid(cfg)) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(storage,portMAX_DELAY);
    esp_err_t err=ESP_ERR_INVALID_STATE;
    // Do not let a late trial replace a newer wired pairing.
    bool match=!*phone_goal.ssid ||
        (!strcmp(phone_goal.ssid,cfg->ssid) && !strcmp(phone_goal.password,cfg->password) &&
         same_cloud(cfg,second_commit?&phone_goal:&binding.cfg));
    if (trial_queued && match && !strcmp(binding.cfg.ap_password,cfg->ap_password)) {
        trial_queued=false;
        binding_t b=binding;
        b.cfg=*cfg;
        err=save_binding(&b);
        if (err==ESP_OK) binding_invalid=false;
        if (err==ESP_OK && !second_commit && *phone_goal.topic && !same_cloud(cfg,&phone_goal)) {
            // A further commit is valid only for this exact network and candidate after SUBACK.
            second_commit=trial_queued=true;
        } else reset_goal();
        d1_wipe(&b,sizeof(b));
    }
    xSemaphoreGive(storage);
    return err;
}
esp_err_t d1_store_configure(d1_network_config_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;
    if (!available) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(storage,portMAX_DELAY);
    esp_err_t err=ESP_ERR_INVALID_STATE;
    if (binding.magic==BIND_V1) {
        memcpy(cfg->ap_password,binding.cfg.ap_password,sizeof(cfg->ap_password));
        // configure() only queues a copy. Pairing must not slip between the
        // copy and registration of its one-shot asynchronous save callback.
        err=d1_network_config_valid(cfg)?d1_network_configure(cfg):ESP_ERR_INVALID_ARG;
        if (err==ESP_OK) {reset_goal();trial_queued=true;}
    }
    xSemaphoreGive(storage);
    return err;
}

// USB can provision STA even without an AP login. Such a profile never
// opens an AP. An existing AP password and verifier are kept on reconfiguration.
esp_err_t d1_store_usb(d1_network_config_t *cfg)
{
    if (!available || !cfg || !*cfg->ssid) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(storage,portMAX_DELAY);
    memcpy(cfg->ap_password,binding.cfg.ap_password,sizeof(cfg->ap_password));
    esp_err_t rc=d1_network_configure_usb(cfg);
    if (rc==ESP_OK) {reset_goal();trial_queued=true;}
    xSemaphoreGive(storage);
    return rc;
}
void d1_store_changed(void) {}  // Local commands do not write the inbox.
const char *d1_store_status(void){return binding_invalid?"binding_invalid":state;}
bool d1_store_restored(void){return inbox.size!=0;}
bool d1_store_same(const uint8_t *text,size_t size)
{
    return text && size && size<=sizeof(inbox.text) && size==inbox.size && !memcmp(inbox.text,text,size);
}
bool d1_store_play_same(const uint8_t *text,size_t size,const d1_play_t *p,bool phone)
{
    if (!available || !d1_play_valid(p) || !same_play(*p,d1_store_prefs())) return false;
    if (!text) return !size && (d1_store_has_prefs() || d1_store_restored());
    return phone==d1_store_phone_text() && d1_store_same(text,size);
}
bool d1_store_message(const uint8_t *text,size_t size)
{
    d1_play_t p=d1_store_prefs();
    return text && size && d1_store_play(text,size,&p,false);
}
// Caller owns the console mutex and has quiesced the scanner and rails.
bool d1_store_play(const uint8_t *text,size_t size,const d1_play_t *p,bool phone)
{
    if (!available || !d1_play_valid(p) || size>sizeof(inbox.text) ||
        (!text && size) || (text && !size)) return false;
    if (d1_store_play_same(text,size,p,phone)) {state="saved";return true;}
    d1_power_status_t power;
    d1_power_get_status(&power);
    if (power.fault_latched || power.pwr_pg!=1 || power.led_in_en || power.led_pwr_en ||
        power.display_arm || power.arm_fb || strcmp(power.power_state,"off")) return false;
    // Preserve V2 for cloud-only devices until a local message or settings
    // change. A settings-only record need not invent any boot text.
    bool with_play=d1_store_has_prefs() || phone || !text || !same_play(*p,D1_PLAY_DEFAULT);
    if (!text) {
        text=inbox.text;
        size=inbox.size;
        phone=d1_store_phone_text();
    }
    inbox_t *next=malloc(sizeof(*next));
    if (!next) {state="no_memory";return false;}
    next->magic=with_play?INBOX_V3:INBOX_V2;
    next->size=(uint16_t)size;
    size_t n=INBOX_HEADER+size;
    if (size) {
        // Reject malformed or unnormalized data before staging. The stored
        // bytes must match exactly what the controller already rendered.
        size_t count=0;
        unsigned replacements=0;
        if (d1_render_normalize(next->text,&count,text,size,&replacements)!=D1_RENDER_OK ||
            replacements || count!=size) {
            d1_wipe(next,sizeof(*next));
            free(next);
            return false;
        }
    }
    if (with_play) {
        uint8_t *tail=(uint8_t *)next+n;
        tail[0]=(uint8_t)p->bright;
        tail[1]=(uint8_t)p->speed;
        tail[2]=(p->right?PLAY_RIGHT:0)|(p->force?PLAY_FORCE:0)|(phone?PLAY_PHONE:0);
        n+=PLAY_BYTES;
    }
    next->crc=crc(next,n);
    xSemaphoreTake(storage,portMAX_DELAY);
    bool ok=nvs_set_blob(db,"cloud_txt",next,n)==ESP_OK && nvs_commit(db)==ESP_OK;
    if (ok) {
        d1_wipe(&inbox,sizeof(inbox));
        memcpy(&inbox,next,n);
    }
    xSemaphoreGive(storage);
    d1_wipe(next,sizeof(*next));
    free(next);
    state=ok?"saved":"write_failed";
    return ok;
}

esp_err_t d1_store_phone(const d1_network_config_t *cfg)
{
    if (!available || !d1_network_config_valid(cfg) || !*cfg->ssid || *cfg->ap_password)
        return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(storage,portMAX_DELAY);
    esp_err_t rc=d1_network_configure_phone(cfg);
    if (rc==ESP_OK) {
        reset_goal();
        phone_goal=*cfg;
        trial_queued=true;
    }
    xSemaphoreGive(storage);
    return rc;
}

void d1_store_cancel_phone(void)
{
    if (!available) return;
    xSemaphoreTake(storage,portMAX_DELAY);
    if (*phone_goal.ssid) {trial_queued=false;reset_goal();}
    xSemaphoreGive(storage);
}

uint8_t d1_store_best(void) {return (uint8_t)scores[0];}

static bool save_score(unsigned id,uint16_t value)
{
    if (!available || !valid_score(id,value)) return false;
    if (value<=scores[id]) return true;
    score_t score={.value=score_slots[id].tag|value};
    score.crc=crc(&score,sizeof(score));
    xSemaphoreTake(storage,portMAX_DELAY);
    d1_power_status_t power;
    d1_power_get_status(&power);
    bool ok=!power.fault_latched && !power.fault_count && !power.usb_paused &&
        power.pwr_pg==1 && !power.led_in_en && !power.led_pwr_en && !power.display_arm &&
        !power.arm_fb && power.ina219 && !strcmp(power.power_state,"off") &&
        nvs_set_blob(db,score_slots[id].key,&score,sizeof(score))==ESP_OK && nvs_commit(db)==ESP_OK;
    if (ok) scores[id]=value;
    xSemaphoreGive(storage);
    return ok;
}

bool d1_store_save_best(uint8_t value) {return save_score(0,value);}

uint16_t d1_store_game_best(unsigned id)
{
    if (id==0) return d1_store_best();
    return id<SCORE_COUNT?scores[id]:0;
}

bool d1_store_save_game_best(unsigned id,uint16_t value)
{
    if (id==0) return value<=UINT8_MAX && d1_store_save_best((uint8_t)value);
    return save_score(id,value);
}
