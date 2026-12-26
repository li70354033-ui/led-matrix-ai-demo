/* Offline harness. Device routing, parsing, grant, digest comparison and OTA
 * decisions come from the firmware. Never create a thread, socket or flash file. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <time.h>
#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif

typedef int esp_err_t, portMUX_TYPE, esp_ota_handle_t;
typedef unsigned socklen_t;
typedef void *httpd_handle_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define HTTP_GET 1
#define HTTP_POST 2
#define AF_INET 2
#define ntohl(x) (x)
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(p) do{assert(!*(p));++*(p);}while(0)
#define portEXIT_CRITICAL(p) do{assert(*(p)==1);--*(p);}while(0)
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define xTaskCreatePinnedToCore(fn,n,s,p,r,h,c) ((void)&fn,pdPASS)
#define vTaskDelay(t) ((void)(t))
#define HTTPD_DEFAULT_CONFIG() {0}
#define httpd_uri_match_wildcard NULL
#define OTA_WITH_SEQUENTIAL_WRITES 0xfffffffeu
#define PSA_HASH_OPERATION_INIT {0}
#define PSA_ALG_SHA_256 1
#define PSA_SUCCESS 0
#include "d1_web.h"
#include "d1_setup.h"
#include "d1_control.h"
#include "d1_store.h"
#include "d1_power.h"
#include "d1_selftest.h"
#include "d1_scan.h"

typedef struct { uint32_t size; } esp_partition_t;
typedef struct { size_t n; } psa_hash_operation_t;
typedef struct { int method; const char *uri; size_t content_len;
    const uint8_t *body; size_t bytes,pos;
    const char *host,*origin,*auth,*type; } httpd_req_t;
typedef struct {const char *uri; int method; esp_err_t (*handler)(httpd_req_t *);} httpd_uri_t;
typedef struct { int core_id,stack_size,max_open_sockets,recv_wait_timeout,send_wait_timeout;
    bool lru_purge_enable; void *uri_match_fn; esp_err_t (*open_fn)(httpd_handle_t,int); } httpd_config_t;
struct sockaddr {unsigned dummy;};
struct sockaddr_in { int sin_family,sin_port; struct {uint32_t s_addr;} sin_addr; };
typedef void (*sha_fn)(const uint8_t *, size_t, uint8_t *);
static sha_fn calculate;
static const uint8_t *html_start,*html_end,*font_start,*font_end,*setup_start,*setup_end;
static int setup_level;
static bool claimed;
static const esp_partition_t inactive={3*1024*1024};
static uint8_t scratch[8195],hash_input[3*1024*1024],written[3*1024*1024],rendered[8192];
static char response[256*1024],command[256],fault[48];
static d1_network_config_t submitted;
static d1_scroll_params_t scroll_params;
static int64_t clock_us;
static bool good_power,ap,paired;
static uint32_t interface_ip,peer_ip;
static struct {
    int alloc,status,closed,no_store,csp,header,recv,responded,active,location,claims,scans,submits;
    int touches,plays,nearby,near_len,binary,clock_sets;
    int commands,config,bitmap,begin,writes,finish,abort,commit,selected,hash_calls;
    int bytes,bitmap_bytes,rearm,interrupted;
} stats;

static bool inject(const char *name){return !strcmp(fault,name);}
static int64_t esp_timer_get_time(void){return clock_us;}
static void *heap_caps_malloc(size_t bytes,int flags)
{
    assert(bytes==8193);
    stats.alloc=flags;
    scratch[0]=0xa7;scratch[8194]=0x7a;
    return scratch+1;
}
static int getpeername(int fd,struct sockaddr *a,socklen_t *n)
{
    (void)fd;(void)n;
    struct sockaddr_in *s=(struct sockaddr_in *)a;
    s->sin_family=AF_INET;s->sin_addr.s_addr=peer_ip;return 0;
}
static int getsockname(int fd,struct sockaddr *a,socklen_t *n)
{
    (void)fd;(void)n;
    struct sockaddr_in *s=(struct sockaddr_in *)a;
    s->sin_family=AF_INET;s->sin_addr.s_addr=interface_ip;return 0;
}
// UDP calls are intentionally unreachable here. Test portal_dns independently.
#define SOCK_DGRAM 2
#define IPPROTO_UDP 17
#define MSG_DONTWAIT 8
#define htons(x) (x)
#define htonl(x) (x)
static int socket(int af,int type,int proto){(void)af;(void)type;(void)proto;abort();}
static int bind(int fd,struct sockaddr *a,size_t n){(void)fd;(void)a;(void)n;abort();}
static int close(int fd){(void)fd;abort();}
static int recvfrom(int fd,void *dst,size_t n,int flags,struct sockaddr *a,socklen_t *s)
{(void)fd;(void)dst;(void)n;(void)flags;(void)a;(void)s;abort();}
static int sendto(int fd,void *src,size_t n,int flags,struct sockaddr *a,socklen_t s)
{(void)fd;(void)src;(void)n;(void)flags;(void)a;(void)s;abort();}
void d1_network_get_status(d1_network_status_t *s)
{
    *s=(d1_network_status_t){.mode=ap?"ap":"sta"};
    strcpy(s->ap_ssid,setup_level?"D1-ABCD":"LED-Demo-0000");
}
bool d1_setup_active(void){return setup_level>0;}
bool d1_setup_ready(void){return d1_setup_active()&&!inject("not_ready");}
static const char demo_token[]="eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";
bool d1_setup_claim(char token[33])
{
    if(inject("claim_busy"))return false;
    strcpy(token,demo_token);claimed=true;setup_level=2;stats.claims++;return true;
}
int d1_setup_auth(const char *token){return claimed&&!strcmp(token,demo_token)?setup_level:0;}
bool d1_setup_touch(const char *token)
{
    if(d1_setup_auth(token)!=2)return false;
    stats.touches++;return true;
}
void d1_setup_finish(const char *token){assert(d1_setup_auth(token)==2);}
void d1_setup_cancel(const char *token){assert(d1_setup_auth(token));claimed=false;}
bool d1_setup_scan(const char *token)
{assert(d1_setup_auth(token)==2);stats.scans++;return !inject("busy_scan");}
size_t d1_setup_list(const char *token,char *buf,size_t cap)
{
    assert(d1_setup_auth(token)==2 && cap>=1536);
    strcpy(buf,"{\"nets\":[],\"busy\":false,\"bound\":true,\"reason\":\"none\"}");
    return strlen(buf);
}
const char *d1_setup_submit(const char *token,const char *form)
{
    assert(d1_setup_auth(token)==2 && form[0]);
    stats.submits++;
    return inject("invalid_wifi")?"invalid_wifi":NULL;
}
bool d1_network_http_active(bool active){(void)active;return true;}
bool d1_power_wifi_allowed(void){return good_power;}
bool d1_power_ota_allowed(void){return good_power&&!inject("rail_active");}
bool d1_selftest_active(void){return inject("selftest");}
bool d1_store_paired(void){return paired;}
bool d1_store_authorize(const char *s){return paired&&!strcmp(s,"00000000000000000000000000000000");}
esp_err_t d1_store_configure(d1_network_config_t *cfg)
{
    stats.config++;submitted=*cfg;
    return inject("reject_config")?ESP_FAIL:ESP_OK;
}
void d1_scan_mark(const char *name,bool on)
{
    assert(!strcmp(name,"httpd"));assert(on!=!!stats.active);stats.active=on;
}
bool d1_http_command(char *s,char *dst,size_t n)
{
    stats.commands++;assert(strlen(s)<sizeof(command));strcpy(command,s);
    snprintf(dst,n,"{\"ok\":true}");return !inject("cmd_busy");
}
size_t d1_control_play(char *dst,size_t cap)
{
    assert(setup_level==2 && claimed && good_power && ap);
    stats.plays++;
    if(inject("play_busy"))return 0;
    if(inject("play_overflow"))return cap;
    if(inject("revoke_on_play"))claimed=false;
    return (size_t)snprintf(dst,cap,"{\"ok\":true,\"bright\":8,\"speed\":30,\"right\":false,"
                                    "\"force\":false,\"preview\":false,\"source\":\"saved\"}");
}
const char *d1_control_nearby(const char *action,const uint8_t *bytes,size_t n,unsigned *replaced)
{
    assert(setup_level==2 && claimed && good_power && ap && replaced);
    assert(stats.nearby<stats.touches && strlen(action)<sizeof(command));
    stats.nearby++;stats.near_len=(int)n;
    strcpy(command,action);
    if(n) {
        assert((!strcmp(action,"preview") || !strcmp(action,"save")) && bytes && n>=4 && n<=1028);
        memcpy(rendered,bytes,n);
    } else assert((!strcmp(action,"restore") || !strcmp(action,"exit")) && !bytes);
    if(inject("busy") || inject("save_failed") || inject("invalid_text") || inject("invalid_settings") ||
       inject("power_denied") || inject("not_ready") || inject("unauthorized"))return fault;
    *replaced=inject("replacements")?2:0;
    return NULL;
}
const char *d1_http_bitmap(const uint8_t *bytes,size_t n,const d1_scroll_params_t *p)
{
    stats.bitmap++;scroll_params=*p;
    assert(n<=sizeof(rendered));memcpy(rendered,bytes,n);stats.bitmap_bytes=(int)n;
    return inject("bitmap_busy")?"busy":NULL;
}
static const char *field(httpd_req_t *r,const char *k)
{
    if(!strcmp(k,"Host"))return r->host;
    if(!strcmp(k,"Authorization"))return r->auth;
    if(!strcmp(k,"Content-Type"))return r->type;
    if(!strcmp(k,"Origin"))return r->origin;
    return NULL;
}
static size_t httpd_req_get_hdr_value_len(httpd_req_t *r,const char *k)
{const char *p=field(r,k);return p?strlen(p):0;}
static int copy_value(const char *s,char *dst,size_t n)
{if(!s||strlen(s)>=n)return ESP_FAIL;strcpy(dst,s);return ESP_OK;}
static int httpd_req_get_hdr_value_str(httpd_req_t *r,const char *k,char *dst,size_t n)
{return copy_value(field(r,k),dst,n);}
static int httpd_req_get_url_query_str(httpd_req_t *r,char *dst,size_t n)
{const char *s=strchr(r->uri,'?');return copy_value(s?s+1:NULL,dst,n);}
static int httpd_req_recv(httpd_req_t *r,char *dst,size_t n)
{
    stats.recv++;
    if(inject("timeout"))clock_us+=121000000;
    if(inject("read_fail"))return -1;
    if(inject("sta_on_recv"))ap=false;
    if(inject("lost_on_recv"))good_power=false;
    if(inject("revoke_on_recv"))claimed=false;
    if(n>r->bytes-r->pos)n=r->bytes-r->pos;
    if(n>251)n=251;  /* force partial receives */
    if(n)memcpy(dst,r->body+r->pos,n);
    r->pos+=n;
    return (int)n;
}
static void httpd_resp_set_type(httpd_req_t *r,const char *s)
{(void)r;stats.binary=!strcmp(s,"application/octet-stream");}
static void httpd_resp_set_hdr(httpd_req_t *r,const char *k,const char *s)
{
    (void)r;
    if(!strcmp(k,"Cache-Control"))stats.no_store=!strcmp(s,"no-store");
    if(!strcmp(k,"Location"))stats.location=!strcmp(s,"http://192.168.4.1/");
    if(!strcmp(k,"Connection"))stats.closed=!strcmp(s,"close");
    if(!strcmp(k,"Content-Security-Policy"))stats.csp=strstr(s,"frame-ancestors 'none'")!=NULL;
}
static void httpd_resp_set_status(httpd_req_t *r,const char *s){(void)r;stats.status=atoi(s);}
static int httpd_resp_send(httpd_req_t *r,const char *p,ptrdiff_t n)
{
    (void)r;assert(n>=0&&(size_t)n<sizeof(response));assert(!stats.responded);
    memcpy(response,p,(size_t)n);response[n]=0;stats.responded=(int)n;return ESP_OK;
}
static int httpd_resp_sendstr(httpd_req_t *r,const char *p){return httpd_resp_send(r,p,(ptrdiff_t)strlen(p));}
static int httpd_start(httpd_handle_t *h,const httpd_config_t *cfg){(void)h;(void)cfg;abort();}
static int httpd_stop(httpd_handle_t h){(void)h;abort();}
static int httpd_register_uri_handler(httpd_handle_t h,const httpd_uri_t *u){(void)h;(void)u;abort();}

