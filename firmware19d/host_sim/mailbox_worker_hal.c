// Deterministic scheduler for the production firmware worker. No sockets,
// real clocks, flash, credentials or threads. One input line per iteration.
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "d1_mailbox.h"
#include "d1_mailbox_http.h"
typedef int esp_err_t, nvs_handle_t, portMUX_TYPE, TaskHandle_t;
#include "d1_control.h"

enum { ESP_OK=0, ESP_ERR_NVS_NOT_FOUND=1, pdPASS=1, NVS_READONLY=0, NVS_READWRITE=1 };
static const char *profile;
static bool boot_as(const char *name){return !strcmp(profile,name);}
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(p) assert(!(*(p))++)
#define portEXIT_CRITICAL(p) assert(!--(*(p)))
#define pdMS_TO_TICKS(t) (t)
static void (*run_task)(void *);
#define xTaskCreatePinnedToCore(fn,name,stack,arg,priority,handle,cpu) \
    (boot_as("no_task")?0:(*(handle)=1,run_task=(fn),pdPASS))
static int64_t clock_ms=2000;
static int64_t esp_timer_get_time(void){return clock_ms*1000;}
static uint32_t esp_random(void){static uint32_t value;return ++value;}
static void vTaskDelay(int ticks);
void d1_wipe(void *p,size_t n){memset(p,0,n);}
bool d1_network_pause_for_pairing(void){return boot_as("provision") || boot_as("failed_commit");}
static int nvs_open(const char *space,int mode,int *db)
{
    assert(!strcmp(space,"d1_mailbox"));
    if(mode==NVS_READONLY){
        if(boot_as("no_namespace"))return ESP_ERR_NVS_NOT_FOUND;
        if(boot_as("open_error"))return -1;
    }else assert(mode==NVS_READWRITE && d1_network_pause_for_pairing());
    *db=1;
    return ESP_OK;
}
#define nvs_close(db) ((void)(db))
#define nvs_set_blob(db,key,data,n) (assert(d1_network_pause_for_pairing()),ESP_OK)
#define nvs_commit(db) (boot_as("failed_commit")?-1:ESP_OK)
static int nvs_get_blob(int db,const char *key,d1_mailbox_config_t *config,size_t *size)
{
    assert(db==1 && !strcmp(key,"device_v1") && *size==sizeof(*config));
    if(boot_as("no_key") || d1_network_pause_for_pairing())return ESP_ERR_NVS_NOT_FOUND;
    if(boot_as("read_error"))return -1;
    if(boot_as("short_record"))--*size;
    strcpy(config->host,"offline.dev-hz.cloudbasefunction.cn");
    memset(config->token,boot_as("bad_record")?'z':'a',64);
    return ESP_OK;
}

#include "d1_mailbox.c"

static bool connected=true,inviting,reject,shown,saved;
static bool loss,late,timeout,dismiss,replace,duplicate,drop_link;
static unsigned offer,accepts,legacy,out_seq,out_flags;
static char issued[17];
static const char *out_action;
void d1_network_get_status(d1_network_status_t *n)
{
    assert(!guard);
    *n=(d1_network_status_t){.allowed=true,.mode="sta",.time_synced=true,.connected=connected};
}
const char *d1_cloud_receive(const uint8_t *msg,size_t n)
{
    assert(!guard && n==3 && !memcmp(msg,"old",3));
    ++legacy;
    return NULL;
}
const char *d1_mailbox_accept(const uint8_t *msg,size_t n,uint32_t *id)
{
    assert(!guard && n==3 && !memcmp(msg,"ABC",3));
    ++accepts;
    if(reject)return "local_mode";
    *id=100+offer;
    shown=saved=false;
    return NULL;
}
void d1_mailbox_receipt(uint32_t id,bool *visible,bool *stored)
{
    assert(!guard && id>=101);
    *visible=shown;
    *stored=saved;
}
static const char *prompt(void)
{
    char s[7];
    bool visible=d1_mailbox_overlay(s);
    if(!visible){assert(!memcmp(s,(char[7]){0},7));return "-";}
    if(!memcmp(s,"WAIT\0\0",7))return "WAIT";
    if(!strcmp(s,"RETRY"))return "RETRY";
    if(!strcmp(s,"OFF"))return "OFF";
    assert(!memcmp(s,"001234",7));
    return "CODE"; // never print the ticket or the digits
}
bool d1_mailbox_post(const d1_mailbox_config_t *config,const char *action,
                     uint32_t seq,unsigned flags,const char *tag,d1_mailbox_reply_t *r)
{
    assert(!guard && connected && config && !out_action);
    out_action=action;
    out_seq=seq;
    out_flags=flags;
    memset(r,0,sizeof(*r));
    if(!strcmp(action,"pair")){
        // No new invitation until the old one is consumed or revoked.
        assert(!inviting && strlen(tag)==16 && strcmp(tag,issued));
        strcpy(issued,tag);
        inviting=true;
        r->ttl=120;
        memcpy(r->code,"001234",7);
    }else{
        if(!strcmp(action,"cancel")){
            assert(*issued && !strcmp(tag,issued));
            if(!loss)inviting=false;
        }else assert(!strcmp(action,"sync"));
        if(*tag)assert(!strcmp(tag,issued));
        r->inviting=inviting;
        if(offer>seq || (duplicate && offer)){
            r->seq=offer;
            memcpy(r->text,"ABC",3);
            r->len=3;
        }
    }
    // These events happen *inside* the blocking POST, before worker resumes.
    if(late || timeout)clock_ms+=16000;
    if(timeout)assert(!strcmp(prompt(),"-"));
    if(dismiss)d1_mailbox_cancel();
    if(replace)d1_mailbox_request();
    if(drop_link)connected=false;
    if(loss)memset(r,0,sizeof(*r));
    return !loss;
}

