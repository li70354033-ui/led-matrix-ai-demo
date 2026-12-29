// A physical gesture is the sole source of a join request. The network task may
// update this temporary overlay but must never send the code to scene storage.
#include "d1_mailbox.h"
#include "d1_mailbox_http.h"
#include "d1_control.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include <stdio.h>
#include <string.h>

enum { RETRY_MS=5000, IDLE_SYNC_MS=D1_MAILBOX_IDLE_MINUTES * 60 * 1000, ACTIVE_MS=90000 };
static portMUX_TYPE guard=portMUX_INITIALIZER_UNLOCKED;
static struct {
    bool enabled, legacy_text, requested, cancel, wake;
    uint32_t generation;
    int64_t until;
    char overlay[7];
} box;
static d1_mailbox_config_t cfg;
static TaskHandle_t task;
static int64_t ms(void) { return esp_timer_get_time()/1000; }

// Network callbacks can run before NVS inspection or after a failed boot.
// A stopped worker is not proof that this is an unenrolled legacy board.
static void allow_legacy_text(bool allow)
{
    portENTER_CRITICAL(&guard);
    box.legacy_text=allow;
    portEXIT_CRITICAL(&guard);
}

static bool valid(const d1_mailbox_config_t *c)
{
    static const char suffix[]=".dev-hz.cloudbasefunction.cn";
    if (!memchr(c->host,0,sizeof(c->host)) || c->token[64] ||
        strspn(c->token,"0123456789abcdef")!=64) return false;
    size_t n=strspn(c->host,"abcdefghijklmnopqrstuvwxyz0123456789-");
    return n && n<=63 && c->host[0]!='-' && c->host[n-1]!='-' &&
           strcmp(c->host+n,suffix)==0;
}

bool d1_mailbox_provision(char *params)
{
    if (!params) return false;
    char *sep=strchr(params,' ');
    if (!sep || sep==params || (size_t)(sep-params)>=sizeof(cfg.host) || strlen(sep+1)!=64)
        return false;
    d1_mailbox_config_t next={0};
    memcpy(next.host,params,(size_t)(sep-params));
    memcpy(next.token,sep+1,64);
    bool ok=false;
    nvs_handle_t db;
    if (valid(&next) && d1_network_pause_for_pairing() &&
        nvs_open("d1_mailbox",NVS_READWRITE,&db)==ESP_OK) {
        // A commit failure can leave uncertain persistent state. Wait for
        // the next boot to inspect it before allowing any legacy writes.
        allow_legacy_text(false);
        ok=nvs_set_blob(db,"device_v1",&next,sizeof(next))==ESP_OK && nvs_commit(db)==ESP_OK;
        nvs_close(db);
    }
    d1_wipe(&next,sizeof(next));
    return ok;
}

bool d1_mailbox_enabled(void)
{
    portENTER_CRITICAL(&guard);
    bool result=box.enabled;
    portEXIT_CRITICAL(&guard);
    return result;
}

void d1_mailbox_request(void)
{
    int64_t t=ms();
    portENTER_CRITICAL(&guard);
    if (box.enabled) {
        ++box.generation;
        box.requested=true;
        box.cancel=false;
        box.until=t+15000;
        memset(box.overlay,0,sizeof(box.overlay));
        memcpy(box.overlay,"WAIT",4);
    }
    portEXIT_CRITICAL(&guard);
}

void d1_mailbox_cancel(void)
{
    portENTER_CRITICAL(&guard);
    if (box.until || box.requested) {
        ++box.generation;
        box.cancel=true;
        box.requested=false;
        box.until=0;
        memset(box.overlay,0,sizeof(box.overlay));
    }
    portEXIT_CRITICAL(&guard);
}

bool d1_mailbox_overlay(char text[7])
{
    int64_t t=ms();
    portENTER_CRITICAL(&guard);
    if (box.until && t>=box.until) {
        // A slow HTTP reply must never resurrect a dismissed or expired prompt.
        ++box.generation;
        box.cancel=true;
        box.requested=false;
        box.until=0;
        memset(box.overlay,0,sizeof(box.overlay));
    }
    bool visible=box.enabled && box.until>t;
    if (visible) memcpy(text,box.overlay,7);
    else memset(text,0,7);
    portEXIT_CRITICAL(&guard);
    return visible;
}

static void show(uint32_t generation,const char *text,int64_t until)
{
    portENTER_CRITICAL(&guard);
    if (generation==box.generation) {
        box.until=until;
        memset(box.overlay,0,7);
        memcpy(box.overlay,text,strlen(text));
    }
    portEXIT_CRITICAL(&guard);
}

// The only content source for an enrolled board's remote messages is HTTPS.
const char *d1_mailbox_mqtt(const uint8_t *msg,size_t len)
{
    static const char wake[]="D1.MAIL.SYNC";
    bool match=msg && len==sizeof(wake)-1 && !memcmp(msg,wake,len);
    portENTER_CRITICAL(&guard);
    bool legacy=box.legacy_text, enabled=box.enabled;
    if (enabled && match) box.wake=true;
    portEXIT_CRITICAL(&guard);
    if (legacy) return d1_cloud_receive(msg,len);
    if (!enabled) return "mailbox_unavailable";
    return match ? NULL : "wake_only";
}

