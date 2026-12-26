// Local-only HTTP. The network owner serializes AP and station lifetimes.
// No HTTP handler runs on the station network and no route grants LED power.
#include "d1_web.h"
#include "d1_setup.h"
#include "d1_control.h"
#include "d1_render.h"
#include "d1_store.h"
#include "d1_power.h"
#include "d1_selftest.h"
#include "d1_scan.h"
#include "version.h"
#include <string.h>
#include <stdio.h>
#include <sys/time.h>
#include "esp_http_server.h"
#include "esp_timer.h"
#include "esp_ota_ops.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "lwip/sockets.h"
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "psa/crypto.h"

extern const uint8_t html_start[] asm("_binary_index_html_start");
extern const uint8_t html_end[] asm("_binary_index_html_end");
extern const uint8_t setup_start[] asm("_binary_setup_html_start");
extern const uint8_t setup_end[] asm("_binary_setup_html_end");
extern const uint8_t font_start[] asm("_binary_matrix16_bin_start");
extern const uint8_t font_end[] asm("_binary_matrix16_bin_end");
static portMUX_TYPE ota_lock=portMUX_INITIALIZER_UNLOCKED;
static int64_t arm_until,reboot_at;
static bool writing, cancelled, committing;
static uint8_t required[32];
static uint8_t *data;
static char reply[D1_RESPONSE_BYTES];

typedef enum { WEB_CLOSED, WEB_SETUP, WEB_SERVICE } web_mode_t;
static web_mode_t web_mode(void)
{
    d1_network_status_t s;
    d1_network_get_status(&s);
    if (!s.mode || strcmp(s.mode,"ap") || !d1_power_wifi_allowed()) return WEB_CLOSED;
    // Never fall through to the maintenance UI during a temporary AP teardown.
    if (!strncmp(s.ap_ssid,"D1-",3)) return d1_setup_active() ? WEB_SETUP : WEB_CLOSED;
    return !d1_setup_active() && d1_store_paired() ? WEB_SERVICE : WEB_CLOSED;
}
static bool ap_ok(void)
{
    return web_mode()!=WEB_CLOSED;
}
static bool upgrade_ok(void)
{
    return web_mode()==WEB_SERVICE && d1_power_ota_allowed() && !d1_selftest_active();
}
bool d1_ota_arm(const char *hex)
{
    uint8_t target[32];
    if (!d1_hex(hex,target,32) || !upgrade_ok()) return false;
    portENTER_CRITICAL(&ota_lock);
    bool allow=!writing && !reboot_at;
    if (allow) {
        memcpy(required,target,32);
        arm_until=esp_timer_get_time()+180000000;
    }
    portEXIT_CRITICAL(&ota_lock);
    return allow;
}
bool d1_ota_busy(void)
{
    portENTER_CRITICAL(&ota_lock);
    bool b=writing || reboot_at;
    portEXIT_CRITICAL(&ota_lock);
    return b;
}
void d1_ota_cancel(void)
{
    portENTER_CRITICAL(&ota_lock);
    if (writing && !committing) cancelled=true;
    arm_until=0;
    memset(required,0,sizeof(required));
    portEXIT_CRITICAL(&ota_lock);
}
bool d1_ota_armed(void)
{
    portENTER_CRITICAL(&ota_lock);
    bool b=arm_until>esp_timer_get_time();
    portEXIT_CRITICAL(&ota_lock);
    return b;
}
bool d1_ota_reboot_due(void)
{
    portENTER_CRITICAL(&ota_lock);
    bool b=reboot_at && esp_timer_get_time()>=reboot_at;
    portEXIT_CRITICAL(&ota_lock);
    return b;
}