static const esp_partition_t *esp_ota_get_next_update_partition(const void *p)
{(void)p;return inject("no_slot")?NULL:&inactive;}
static int esp_ota_begin(const esp_partition_t *p,unsigned flag,esp_ota_handle_t *h)
{
    assert(p==&inactive&&flag==OTA_WITH_SEQUENTIAL_WRITES&&d1_ota_busy());
    stats.begin++;stats.bytes=0;*h=7;
    return inject("begin_fail")?ESP_FAIL:ESP_OK;
}
static int esp_ota_write(esp_ota_handle_t h,const void *p,size_t n)
{
    assert(h==7&&n<=4096&&n+(size_t)stats.bytes<=sizeof(written));
    stats.writes++;
    if(inject("write_fail"))return ESP_FAIL;
    memcpy(written+stats.bytes,p,n);stats.bytes+=(int)n;
    if(inject("drop_on_write"))good_power=false;
    if(inject("cancel_on_write")){d1_ota_cancel();stats.interrupted++;}
    if(inject("rearm"))stats.rearm=d1_ota_arm("0000000000000000000000000000000000000000000000000000000000000000");
    return ESP_OK;
}
static int esp_ota_end(esp_ota_handle_t h)
{
    assert(h==7);stats.finish++;
    if(inject("drop_on_end"))good_power=false;
    if(inject("cancel_on_end")){d1_ota_cancel();stats.interrupted++;}
    return inject("bad_image")?ESP_FAIL:ESP_OK;
}
static int esp_ota_abort(esp_ota_handle_t h){assert(h==7);stats.abort++;return ESP_OK;}
static int esp_ota_set_boot_partition(const esp_partition_t *p)
{
    assert(p==&inactive);stats.commit++;
    if(inject("commit_fail"))return ESP_FAIL;
    stats.selected++;return ESP_OK;
}
static int psa_hash_setup(psa_hash_operation_t *op,int algorithm)
{assert(algorithm==PSA_ALG_SHA_256);op->n=0;return inject("hash_fail")?-1:0;}
static int psa_hash_update(psa_hash_operation_t *op,const uint8_t *p,size_t n)
{
    assert(op->n+n<=sizeof(hash_input));memcpy(hash_input+op->n,p,n);op->n+=n;
    if(inject("drop_on_hash"))good_power=false;
    return inject("hash_write_fail")?-1:0;
}
static int psa_hash_finish(psa_hash_operation_t *op,uint8_t *out,size_t n,size_t *len)
{
    assert(n==32);stats.hash_calls++;*len=32;calculate(hash_input,op->n,out);
    return inject("hash_end_fail")?-1:0;
}
static void psa_hash_abort(psa_hash_operation_t *op){op->n=0;}