static bool online(void)
{
    d1_network_status_t n={0};
    d1_network_get_status(&n);
    return n.allowed && n.connected && n.time_synced && !n.trial && !n.cloud_trial &&
           n.mode && !strcmp(n.mode,"sta");
}

static void worker(void *arg)
{
    (void)arg;
    uint32_t seq=0,content=0,attempted=0;
    unsigned flags=0,reported=0,failures=0;
    char ticket[17]={0};
    int64_t next=0,expires=0,active=0,last_wake=0,deadline=0;
    bool linked=false,cancelling=false;
    d1_mailbox_reply_t reply={0};
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250)+1);
        int64_t t=ms();
        portENTER_CRITICAL(&guard);
        uint32_t generation=box.generation;
        bool request=box.requested,cancel=box.cancel;
        bool wake=box.wake && t-last_wake>=1500;
        if (request) deadline=box.until;
        box.requested=box.cancel=false;
        if (wake) box.wake=false;
        portEXIT_CRITICAL(&guard);
        if (cancel) deadline=0;
        // Retain the previous ticket until its cancellation is confirmed.
        if ((request || cancel || (expires && t>=expires)) && ticket[0]) {
            cancelling=true;
            expires=0;
            next=0;
        }
        if (request) next=0;
        if (deadline && t>=deadline) {
            deadline=0;
            show(generation,"RETRY",t+2500);
        }
        if (!online()) {
            linked=false;
            if (deadline || (ticket[0] && !cancelling)) {
                show(generation,"OFF",t+2500);
                deadline=expires=0;
                cancelling=ticket[0]!=0;
            }
            continue;
        }
        if (content && flags!=7) {
            bool shown=false,saved=false;
            d1_mailbox_receipt(content,&shown,&saved);
            flags|=(shown?2u:0u)|(saved?4u:0u);
        }
        if (wake) { active=t+ACTIVE_MS; last_wake=t; }
        if (linked && !wake && flags==reported && t<next) continue;
        linked=true;
        bool pairing=deadline && !cancelling;
        if (pairing) {
            uint32_t a=esp_random(),b=esp_random();
            snprintf(ticket,sizeof(ticket),"%08lx%08lx",(unsigned long)a,(unsigned long)b);
        }
        const char *action=pairing?"pair":cancelling?"cancel":"sync";
        bool ok=d1_mailbox_post(&cfg,action,seq,flags,ticket,&reply);
        bool connected=online();
        int64_t end=ms();
        portENTER_CRITICAL(&guard);
        bool current=box.generation==generation;
        portEXIT_CRITICAL(&guard);
        reported=flags;
        if (!ok || !connected || !current || (pairing && end>=deadline)) {
            if (!connected) linked=false;
            if (pairing || !current || !connected) {
                if (current && (deadline || expires)) show(generation,connected?"RETRY":"OFF",end+2500);
                deadline=expires=0;
                cancelling=ticket[0]!=0;
            }
            d1_wipe(&reply,sizeof(reply));
            // Immediate cancellation after a late pair, back off persistent faults.
            if (failures<7) ++failures;
            next=end+(pairing ? 0 : (int64_t)RETRY_MS<<(failures-1));
            continue;
        }
        failures=0;
        if (pairing) {
            deadline=0;
            expires=t+(int64_t)reply.ttl*1000;
            show(generation,reply.code,expires);
        } else {
            if (cancelling || !reply.inviting) {
                if (expires && !deadline) show(generation,"",0);
                if (expires && !cancelling) active=end+ACTIVE_MS;
                cancelling=false;
                expires=0;
                d1_wipe(ticket,sizeof(ticket));
            }
            if (reply.len && reply.seq>seq) {
                if (attempted!=reply.seq) { attempted=reply.seq; active=end+ACTIVE_MS; }
                uint32_t id=0;
                if (!d1_mailbox_accept(reply.text,reply.len,&id)) {
                    content=id;
                    seq=reply.seq;
                    flags=1;
                    reported=0;
                    active=end+ACTIVE_MS;
                }
            }
        }
        d1_wipe(&reply,sizeof(reply));
        next=deadline ? 0 : end+(expires?3000:end<active?8000:IDLE_SYNC_MS);
    }
}

bool d1_mailbox_init(void)
{
    nvs_handle_t db;
    esp_err_t rc=nvs_open("d1_mailbox",NVS_READONLY,&db);
    size_t len=sizeof(cfg);
    if (rc==ESP_OK) {
        rc=nvs_get_blob(db,"device_v1",&cfg,&len);
        nvs_close(db);
    }
    if (rc==ESP_ERR_NVS_NOT_FOUND) {
        allow_legacy_text(true);
        return true;
    }
    if (rc!=ESP_OK || len!=sizeof(cfg) || !valid(&cfg)) {
        d1_wipe(&cfg,sizeof(cfg));
        return false;
    }
    if (xTaskCreatePinnedToCore(worker,"d1_mail",12288,NULL,tskIDLE_PRIORITY,&task,0)!=pdPASS) {
        d1_wipe(&cfg,sizeof(cfg));
        return false;
    }
    portENTER_CRITICAL(&guard);
    box.enabled=true;
    portEXIT_CRITICAL(&guard);
    return true;
}