static esp_err_t on_open(httpd_handle_t server,int fd)
{
    (void)server;
    struct sockaddr_in local={0},peer={0};
    socklen_t size=sizeof(local);
    if (getsockname(fd,(struct sockaddr *)&local,&size)!=0 || local.sin_family!=AF_INET ||
        ntohl(local.sin_addr.s_addr)!=0xc0a80401u) return ESP_FAIL;
    size=sizeof(peer);
    if (getpeername(fd,(struct sockaddr *)&peer,&size)!=0 || peer.sin_family!=AF_INET) return ESP_FAIL;
    uint32_t remote=ntohl(peer.sin_addr.s_addr);
    return remote>0xc0a80401u && remote<0xc0a804ffu && ap_ok()?ESP_OK:ESP_FAIL;
}
static bool header(httpd_req_t *r,const char *key,const char *value,bool missing_ok)
{
    char buf[96];
    size_t len=httpd_req_get_hdr_value_len(r,key);
    if (!len) return missing_ok;
    return len<sizeof(buf) && httpd_req_get_hdr_value_str(r,key,buf,sizeof(buf))==ESP_OK && !strcmp(buf,value);
}
static bool authorized(httpd_req_t *r)
{
    char auth[40]={0};
    bool ok=httpd_req_get_hdr_value_len(r,"Authorization")==39 &&
        httpd_req_get_hdr_value_str(r,"Authorization",auth,sizeof(auth))==ESP_OK &&
        !memcmp(auth,"Bearer ",7) && d1_store_authorize(auth+7);
    d1_wipe(auth,sizeof(auth));
    return ok;
}
static esp_err_t reject(httpd_req_t *r,const char *why)
{
    // Always discard the TCP connection on rejected / partially read bodies.
    char message[146];
    snprintf(message,sizeof(message),"{\"ok\":false,\"err\":\"%s\"}",why);
    httpd_resp_set_status(r,!strcmp(why,"unauthorized")?"401 Unauthorized":"400 Bad Request");
    httpd_resp_set_hdr(r,"Connection","close");
    httpd_resp_sendstr(r,message);
    return ESP_FAIL;
}
static bool read_exact(httpd_req_t *r,uint8_t *dst,size_t n,int64_t until)
{
    while (n) {
        if (esp_timer_get_time()>=until || !ap_ok()) return false;
        int got=httpd_req_recv(r,(char *)dst,n);
        if (got<=0) return false;
        dst+=got;
        n-=(size_t)got;
    }
    return esp_timer_get_time()<until && ap_ok();
}
static bool type_is(httpd_req_t *r,const char *expected)
{
    char actual[80];
    if (httpd_req_get_hdr_value_str(r,"Content-Type",actual,sizeof(actual))!=ESP_OK) return false;
    size_t n=strcspn(actual,";");
    return n==strlen(expected) && !memcmp(actual,expected,n);
}