#include "d1_policy.c"
// Test wall-clock writes without touching the development computer clock.
struct timeval { time_t tv_sec; long tv_usec; };
static int mock_settimeofday(const struct timeval *tv,const void *zone) {
    assert(!zone && tv->tv_sec>=1735689600LL && tv->tv_sec<4102444800LL && tv->tv_usec==0);
    if (inject("clock_fail")) return -1;
    stats.clock_sets++;
    return 0;
}
#define settimeofday mock_settimeofday
#include "d1_web_host.c"

EXPORT int probe_init(sha_fn fn,const uint8_t *html,size_t h,const uint8_t *font,size_t f,const uint8_t *setup,size_t q)
{
    setup_start=setup;setup_end=setup+q;setup_level=0;claimed=false;
    calculate=fn;html_start=html;html_end=html+h;font_start=font;font_end=font+f;
    memset(&stats,0,sizeof(stats));clock_us=100;
    fault[0]=0;good_power=true;ap=true;paired=true;writing=false;reboot_at=0;
    d1_ota_cancel();
    return d1_web_init();
}
EXPORT void probe_setup(int level){setup_level=level;}
EXPORT size_t probe_dns(uint8_t *p,size_t n,size_t cap){return portal_dns(p,n,cap);}
EXPORT void probe_fault(const char *label)
{
    assert(strlen(label)<sizeof(fault));strcpy(fault,label);
    ap=!inject("sta");paired=!inject("not_paired");good_power=!inject("no_power");
}
EXPORT int probe_open(uint32_t local,uint32_t remote)
{interface_ip=local;peer_ip=remote;return on_open(NULL,1);}
EXPORT void probe_time(int64_t dt){clock_us+=dt;}
EXPORT int probe_arm(const char *s){return d1_ota_arm(s);}
EXPORT void probe_cancel(void){d1_ota_cancel();}
EXPORT int probe_stat(const char *s)
{
#define STAT(k) if(!strcmp(#k,s))return stats.k
    STAT(claims);STAT(scans);STAT(submits);STAT(location);
    STAT(clock_sets);STAT(touches);STAT(plays);STAT(nearby);STAT(near_len);STAT(binary);
    STAT(alloc);STAT(status);STAT(closed);STAT(no_store);STAT(csp);STAT(recv);STAT(responded);
    STAT(commands);STAT(config);STAT(bitmap);STAT(begin);STAT(writes);STAT(finish);STAT(abort);
    STAT(commit);STAT(selected);STAT(hash_calls);STAT(bytes);STAT(bitmap_bytes);STAT(rearm);STAT(interrupted);
#undef STAT
    if(!strcmp(s,"armed"))return d1_ota_armed();
    if(!strcmp(s,"busy"))return d1_ota_busy();
    if(!strcmp(s,"due"))return d1_ota_reboot_due();
    if(!strcmp(s,"speed"))return (int)scroll_params.speed;
    if(!strcmp(s,"width"))return (int)scroll_params.width;
    if(!strcmp(s,"right"))return scroll_params.right;
    if(!strcmp(s,"force"))return scroll_params.force;
    abort();
}
EXPORT const void *probe_bytes(const char *s)
{
    if(!strcmp(s,"written"))return written;
    if(!strcmp(s,"bitmap"))return rendered;
    if(!strcmp(s,"cmd"))return command;
    if(!strcmp(s,"ssid"))return submitted.ssid;
    if(!strcmp(s,"topic"))return submitted.topic;
    if(!strcmp(s,"pass"))return submitted.password;
    if(!strcmp(s,"appid"))return submitted.appid;
    if(!strcmp(s,"secret"))return submitted.secret;
    if(!strcmp(s,"host"))return submitted.host;
    if(!strcmp(s,"response"))return response;
    abort();
}
EXPORT int probe_http(int method,const char *uri,const uint8_t *body,size_t bytes,size_t declared,
                      const char *auth,const char *type,const char *host,const char *origin)
{
    stats.status=200;stats.location=stats.no_store=stats.closed=stats.csp=stats.responded=0;
    memset(scratch+1,0x95,8193);
    httpd_req_t req={method,uri,declared,body,bytes,0,host,origin,auth,type};
    int rc=route(&req);
    if(scratch[0]!=0xa7||scratch[8194]!=0x7a||stats.active||!stats.responded)return -8;
    for(size_t i=1;i<=8193;i++)if(scratch[i])return -9;
    return rc;
}