static void vTaskDelay(int ticks)
{
    static bool started;
    assert(ticks>0 && !guard);
    if(started)printf("%s %u %u %s %u %u\n",out_action?out_action:"-",out_seq,out_flags,prompt(),accepts,legacy);
    started=true;
    out_action=NULL;
    out_seq=out_flags=0;
    loss=late=timeout=dismiss=replace=duplicate=drop_link=false;
    char line[128];
    if(!fgets(line,sizeof(line),stdin))exit(0);
    char *word=strtok(line," \r\n");
    assert(word);
    clock_ms+=atoi(word);
    while((word=strtok(NULL," \r\n"))!=NULL){
        if(!strcmp(word,"press"))d1_mailbox_request();
        else if(!strcmp(word,"cancel"))d1_mailbox_cancel();
        else if(!strcmp(word,"offline"))connected=false;
        else if(!strcmp(word,"online"))connected=true;
        else if(!strcmp(word,"consume"))inviting=false;
        else if(!strcmp(word,"message"))++offer;
        else if(!strcmp(word,"duplicate"))duplicate=true;
        else if(!strcmp(word,"reject"))reject=true;
        else if(!strcmp(word,"allow"))reject=false;
        else if(!strcmp(word,"show"))shown=true;
        else if(!strcmp(word,"save"))saved=true;
        else if(!strcmp(word,"loss"))loss=true;
        else if(!strcmp(word,"drop_link"))drop_link=true;
        else if(!strcmp(word,"late"))late=true;
        else if(!strcmp(word,"timeout"))timeout=true;
        else if(!strcmp(word,"dismiss"))dismiss=true;
        else if(!strcmp(word,"replace"))replace=true;
        else if(!strcmp(word,"wake"))assert(!d1_mailbox_mqtt((const uint8_t*)"D1.MAIL.SYNC",12));
        else if(!strcmp(word,"legacy"))assert(d1_mailbox_mqtt((const uint8_t*)"old",3));
        else if(!strcmp(word,"invalid")){
            static const uint8_t padded[]="D1.MAIL.SYNC\0X";
            assert(d1_mailbox_mqtt(padded,11));
            assert(d1_mailbox_mqtt(padded,13));
            assert(d1_mailbox_mqtt(padded,14));
            assert(d1_mailbox_mqtt((const uint8_t*)"D1.MAIL.SYNc",12));
            assert(d1_mailbox_mqtt((const uint8_t*)"D1.MAIL.SYNC ",13));
            assert(d1_mailbox_mqtt((const uint8_t*)" D1.MAIL.SYNC",13));
            assert(d1_mailbox_mqtt(NULL,0));
        }
        else abort();
    }
}
int main(int argc,char **argv)
{
    profile=argc==2?argv[1]:"normal";
    const uint8_t *old=(const uint8_t*)"old", *wake=(const uint8_t*)"D1.MAIL.SYNC";
    // The network registers this callback before the device identity is read.
    assert(d1_mailbox_mqtt(old,3) && d1_mailbox_mqtt(wake,12) && !legacy);
    bool ok=d1_mailbox_init();
    if(!boot_as("normal")){
        bool unconfigured=boot_as("no_key") || boot_as("no_namespace") || d1_network_pause_for_pairing();
        assert(ok==unconfigured && !d1_mailbox_enabled() && !run_task);
        if(unconfigured){
            assert(!d1_mailbox_mqtt(old,3) && legacy==1);
            if(d1_network_pause_for_pairing()){
                char input[180]="offline.dev-hz.cloudbasefunction.cn ";
                memset(input+strlen(input),'a',64);
                assert(d1_mailbox_provision(input)==boot_as("provision"));
                assert(d1_mailbox_mqtt(old,3) && d1_mailbox_mqtt(wake,12) && legacy==1);
            }
        }else assert(d1_mailbox_mqtt(old,3) && d1_mailbox_mqtt(wake,12) && !legacy);
        return 0;
    }
    assert(ok && d1_mailbox_enabled() && run_task);
    run_task(NULL);
    return 1;
}