// Pin the intended image to a trusted USB digest BEFORE writing. The inactive
// slot can be partially overwritten on failure but it must never become bootable
// via this request unless the digest, image, board and power all pass.
static bool transfer_ok(bool commit)
{
    if (!upgrade_ok()) return false;
    portENTER_CRITICAL(&ota_lock);
    bool ok=writing && !cancelled;
    if (ok && commit) committing=true; // past this point boot selection cannot be cancelled
    portEXIT_CRITICAL(&ota_lock);
    return ok;
}
static esp_err_t update(httpd_req_t *r)
{
    const esp_partition_t *slot=esp_ota_get_next_update_partition(NULL);
    if (!slot || !upgrade_ok() || !type_is(r,"application/octet-stream") ||
        r->content_len<288 || r->content_len>slot->size) return reject(r,"ota_unavailable");
    uint8_t expect[32],hash[32];
    portENTER_CRITICAL(&ota_lock);
    bool grant=arm_until>esp_timer_get_time() && !writing && !reboot_at;
    if (grant) {
        memcpy(expect,required,32);
        memset(required,0,sizeof(required));
        arm_until=0;
        cancelled=false;
        writing=true;
    }
    portEXIT_CRITICAL(&ota_lock);
    if (!grant) return reject(r,"usb_grant_required");
    int64_t deadline=esp_timer_get_time()+120000000;
    size_t remain=r->content_len,hash_len=0;
    esp_ota_handle_t handle=0;
    bool opened=false;
    psa_hash_operation_t op=PSA_HASH_OPERATION_INIT;
    const char *err="ota_digest";
    if (psa_hash_setup(&op,PSA_ALG_SHA_256)!=PSA_SUCCESS) goto complete;
    while (remain) {
        size_t n=remain>4096?4096:remain;
        err="ota_interrupted";
        if (!read_exact(r,data,n,deadline) || !transfer_ok(false)) goto complete;
        if (!opened) {
            err="wrong_project_chip_or_version";
            if (!d1_app_prefix(data,n,FW_VERSION)) goto complete;
            err="ota_begin";
            if (esp_ota_begin(slot,OTA_WITH_SEQUENTIAL_WRITES,&handle)!=ESP_OK) goto complete;
            opened=true;
        }
        err="ota_write";
        if (psa_hash_update(&op,data,n)!=PSA_SUCCESS || !transfer_ok(false) ||
            esp_ota_write(handle,data,n)!=ESP_OK) goto complete;
        remain-=n;
    }
    err="digest_mismatch";
    if (psa_hash_finish(&op,hash,sizeof(hash),&hash_len)!=PSA_SUCCESS || hash_len!=32 ||
        !d1_safe_equal(hash,expect,32)) goto complete;
    err="invalid_image";
    opened=false;
    if (esp_ota_end(handle)!=ESP_OK) goto complete;
    err="ota_commit";
    if (!transfer_ok(true) || esp_ota_set_boot_partition(slot)!=ESP_OK) goto complete;
    err=NULL;
complete:
    psa_hash_abort(&op);
    if (opened) esp_ota_abort(handle);
    d1_wipe(data,4096);
    if (!err) httpd_resp_sendstr(r,"{\"ok\":true,\"cmd\":\"ota\",\"data\":{\"reboot\":true}}");
    portENTER_CRITICAL(&ota_lock);
    if (!err) reboot_at=esp_timer_get_time()+1200000;
    writing=false;
    committing=false;
    portEXIT_CRITICAL(&ota_lock);
    return err?reject(r,err):ESP_OK;
}
static esp_err_t send_font(httpd_req_t *r)
{
    httpd_resp_set_type(r,"application/octet-stream");
    return httpd_resp_send(r,(const char *)font_start,font_end-font_start);
}
static esp_err_t setup_display(httpd_req_t *r,const char *token)
{
    const size_t n=r->content_len;
    const char *action=r->uri+7; // Caller matched the complete /setup/... path.
    if (!strcmp(action,"preview") || !strcmp(action,"save")) {
        // Brightness, speed, right, force and optional length-delimited UTF-8.
        // A four-byte packet changes settings without replacing the message.
        if (!type_is(r,"application/octet-stream") || n<4 || n>4+D1_RENDER_MAX_TEXT ||
            !read_exact(r,data,n,esp_timer_get_time()+5000000))
            return reject(r,"invalid_request");
    } else if (n || !type_is(r,"application/json")) return reject(r,"invalid_request");

    // A blocked read may outlive the AP or browser session.
    if (web_mode()!=WEB_SETUP || d1_ota_busy()) return reject(r,"not_ready");
    if (!d1_setup_touch(token)) return reject(r,"unauthorized");
    unsigned replaced=0;
    const char *why=d1_control_nearby(action,n?data:NULL,n,&replaced);
    if (why) return reject(r,why);
    if (!strcmp(action,"save") || !strcmp(action,"exit")) d1_setup_finish(token);
    snprintf(reply,sizeof(reply),"{\"ok\":true,\"replaced\":%u}",replaced);
    return httpd_resp_sendstr(r,reply);
}
// Use wall time only for display. Manual time is not a network trust event:
// the MQTT task still requires an independent SNTP callback on this network.
static esp_err_t phone_time(httpd_req_t *r,const char *token)
{
    if (!type_is(r,"application/json") || r->content_len!=10 ||
        !read_exact(r,data,10,esp_timer_get_time()+5000000)) return reject(r,"invalid_request");
    int64_t seconds=0;
    for (unsigned i=0;i<10;++i) {
        if (data[i]<'0' || data[i]>'9') return reject(r,"invalid_time");
        seconds=seconds*10+(data[i]-'0');
    }
    if (seconds<1735689600LL || seconds>=4102444800LL) return reject(r,"invalid_time");
    if (web_mode()!=WEB_SETUP || d1_ota_busy() || !d1_setup_touch(token))
        return reject(r,"unauthorized");
    struct timeval tv={.tv_sec=(time_t)seconds,.tv_usec=0};
    if (settimeofday(&tv,NULL)!=0) return reject(r,"time_failed");
    return httpd_resp_sendstr(r,"{\"ok\":true}");
}

// Browser requests pass the token in a header, never a URL, cookie or log.
static esp_err_t setup_api(httpd_req_t *r,bool get)
{
    const size_t n=r->content_len;
    if (!d1_setup_ready() || !ap_ok() || d1_ota_busy()) return reject(r,"not_ready");
    if (!strcmp(r->uri,"/setup/claim")) {
        // application/json prevents cross-origin simple requests. No OPTIONS
        // handler, Access-Control-Allow-Origin or JSONP endpoints are provided.
        if (get || n || !type_is(r,"application/json")) return reject(r,"invalid_request");
        char token[33]={0},message[110];
        bool issued=d1_setup_claim(token);
        if (issued)
            snprintf(message,sizeof(message),"{\"ok\":true,\"token\":\"%s\",\"auth\":2}",token);
        d1_wipe(token,sizeof(token));
        esp_err_t rc=issued?httpd_resp_sendstr(r,message):reject(r,"busy");
        d1_wipe(message,sizeof(message));
        return rc;
    }

    char auth[40]={0};
    const char *token=auth+7;
    int level=0;
    if (httpd_req_get_hdr_value_len(r,"Authorization")==39 &&
        httpd_req_get_hdr_value_str(r,"Authorization",auth,sizeof(auth))==ESP_OK &&
        !memcmp(auth,"Bearer ",7) && strlen(token)==32)
        level=d1_setup_auth(token);
    esp_err_t rc;
    if (!level) rc=reject(r,"unauthorized");
    else if (get && !strcmp(r->uri,"/setup/auth"))
        rc=httpd_resp_sendstr(r,level==2?"{\"ok\":true,\"auth\":2}":"{\"ok\":true,\"auth\":1}");
    else if (!get && !strcmp(r->uri,"/setup/cancel") && !n && type_is(r,"application/json")) {
        d1_setup_cancel(token);
        rc=httpd_resp_sendstr(r,"{\"ok\":true}");
    } else if (level!=2) rc=reject(r,"unauthorized");
    else if (!get && !strcmp(r->uri,"/setup/time")) rc=phone_time(r,token);
    else if (get && !strcmp(r->uri,"/setup/font")) rc=send_font(r);
    else if (get && !strcmp(r->uri,"/setup/play")) {
        size_t len=d1_control_play(reply,sizeof(reply));
        if (web_mode()!=WEB_SETUP || d1_setup_auth(token)!=2) rc=reject(r,"unauthorized");
        else rc=len && len<sizeof(reply)?httpd_resp_send(r,reply,len):reject(r,"busy");
    } else if (!get && (!strcmp(r->uri,"/setup/preview") || !strcmp(r->uri,"/setup/save") ||
                        !strcmp(r->uri,"/setup/restore") || !strcmp(r->uri,"/setup/exit"))) {
        rc=setup_display(r,token);
    } else if (get && !strcmp(r->uri,"/setup/list")) {
        size_t len=d1_setup_list(token,(char *)data,8193);
        rc=len && len<8193 ? httpd_resp_send(r,(const char *)data,len) : reject(r,"busy");
    } else if (!get && !strcmp(r->uri,"/setup/scan") && !n && type_is(r,"application/json")) {
        rc=d1_setup_scan(token)?httpd_resp_sendstr(r,"{\"ok\":true}"):reject(r,"busy");
    } else if (!get && !strcmp(r->uri,"/setup/submit")) {
        if (!type_is(r,"application/x-www-form-urlencoded") || !n || n>1536 ||
            !read_exact(r,data,n,esp_timer_get_time()+5000000))
            rc=reject(r,"invalid_request");
        else {
            data[n]=0;
            const char *why=d1_line_safe((const char *)data,n) && d1_setup_ready() ?
                d1_setup_submit(token,(const char *)data) : "invalid_request";
            rc=why?reject(r,why):httpd_resp_sendstr(r,"{\"ok\":true,\"trial\":true}");
        }
    } else rc=reject(r,"unknown_route");
    d1_wipe(auth,sizeof(auth));
    return rc;
}

static esp_err_t serve(httpd_req_t *r)
{
    httpd_resp_set_type(r,"application/json; charset=utf-8");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    httpd_resp_set_hdr(r,"X-Content-Type-Options","nosniff");
    const web_mode_t mode=web_mode();
    if (mode==WEB_CLOSED) return reject(r,"local_only");
    bool get=r->method==HTTP_GET;
    if (get && r->content_len) return reject(r,"unexpected_body");
    const bool setup=mode==WEB_SETUP;
    bool local=header(r,"Host","192.168.4.1",false) || header(r,"Host","192.168.4.1:80",false);
    bool first_party=header(r,"Origin","http://192.168.4.1",true);
    if (setup && get && first_party && httpd_req_get_hdr_value_len(r,"Host") &&
        !httpd_req_get_hdr_value_len(r,"Authorization") &&
        strncmp(r->uri,"/setup/",7) && strncmp(r->uri,"/api/",5) &&
        (!local || strcmp(r->uri,"/"))) {
        // Captive-network probes must be redirected to a constant local
        // destination. Never render the setup UI on the probe's origin.
        httpd_resp_set_status(r,"302 Found");
        httpd_resp_set_type(r,"text/plain; charset=utf-8");
        httpd_resp_set_hdr(r,"Location","http://192.168.4.1/");
        return httpd_resp_sendstr(r,"D1 Wi-Fi setup: http://192.168.4.1/");
    }
    if (!local || !first_party) return reject(r,"local_only");
    if (get && !strcmp(r->uri,"/")) {
        httpd_resp_set_type(r,"text/html; charset=utf-8");
        httpd_resp_set_hdr(r,"Content-Security-Policy",
            "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; img-src blob: data:; frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
        if (setup) return httpd_resp_send(r,(const char *)setup_start,setup_end-setup_start);
        return httpd_resp_send(r,(const char *)html_start,html_end-html_start);
    }
    if (setup) {
        if (strncmp(r->uri,"/setup/",7)) return reject(r,"unknown_route");
        return setup_api(r,get);
    }
    if (get && !strcmp(r->uri,"/matrix16.bin")) return send_font(r);
    if (!authorized(r)) return reject(r,"unauthorized");
    if (!strncmp(r->uri,"/setup/",7)) return reject(r,"unknown_route");
    if (get) {
        if (strcmp(r->uri,"/api/status") && strcmp(r->uri,"/api/fb") && strcmp(r->uri,"/api/power"))
            return reject(r,"unknown_route");
        char cmd[12];
        strcpy(cmd,r->uri+5);
        if (!d1_http_command(cmd,reply,sizeof(reply))) return reject(r,"busy");
        return httpd_resp_sendstr(r,reply);
    }
    if (!strcmp(r->uri,"/api/ota")) return update(r);
    if (d1_ota_busy()) return reject(r,"updating");
    size_t n=r->content_len;
    if (!n || n>8192 || !read_exact(r,data,n,esp_timer_get_time()+6000000))
        return reject(r,"invalid_length_or_timeout");
    data[n]=0;
    if (!strcmp(r->uri,"/api/cmd")) {
        if (!type_is(r,"text/plain") || n>239 || !d1_line_safe((char *)data,n)
            || !d1_http_cmd_allowed((char *)data)) return reject(r,"command_denied");
        if (!d1_http_command((char *)data,reply,sizeof(reply))) return reject(r,"busy");
        return httpd_resp_sendstr(r,reply);
    }
    if (!strcmp(r->uri,"/api/config")) {
        d1_network_config_t cfg={0};
        bool saved=n<=1536 && type_is(r,"application/x-www-form-urlencoded")
            && d1_line_safe((char *)data,n) && d1_form((char *)data,&cfg)
            && d1_store_configure(&cfg)==ESP_OK;
        d1_wipe(&cfg,sizeof(cfg));
        if (!saved) return reject(r,"invalid_config_or_busy");
        d1_ota_cancel();
        return httpd_resp_sendstr(r,"{\"ok\":true,\"cmd\":\"config\",\"data\":{\"trial\":true}}");
    }
    if (!type_is(r,"application/octet-stream")) return reject(r,"invalid_type");
    d1_scroll_params_t params={.width=48,.speed=60};
    bool scroll=!strncmp(r->uri,"/api/scroll?",12);
    if (scroll) {
        char query[96];
        if (httpd_req_get_url_query_str(r,query,sizeof(query))!=ESP_OK ||
            !d1_scroll_query(query,n,&params)) return reject(r,"invalid_scroll");
    } else if (strcmp(r->uri,"/api/frame") || n!=96) return reject(r,"invalid_frame");
    const char *err=d1_http_bitmap(data,n,&params);
    if (err) return reject(r,err);
    snprintf(reply,sizeof(reply),"{\"ok\":true,\"cmd\":\"%s\",\"data\":{\"w\":%u}}",
             scroll?"scroll":"frame",params.width);
    return httpd_resp_sendstr(r,reply);
}
static esp_err_t route(httpd_req_t *r)
{
    d1_scan_mark("httpd",true);
    esp_err_t rc=serve(r);
    d1_scan_mark("httpd",false);
    d1_wipe(data,8193);
    return rc;
}
// One uncompressed IN question per datagram. Do not forward or log names.
// Preserve ID and RD only. Drop EDNS options and use TTL zero so a phone
// switching back to its router will not keep using the local portal address.
static size_t portal_dns(uint8_t *p,size_t n,size_t capacity)
{
    if (n<17 || n>capacity || (p[2]&0xfe) || (p[3]&0x4f) ||
        p[4] || p[5]!=1 || p[6] || p[7] || p[8] || p[9]) return 0;
    size_t i=12;
    while (i<n && p[i]) {
        size_t label=p[i++];
        if (label>63 || label>n-i) return 0;
        i+=label;
    }
    if (i==12 || i-12>=255 || n-i<5 || p[i+3] || p[i+4]!=1) return 0;
    bool ipv4=p[i+1]==0 && p[i+2]==1;
    i+=5;
    // All non-A questions (including AAAA and HTTPS) get an empty response.
    p[2]=(uint8_t)(0x80|(p[2]&1));
    p[3]=0;
    p[10]=p[11]=0;
    if (!ipv4) return i;
    static const uint8_t answer[]={0xc0,12,0,1,0,1,0,0,0,0,0,4,192,168,4,1};
    if (capacity-i<sizeof(answer)) return 0;
    p[7]=1;
    memcpy(p+i,answer,sizeof(answer));
    return i+sizeof(answer);
}

// Reuse the existing AP supervisor task. Bound the per-tick work even during
// a burst of discovery traffic. No wildcard socket and no service on STA.
static int dns_tick(int fd,bool enable)
{
    if (!enable) {
        if (fd>=0) close(fd);
        return -1;
    }
    if (fd<0) {
        struct sockaddr_in local={0};
        local.sin_family=AF_INET;
        local.sin_port=htons(53);
        local.sin_addr.s_addr=htonl(0xc0a80401u);
        fd=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
        if (fd<0) return -1;
        if (bind(fd,(struct sockaddr *)&local,sizeof(local))!=0) {
            close(fd);
            return -1;
        }
    }
    uint8_t packet[512];
    for (int k=0;k<6;k++) {
        struct sockaddr_in peer={0};
        socklen_t size=sizeof(peer);
        int n=recvfrom(fd,packet,sizeof(packet),MSG_DONTWAIT,(struct sockaddr *)&peer,&size);
        if (n<0) break;
        uint32_t ip=ntohl(peer.sin_addr.s_addr);
        if (peer.sin_family!=AF_INET || ip<=0xc0a80401u || ip>=0xc0a804ffu) continue;
        size_t len=portal_dns(packet,(size_t)n,sizeof(packet));
        if (len) sendto(fd,packet,len,MSG_DONTWAIT,(struct sockaddr *)&peer,size);
    }
    return fd;
}

static void web_task(void *ctx)
{
    (void)ctx;
    httpd_handle_t server=NULL;
    int dns=-1;
    for (;;) {
        web_mode_t mode=web_mode();
        bool open=mode!=WEB_CLOSED;
        bool setup=mode==WEB_SETUP;
        dns=dns_tick(dns,setup && server!=NULL);
        if (!open || setup || !d1_power_ota_allowed()) d1_ota_cancel();
        if (open && !server && d1_network_http_active(true)) {
            httpd_config_t config=HTTPD_DEFAULT_CONFIG();
            config.core_id=0;
            config.stack_size=11008;
            config.open_fn=on_open;
            config.max_open_sockets=4;
            config.lru_purge_enable=true;
            config.recv_wait_timeout=3;
            config.send_wait_timeout=3;
            config.uri_match_fn=httpd_uri_match_wildcard;
            const httpd_uri_t get={.uri="/*",.method=HTTP_GET,.handler=route};
            const httpd_uri_t post={.uri="/*",.method=HTTP_POST,.handler=route};
            if (httpd_start(&server,&config)!=ESP_OK) {
                server=NULL;
                d1_network_http_active(false);
            } else if (httpd_register_uri_handler(server,&get)!=ESP_OK ||
                       httpd_register_uri_handler(server,&post)!=ESP_OK) {
                if (httpd_stop(server)==ESP_OK) {server=NULL;d1_network_http_active(false);}
            }
        } else if (!open && server && httpd_stop(server)==ESP_OK) {
            server=NULL;
            d1_network_http_active(false);
        }
        vTaskDelay(pdMS_TO_TICKS(setup ? 60 : 120));
    }
}
bool d1_web_init(void)
{
    data=heap_caps_malloc(8193,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    if (!data) return false;
    return xTaskCreatePinnedToCore(web_task,"d1_web",4608,NULL,4,NULL,0)==pdPASS;
}
