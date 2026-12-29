// The Wi-Fi task owns radio state. During setup the unassociated STA
// interface is used solely for scanning. Never associate with HTTP active.
// No passwords or user-provided strings are logged.
#include "d1_network.h"
#include <string.h>

static bool letter_digit(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static bool cloud_host(const char *s)
{
    static const char tail[] = ".bemfa.com";
    size_t n = strlen(s);
    if (strcmp(s, "bemfa.com") && (n <= sizeof(tail) - 1 ||
        strcmp(s + n - (sizeof(tail) - 1), tail))) return false;
    size_t label = 0;
    for (size_t i = 0; i < n; ++i) {
        if (s[i] == '.') {
            if (!label || s[i - 1] == '-') return false;
            label = 0;
        } else {
            if (!letter_digit(s[i]) && (s[i] != '-' || !label)) return false;
            if (++label > 63) return false;
        }
    }
    return true;
}

static bool printable(const char *s, int minimum)
{
    for (; *s; ++s) if ((unsigned char)*s < minimum || (unsigned char)*s > 126) return false;
    return true;
}

bool d1_network_config_valid(const d1_network_config_t *c)
{
    if (!c) return false;
#define VALID_STRING(f) (memchr(c->f, 0, sizeof(c->f)) != NULL)
    if (!VALID_STRING(ap_password) || !VALID_STRING(ssid) || !VALID_STRING(password) ||
        !VALID_STRING(topic) || !VALID_STRING(host) || !VALID_STRING(appid) ||
        !VALID_STRING(secret) || !VALID_STRING(uid)) return false;
#undef VALID_STRING
    size_t a = strlen(c->ap_password), p = strlen(c->password);
    if (a && (a < 12 || !printable(c->ap_password, 32))) return false;
    if (*c->ssid) {
        if (p < 8 || !printable(c->password, 32)) return false;
        for (const unsigned char *q = (const unsigned char *)c->ssid; *q; ++q)
            if (*q < 32 || *q == 127) return false;
        if (p == 64) {
            for (const char *q = c->password; *q; ++q)
                if (!((*q >= '0' && *q <= '9') || (*q >= 'A' && *q <= 'F') ||
                      (*q >= 'a' && *q <= 'f'))) return false;
        }
    } else if (p) return false;
    if (!*c->topic && !*c->host && !*c->appid && !*c->secret && !*c->uid) return true;
    if (!*c->ssid || !*c->topic || !cloud_host(c->host)) return false;
    if (*c->uid) {
        if (*c->appid || *c->secret || strlen(c->uid)!=32) return false;
        if (strspn(c->uid,"0123456789abcdefABCDEF")!=32) return false;
    } else if (!*c->appid || !*c->secret || !printable(c->appid,33) || !printable(c->secret,33))
        return false;
    for (const char *q = c->topic; *q; ++q) if (!letter_digit(*q)) return false;
    return true;
}

typedef struct {
    bool raw, pressed, held;
    int64_t changed, began, down;
} d1_key_t;
typedef enum { NO_KEY, SHORT_KEY, LONG_KEY, MAILBOX_KEY } key_event_t;
static bool mailbox_window(int64_t ms) { return ms >= 1500 && ms < 4000; }
static key_event_t sample_key(d1_key_t *key, bool low, int64_t t)
{
    if (key->raw != low) {
        key->raw = low;
        key->changed = t;
    }
    if (key->pressed != low && t - key->changed >= 30) {
        key->pressed = low;
        if (!low) {
            int64_t ms = key->changed - key->began;
            if (key->held) return NO_KEY;
            if (mailbox_window(ms)) return MAILBOX_KEY;
            return ms < 600 ? SHORT_KEY : NO_KEY;
        }
        key->held = false;
        key->began = key->changed;
        key->down = t;
    }
    if (low && key->pressed && !key->held && t - key->down >= 5000) {
        key->held = true;
        return LONG_KEY;
    }
    return NO_KEY;
}

static bool led_on(const d1_network_status_t *s, int64_t t)
{
    if (!s->allowed || !strcmp(s->mode, "off")) return false;
    if (!strcmp(s->mode, "ap")) return t % 1000 < 500;
    if (!s->connected && (s->trial || !s->reconnects)) return t % 250 < 125;
    if (!s->topic[0] && !s->cloud_trial) return false;
    return (s->subscribed && !s->cloud_trial) || t % 2000 < 100 ||
           (t % 2000 >= 200 && t % 2000 < 300);
}

#include <stdio.h>
#include <time.h>
#include "sdkconfig.h"
#include "board_pins.h"
#include "d1_cloud.h"
#include "d1_power.h"
#include "d1_setup.h"
#include "d1_store.h"
#include "d1_control.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if CONFIG_LWIP_IP_FORWARD
#error "D1 local management must not forward IP packets"
#endif

enum { AP_MS = 300000, TRIAL_MS = 30000, CLOUD_MS = 60000, RESPONSE_MS = 1000, HTTP_WAIT_MS = 5000 };
typedef enum { OFF, AP, STA } mode_t_d1;
typedef enum { NONE, ENTER_AP, LEGACY_AP, EXIT_AP, RADIO_OFF, CONFIGURE, PHONE } command_t;

// Only small snapshots cross task boundaries. No IDF networking or callbacks in locks.
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static struct {
    d1_network_status_t status;
    d1_network_config_t candidate;
    bool ready, paired, temporary, http, busy, got_ip, lost, paused, radio_reserved;
    int64_t synchronized;
    command_t request;
    const char *last_trial, *trial_reason;
    unsigned disconnect_reason;
} shared = {.status = {.mode = "off", .reason = "inactive", .cloud = "off", .cloud_result = "none"}};

static struct {
    d1_network_config_t active, trial, pending;
    d1_network_text_fn receive;
    bool temporary, phone;
    int64_t cloud_end;
    char legacy_name[33];
    d1_network_save_fn save;
    d1_network_status_t status;
    esp_netif_t *sta;
    bool driver, radio, shutting_down, clock, online, from_ap;
    mode_t_d1 mode;
    int64_t ap_end, submit_at, trial_end, next_try, link_end, http_end, next_clock;
    unsigned backoff;
    int64_t radio_check;
    const char *ap_reason, *last_link_error;
    d1_key_t key;
} net;

static int64_t millis(void)
{
    return esp_timer_get_time() / 1000;
}

static void erase(void *p, size_t n)
{
    volatile unsigned char *b = p;
    while (n--) *b++ = 0;
}

static void link_event(void *arg, esp_event_base_t base, int32_t event, void *data)
{
    (void)arg;
    if (base==WIFI_EVENT && event==WIFI_EVENT_AP_STADISCONNECTED) {
        d1_setup_disconnected();
        return;
    }
    bool up = base == IP_EVENT && event == IP_EVENT_STA_GOT_IP;
    portENTER_CRITICAL(&lock);
    shared.got_ip = up;
    shared.lost = !up;
    if (base==WIFI_EVENT && event==WIFI_EVENT_STA_DISCONNECTED && data)
        shared.disconnect_reason=((wifi_event_sta_disconnected_t *)data)->reason;
    portEXIT_CRITICAL(&lock);
}

static void sync_event(struct timeval *tv)
{
    if (!tv || tv->tv_sec < 1735689600) return;
    int64_t now = millis();
    portENTER_CRITICAL(&lock);
    shared.synchronized = now;
    portEXIT_CRITICAL(&lock);
}

void d1_network_get_status(d1_network_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&lock);
    *out = shared.status;
    out->last_trial = shared.last_trial ? shared.last_trial : "none";
    out->trial_reason = shared.trial_reason ? shared.trial_reason : "none";
    bool ready = shared.ready, paused = shared.paused;
    portEXIT_CRITICAL(&lock);
    d1_cloud_status(out);
    if (!ready || paused || !d1_power_wifi_allowed()) {
        out->allowed = out->connected = out->subscribed = out->time_synced = false;
        out->mode = out->cloud = "off";
        out->ip[0] = 0;
        out->clients = 0;
        if (paused) out->reason = "pairing_reboot";
        else if (ready) out->reason = "power";
    } else if (out->connected && (out->topic[0] || out->cloud_trial) && !out->time_synced)
        out->cloud = "waiting_time";
}

bool d1_network_pause_for_pairing(void)
{
    portENTER_CRITICAL(&lock);
    bool ok = !shared.busy && !shared.status.trial && !shared.http && !shared.radio_reserved &&
              shared.request == NONE && !strcmp(shared.status.mode, "off");
    if (ok) shared.paused = true;
    portEXIT_CRITICAL(&lock);
    return ok;
}

bool d1_network_http_active(bool active)
{
    if (active && !d1_power_wifi_allowed()) return false;
    portENTER_CRITICAL(&lock);
    bool ok = !active || (shared.ready && !shared.paused && shared.status.allowed &&
                          !strcmp(shared.status.mode, "ap") && !shared.http);
    if (ok) shared.http = active;
    portEXIT_CRITICAL(&lock);
    return ok;
}

static esp_err_t queue(command_t cmd, const d1_network_config_t *cfg)
{
    if (cmd != RADIO_OFF && cmd != EXIT_AP && !d1_power_wifi_allowed()) return ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&lock);
    bool ok = shared.ready && !shared.paused && shared.request == NONE &&
        (!shared.busy || cmd == EXIT_AP) &&
        cmd != ENTER_AP && // A serial or web command cannot open the public setup hotspot.
        (cmd != LEGACY_AP || (shared.paired && !shared.temporary && strcmp(shared.status.mode,"ap"))) &&
        (cmd != PHONE || (shared.temporary && !strcmp(shared.status.mode, "ap"))) &&
        (cmd != CONFIGURE || !shared.temporary);
    if (ok) {
        if (cfg) shared.candidate = *cfg;
        shared.request = cmd;
        if (cmd==CONFIGURE || cmd==PHONE) {
            shared.last_trial="pending";
            shared.trial_reason=NULL;
        }
    }
    portEXIT_CRITICAL(&lock);
    return ok ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t d1_network_configure(const d1_network_config_t *cfg)
{
    if (!d1_network_config_valid(cfg) || !*cfg->ap_password || *cfg->uid) return ESP_ERR_INVALID_ARG;
    return queue(CONFIGURE, cfg);
}
bool d1_network_use_saved_wifi(d1_network_config_t *cfg)
{
    if (!cfg || *cfg->ssid || *cfg->password || !*cfg->uid) return false;
    // active is immutable while the setup AP is published. stop_radio publishes
    // OFF under the same lock before a trial can replace any saved field.
    portENTER_CRITICAL(&lock);
    bool ok = shared.ready && shared.temporary && !shared.paused && !shared.busy &&
              !strcmp(shared.status.mode,"ap") && shared.status.has_wifi;
    if (ok) {
        memcpy(cfg->ssid,net.active.ssid,sizeof(cfg->ssid));
        memcpy(cfg->password,net.active.password,sizeof(cfg->password));
    }
    portEXIT_CRITICAL(&lock);
    return ok;
}
// The setup page supplies router credentials and optionally a new cloud account.
// An empty topic is a request to keep the verified binding.
esp_err_t d1_network_configure_phone(const d1_network_config_t *cfg)
{
    if (!d1_network_config_valid(cfg) || !*cfg->ssid || *cfg->ap_password)
        return ESP_ERR_INVALID_ARG;
    return queue(PHONE,cfg);
}
// USB-only profiles have no AP password. Never enable an open AP.
esp_err_t d1_network_configure_usb(const d1_network_config_t *cfg)
{
    if (!d1_network_config_valid(cfg) || !*cfg->ssid) return ESP_ERR_INVALID_ARG;
    return queue(CONFIGURE,cfg);
}
esp_err_t d1_network_off(void) { return queue(RADIO_OFF, NULL); }
esp_err_t d1_network_enter_ap(void) { return queue(LEGACY_AP, NULL); }
esp_err_t d1_network_exit_ap(void) { return queue(EXIT_AP, NULL); }

static void publish(void)
{
    portENTER_CRITICAL(&lock);
    net.status.has_wifi = *net.active.ssid != 0;
    shared.status = net.status;
    shared.paired = *net.active.ap_password != 0;
    shared.temporary = net.temporary;
    shared.busy = net.status.trial || net.status.cloud_trial;
    portEXIT_CRITICAL(&lock);
}

static void cloud_enable(bool on)
{
    if (net.online != on) {
        net.online = on;
        d1_cloud_set(on ? (net.status.cloud_trial ? &net.pending : &net.active) : NULL);
    }
}

// A new account cannot replace the saved message until its subscription
// and NVS commit both succeed. Never call application code in a critical section.
static const char *verified_receive(const uint8_t *message, size_t length)
{
    portENTER_CRITICAL(&lock);
    bool pending = shared.status.cloud_trial;
    portEXIT_CRITICAL(&lock);
    return pending ? "local_busy" : net.receive(message, length);
}

static void copy_binding(d1_network_config_t *dst, const d1_network_config_t *src)
{
    memcpy(dst->host, src->host, sizeof(dst->host));
    memcpy(dst->topic, src->topic, sizeof(dst->topic));
    memcpy(dst->uid, src->uid, sizeof(dst->uid));
    memcpy(dst->appid, src->appid, sizeof(dst->appid));
    memcpy(dst->secret, src->secret, sizeof(dst->secret));
}

static bool binding_changed(void)
{
    return *net.trial.topic && (strcmp(net.trial.host,net.active.host) ||
        strcmp(net.trial.topic,net.active.topic) || strcmp(net.trial.uid,net.active.uid) ||
        strcmp(net.trial.appid,net.active.appid) || strcmp(net.trial.secret,net.active.secret));
}

static void set_active(const d1_network_config_t *cfg)
{
    net.active = *cfg;
    memcpy(net.status.topic, cfg->topic, sizeof(net.status.topic));
    memcpy(net.status.host, cfg->host, sizeof(net.status.host));
}

// NULL means a fresh SUBACK. Retain the failure even after the old connection
// is restored or a setup AP stops the radio. Never persist diagnostic strings.
static void finish_cloud(const char *error)
{
    if (!net.status.cloud_trial) return;
    if (!error && !d1_power_wifi_allowed()) error = "power";
    if (!error && net.save(&net.pending)!=ESP_OK) error = "save_failed";
    if (!error) set_active(&net.pending);
    else {
        cloud_enable(false);
        d1_store_cancel_phone();
    }
    net.status.binding_error = error;
    net.status.cloud_result = error ? "failed" : "saved";
    net.status.cloud_trial = false;
    erase(&net.pending, sizeof(net.pending));
}

static void close_setup(void)
{
    if (!net.temporary) return;
    d1_setup_close();
    net.temporary = false;
    memcpy(net.status.ap_ssid, net.legacy_name, sizeof(net.status.ap_ssid));
}

static bool stop_radio(void)
{
    bool setup_ap = net.mode == AP && net.temporary;
    net.mode = OFF;
    net.status.mode = "off";
    net.status.connected = net.status.time_synced = false;
    net.status.clients = net.status.channel = 0;
    net.status.rssi = 0;
    net.status.ip_ms = 0;
    net.status.ps_none = false;
    net.radio_check = 0;
    net.status.ip[0] = 0;
    net.link_end = 0;
    cloud_enable(false);
    finish_cloud(!net.status.allowed ? "power" : "interrupted");
    publish(); // close HTTP admission before changing any radio interfaces
    if (setup_ap) d1_setup_radio(false);
    if (net.radio) {
        esp_err_t rc = esp_wifi_stop();
        if (rc != ESP_OK && rc != ESP_ERR_WIFI_NOT_STARTED) {
            net.shutting_down = true;
            net.status.reason = "stop_failed";
            return false;
        }
        net.radio = false;
    }
    net.shutting_down = false;
    if (net.clock) {
        esp_netif_sntp_deinit();
        net.clock = false;
    }
    portENTER_CRITICAL(&lock);
    shared.radio_reserved = false;
    shared.synchronized = 0;
    shared.got_ip = shared.lost = false;
    shared.disconnect_reason=0;
    portEXIT_CRITICAL(&lock);
    net.next_clock = 0;
    return true;
}

// Never increase the RF power limit. Avoid waiting for a DTIM on a
// well-powered station. AP and limited supplies retain modem sleep.
static void radio_policy(bool station)
{
    d1_power_status_t p;
    d1_power_get_status(&p);
    bool fast = station && p.wifi_allowed && p.cc_ma >= 1500;
    if (esp_wifi_set_ps(fast ? WIFI_PS_NONE : WIFI_PS_MIN_MODEM) == ESP_OK)
        net.status.ps_none = fast;
}

static bool start_radio(mode_t_d1 mode, const d1_network_config_t *cfg)
{
    // The pairing check and reservation must be atomic with USB requests.
    // stop_radio releases only after confirmed Wi-Fi shutdown.
    portENTER_CRITICAL(&lock);
    bool reserved = !shared.paused && !shared.http;
    if (reserved) shared.radio_reserved = true;
    portEXIT_CRITICAL(&lock);
    if (!reserved) return false;
    if (!net.driver) {
        // A board with no router may have already started its offline screen.
        // Keep the screen restart gate closed around first RF calibration.
        net.status.first_radio = true;
        publish();
        if (!d1_control_prepare_radio() || !d1_power_wifi_allowed()) return false;
        wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
        init.nvs_enable = 0;
        if (esp_wifi_init(&init) != ESP_OK) return false;
        net.driver = true;
    }
    bool ap = mode == AP, temporary = ap && net.temporary;
    if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
        esp_wifi_set_mode(temporary ? WIFI_MODE_APSTA : ap ? WIFI_MODE_AP : WIFI_MODE_STA) != ESP_OK)
        return false;
    wifi_config_t w = {0};
    if (ap) {
        if (temporary) {
            // APSTA is needed to scan. Remove any prior network from driver
            // RAM first. Neither esp_wifi_connect nor IP forwarding is used.
            if (esp_wifi_set_config(WIFI_IF_STA, &w) != ESP_OK) return false;
            memset(&w, 0, sizeof(w)); // wifi_config_t is a union on the device
            if (!d1_setup_ap(net.status.ap_ssid, (char *)w.ap.password) ||
                w.ap.password[0] || strncmp(net.status.ap_ssid,"D1-",3) ||
                !net.status.ap_ssid[0] || strlen(net.status.ap_ssid) > sizeof(w.ap.ssid)) {
                erase(&w, sizeof(w));
                return false;
            }
        } else {
            if (!*cfg->ap_password) return false;
            memcpy(w.ap.password, cfg->ap_password, strlen(cfg->ap_password));
        }
        w.ap.ssid_len = (uint8_t)strlen(net.status.ap_ssid);
        memcpy(w.ap.ssid, net.status.ap_ssid, w.ap.ssid_len);
        w.ap.max_connection = temporary ? 1 : 4;
        w.ap.authmode = temporary ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
        w.ap.channel = 1;
    } else {
        memcpy(w.sta.ssid, cfg->ssid, strlen(cfg->ssid));
        memcpy(w.sta.password, cfg->password, strlen(cfg->password));
        // Select the strongest eligible AP, not the first matching channel.
        w.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        w.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
        w.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        w.sta.pmf_cfg.capable = true;
    }
    esp_err_t rc = esp_wifi_set_config(ap ? WIFI_IF_AP : WIFI_IF_STA, &w);
    erase(&w, sizeof(w));
    if (rc != ESP_OK || !d1_power_wifi_allowed()) return false;
    portENTER_CRITICAL(&lock);
    shared.got_ip = shared.lost = false;
    portEXIT_CRITICAL(&lock);
    net.radio = true;
    if (esp_wifi_start() != ESP_OK || !d1_power_wifi_allowed()) return false;
    radio_policy(!ap);
#ifdef ESP_PLATFORM
    // Full signal-ranked survey, shorter dwell on first association. The
    // driver defaults are restored for AP and recovery after a missed scan.
    wifi_scan_default_params_t survey = WIFI_SCAN_PARAMS_DEFAULT_CONFIG();
    if (!ap && !net.status.reconnects) {
        survey.scan_time.active.max = 50;
        survey.scan_time.passive = 150;
    }
    if (mode == STA || temporary) (void)esp_wifi_set_scan_parameters(&survey);
#endif
    if (!ap && esp_wifi_connect() != ESP_OK) return false;
    net.mode = mode;
    net.status.mode = ap ? "ap" : "sta";
    net.status.reason = ap ? net.ap_reason : "connecting";
    if (ap) {
        if (temporary) d1_setup_radio(true);
        strcpy(net.status.ip, "192.168.4.1");
        net.status.channel = 1;
    } else net.link_end = millis() + TRIAL_MS;
    return true;
}

static void retry(int64_t t, const char *why)
{
    net.status.reason = why;
    finish_cloud(why);
    stop_radio();
    ++net.status.reconnects;
    net.next_try = t + net.backoff * 1000 + esp_random() % 400;
    net.backoff = net.backoff >= 32 ? 60 : net.backoff * 2;
}

static void finish_trial(bool saved, int64_t t, const char *why)
{
    portENTER_CRITICAL(&lock);
    shared.last_trial=saved ? "saved" : "failed";
    shared.trial_reason=!strcmp(why,"trial_failed") && net.last_link_error ? net.last_link_error : why;
    portEXIT_CRITICAL(&lock);
    if (saved) {
        set_active(&net.trial);
        if (!net.phone) net.status.binding_error = NULL;
        close_setup();
    } else if (net.from_ap) {
        net.ap_end = t + AP_MS;
        net.ap_reason = why;
    }
    net.status.reason = why;
    net.status.trial = false;
    if (!saved && net.phone) d1_store_cancel_phone();
    net.phone = net.from_ap = false;
    net.submit_at = net.trial_end = net.next_try = 0;
    net.backoff = 1;
    erase(&net.trial, sizeof(net.trial));
}

static void station(int64_t t)
{
    portENTER_CRITICAL(&lock);
    bool fresh = shared.got_ip, lost = shared.lost;
    unsigned code=shared.disconnect_reason;
    int64_t synced = shared.synchronized;
    portEXIT_CRITICAL(&lock);
    if (lost || (!net.status.connected && t >= net.link_end)) {
        if (net.status.trial)
            net.last_link_error=!lost ? "dhcp_timeout" :
                code==WIFI_REASON_NO_AP_FOUND ? "no_ap" :
                (code==WIFI_REASON_AUTH_FAIL || code==WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                 code==WIFI_REASON_HANDSHAKE_TIMEOUT) ? "wifi_auth" : "link_lost";
        retry(t, lost ? "link_lost" : "dhcp_timeout");
        return;
    }
    if (!fresh) return;
    if (!net.status.connected) {
        esp_netif_ip_info_t info;
        wifi_ap_record_t router;
        const char *ssid = net.status.trial ? net.trial.ssid : net.active.ssid;
        if (!esp_netif_is_netif_up(net.sta) || esp_netif_get_ip_info(net.sta, &info) != ESP_OK ||
            !info.ip.addr || esp_wifi_sta_get_ap_info(&router) != ESP_OK ||
            strncmp((const char *)router.ssid, ssid, sizeof(router.ssid))) return;
        if (net.status.trial) {
            // Persist verified Wi-Fi first, preserving the last known binding.
            // Only expose the candidate to MQTT after this commit succeeds.
            bool binding = net.phone && binding_changed();
            if (binding) net.pending = net.trial;
            if (net.phone) copy_binding(&net.trial, &net.active);
            if (!d1_power_wifi_allowed() || millis() >= net.trial_end || net.save(&net.trial) != ESP_OK) {
                erase(&net.pending, sizeof(net.pending));
                stop_radio();
                finish_trial(false, t, "save_failed");
                return;
            }
            finish_trial(true, t, "saved");
            if (binding) {
                net.status.cloud_trial = true;
                net.status.cloud_result = "pending";
                net.cloud_end = millis() + CLOUD_MS;
                publish();
            }
        }
        snprintf(net.status.ip, sizeof(net.status.ip), IPSTR, IP2STR(&info.ip));
        net.status.connected = true;
        net.status.channel = router.primary;
        net.status.rssi = router.rssi;
        net.status.ip_ms = (unsigned)t;
        net.radio_check = t + 1000;
        net.status.reason = "connected";
        net.backoff = 1;
    }
    if (t >= net.radio_check) {
        net.radio_check = t + 1000;
        wifi_ap_record_t current;
        if (esp_wifi_sta_get_ap_info(&current) == ESP_OK) {
            net.status.channel = current.primary;
            net.status.rssi = current.rssi;
        } else net.status.rssi = 0;
        d1_power_status_t p;
        d1_power_get_status(&p);
        if ((p.wifi_allowed && p.cc_ma >= 1500) != net.status.ps_none) radio_policy(true);
    }
    if (net.status.cloud_trial) {
        d1_network_status_t state = {0};
        d1_cloud_status(&state);
        if (!strcmp(state.cloud,"not_authorized") ||
            !strcmp(state.cloud,"credentials_refused") || !strcmp(state.cloud,"client_id_refused") ||
            !strcmp(state.cloud,"subscribe_failed")) finish_cloud(state.cloud);
        else if (t >= net.cloud_end) {
            finish_cloud(!net.status.time_synced ? "time_timeout" :
                         state.connect_error ? state.connect_error : "bind_timeout");
        } else if (state.subscribed) finish_cloud(NULL);
    }
    // Clock mode also needs SNTP on Wi-Fi-only profiles.
    if (!net.clock && t >= net.next_clock) {
        esp_sntp_config_t s = ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
        s.wait_for_sync = false;
        s.sync_cb = sync_event;
        net.clock = esp_netif_sntp_init(&s) == ESP_OK;
        net.next_clock = t + 10000;
    }
    net.status.time_synced = net.clock && synced > 0 && t >= synced &&
                             t - synced <= 86400000 && time(NULL) >= 1735689600;
    cloud_enable((*net.active.topic || net.status.cloud_trial) &&
                 net.status.time_synced && d1_power_wifi_allowed());
}

// On this board a first RF calibration or WPA association can preempt the
// USB and I2C monitors. Only hold a *wired* candidate while everything is off.
// No extension of the 30 s deadline, no power override, no flash writes.
static bool recover_usb_samples(void)
{
    if (net.radio || net.shutting_down || !net.status.trial || net.from_ap) return false;
    d1_power_status_t p;
    for (unsigned i=0;i<=40 && millis()<net.trial_end;i++) {
        d1_power_get_status(&p);
        if (strcmp(p.power_state,"off") || p.fault_count || p.fault_latched || p.pwr_pg!=1 ||
            p.arm_fb!=0 || p.led_in_en || p.led_pwr_en || p.display_arm) return false;
        if (p.wifi_allowed) return p.usb_state==D1_USB_ACTIVE;
        if ((p.usb_state!=D1_USB_ACTIVE && p.usb_state!=D1_USB_UNKNOWN) || !p.reason ||
            (strcmp(p.reason,"ina_invalid") && strcmp(p.reason,"cc_unknown") &&
             strcmp(p.reason,"cc_invalid") && strcmp(p.reason,"usb_unknown"))) return false;
        if (i==0) ++net.status.radio_waits;
        if (i<40) vTaskDelay(pdMS_TO_TICKS(5));
    }
    return false;
}

static void step(int64_t t)
{
    net.status.allowed = d1_power_wifi_allowed();
    portENTER_CRITICAL(&lock);
    bool paused = shared.paused;
    command_t cmd = shared.request;
    shared.request = NONE;
    if (cmd == CONFIGURE || cmd == PHONE) {
        shared.busy = true;
        net.phone = cmd == PHONE;
        net.trial = shared.candidate;
        erase(&shared.candidate, sizeof(shared.candidate));
    }
    portEXIT_CRITICAL(&lock);

    if (cmd==RADIO_OFF || paused) {
        net.status.first_radio=false;
        if (!paused) {
            portENTER_CRITICAL(&lock);
            shared.paused=true;
            portEXIT_CRITICAL(&lock);
        }
        if (net.radio || net.clock || net.shutting_down) stop_radio();
        close_setup();
        net.status.allowed = false;
        net.status.mode = "off";
        net.status.reason = "pairing_reboot";
        return;
    }
    key_event_t key = sample_key(&net.key, gpio_get_level(D1_GPIO_NET_KEY_N) == 0, t);
    net.status.hold_pct = !net.key.pressed ? 0 : net.key.held ? 100 :
                          (unsigned)((t - net.key.down) / 50);
    if (net.status.hold_pct > 100) net.status.hold_pct = 100;
    // Use the same raw edge times as sample_key, including release debounce.
    net.status.mailbox_window = net.key.pressed && !net.key.held &&
        mailbox_window((net.key.raw ? t : net.key.changed) - net.key.began);
    if (key == MAILBOX_KEY && cmd == NONE && net.status.allowed && net.mode != AP &&
        !net.temporary && !net.status.trial && !net.status.cloud_trial)
        ++net.status.mailbox_seq;
    if (key == SHORT_KEY) {
        if (net.mode != AP) ++net.status.short_seq;
        else if (cmd==NONE && net.temporary && !net.status.trial) cmd=EXIT_AP;
    }
    if (key == LONG_KEY && cmd == NONE) {
        if (net.temporary || net.mode == AP || net.status.trial || net.status.cloud_trial)
            cmd = EXIT_AP;
        else cmd = ENTER_AP;
    }

    if (!net.status.allowed) {
        if (net.status.trial && !net.from_ap && cmd==NONE && net.trial_end>t &&
            stop_radio() && recover_usb_samples()) {
            net.status.reason="pending";
            net.next_try=millis()+150;
            return;
        }
        if (net.status.trial || cmd == CONFIGURE || cmd == PHONE) finish_trial(false, t, "power");
        net.ap_end = net.http_end = net.next_try = 0;
        net.status.reason = "power";
        net.status.mode = "off"; // includes an interrupted STA retry delay
        if (net.radio || net.clock || net.shutting_down) stop_radio();
        close_setup();
        return;
    }
    if (cmd == NONE && net.temporary && !net.status.trial && d1_setup_expired())
        cmd = EXIT_AP;
    if (cmd == EXIT_AP) {
        if (net.mode == AP || net.status.trial) stop_radio();
        if (net.status.trial) finish_trial(false, t, "cancelled");
        finish_cloud("interrupted");
        close_setup();
        net.ap_end = net.next_try = 0;
        net.backoff = 1;
    } else if (cmd == ENTER_AP || cmd == LEGACY_AP) {
        if (cmd == ENTER_AP) {
            d1_network_status_t previous = {0};
            d1_network_get_status(&previous);
            if (!d1_setup_open()) {
                net.status.reason = "setup_failed";
                return;
            }
            net.status.before_ap = previous.cloud;
            net.temporary = true;
        }
        net.ap_end = t + AP_MS;
        net.ap_reason = "provisioning";
        net.next_try = 0;
        net.backoff = 1;
    } else if (cmd == CONFIGURE || cmd == PHONE) {
        net.last_link_error = NULL;
        net.from_ap = net.mode == AP;
        if (net.phone) {
            if (!net.from_ap || !net.temporary || !d1_setup_active() || d1_setup_expired()) {
                finish_trial(false, t, "cancelled");
                return;
            }
            memcpy(net.trial.ap_password, net.active.ap_password, sizeof(net.trial.ap_password));
        }
        net.status.trial = true;
        net.status.cloud_result = "none";
        net.submit_at = t + (net.from_ap ? RESPONSE_MS : 0);
        net.status.reason = "pending";
    }
    if (net.shutting_down && !stop_radio()) return;
    if (net.status.trial && !net.trial_end) {
        if (t < net.submit_at) return; // let AP HTTP return the asynchronous response
        net.ap_end = net.next_try = 0;
        net.backoff = 1;
        if (net.radio && !stop_radio()) return;
        if (!*net.trial.ssid) {
            bool ok = net.save(&net.trial) == ESP_OK;
            finish_trial(ok, t, ok ? "saved" : "save_failed");
            return;
        }
        net.trial_end = t + TRIAL_MS;
    }
    if (net.status.trial && t >= net.trial_end) {
        finish_trial(false, t, "trial_failed");
        if (!stop_radio()) return;
    }

    const d1_network_config_t *cfg = net.status.trial ? &net.trial : &net.active;
    bool use_ap = net.temporary ? !net.status.trial : t < net.ap_end;
    if (net.temporary && use_ap && net.mode != AP && d1_setup_expired()) {
        close_setup();
        net.ap_end = 0;
        use_ap = false;
    }
    mode_t_d1 target = use_ap ? AP : (*cfg->ssid ? STA : OFF);
    if (net.mode != OFF && target != net.mode && !stop_radio()) return;
    if (target == OFF) {
        net.status.first_radio=false;
        net.status.mode = "off";
        net.status.reason = *cfg->ap_password ? "standby" : "unpaired";
        return;
    }
    if (net.mode == OFF) {
        // stop_radio has already published OFF under the same lock guarding
        // http_active(true). A failed or stuck HTTP stop must never expose STA.
        portENTER_CRITICAL(&lock);
        bool http = shared.http;
        portEXIT_CRITICAL(&lock);
        if (http) {
            if (!net.http_end) net.http_end = t + HTTP_WAIT_MS;
            if (t >= net.http_end) {
                if (net.status.trial) finish_trial(false, t, "http_busy");
                net.status.reason = "http_busy";
            } else net.status.reason = "closing_http";
            return;
        }
        net.http_end = 0;
        if (t < net.next_try) {
            // Report STA intent through backoff so the green light keeps blinking.
            if (target == STA) net.status.mode = "sta";
            return;
        }
        // Keep cold-start LED permission pending until the first potentially
        // blocking radio initialization has finished, even on a charger.
        bool started=start_radio(target,cfg);
        net.status.first_radio=false;
        if (!started) {
            if (net.status.trial) net.last_link_error="radio_start";
            retry(t, "wifi_start_failed");
            if (!d1_power_wifi_allowed() && net.status.trial && !net.from_ap &&
                !recover_usb_samples()) finish_trial(false,millis(),"power");
            return;
        }
    }
    if (net.mode == AP) {
        if (net.temporary) d1_setup_tick();
        static int64_t update;
        if (t >= update) {
            wifi_sta_list_t clients;
            if (esp_wifi_ap_get_sta_list(&clients) == ESP_OK) net.status.clients = clients.num;
            update = t + 500;
        }
    } else station(t);
}

static void wifi_task(void *arg)
{
    (void)arg;
    for (;;) {
        int64_t t = millis();
        step(t);
        publish();
        d1_network_status_t s;
        d1_network_get_status(&s);
        d1_power_status_t p;
        d1_power_get_status(&p);
        bool fault_flash = t % 2000 < 500 && t % 200 < 100;
        gpio_set_level(D1_GPIO_NET_LED, p.fault_latched ? fault_flash : led_on(&s, t));
        vTaskDelay(pdMS_TO_TICKS(20) + 1);
    }
}

static esp_err_t interfaces(void)
{
    // Use the non-aborting form of the default AP/STA helpers so a resource
    // failure can leave USB diagnosis running.
    esp_netif_config_t sta = ESP_NETIF_DEFAULT_WIFI_STA();
    esp_netif_config_t ap = ESP_NETIF_DEFAULT_WIFI_AP();
    net.sta = esp_netif_new(&sta);
    esp_netif_t *local = esp_netif_new(&ap);
    if (!net.sta || !local) return ESP_ERR_NO_MEM;
    esp_err_t rc = esp_netif_attach_wifi_station(net.sta);
    if (rc == ESP_OK) rc = esp_wifi_set_default_wifi_sta_handlers();
    if (rc == ESP_OK) rc = esp_netif_attach_wifi_ap(local);
    if (rc == ESP_OK) rc = esp_wifi_set_default_wifi_ap_handlers();
    if (rc == ESP_OK)
        rc = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, link_event, NULL);
    if (rc == ESP_OK)
        rc = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED, link_event, NULL);
    if (rc == ESP_OK)
        rc = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, link_event, NULL);
    if (rc == ESP_OK)
        rc = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, link_event, NULL);
    return rc;
}

esp_err_t d1_network_init(const d1_network_config_t *cfg, d1_network_text_fn accept,
                          d1_network_save_fn save)
{
    if (!d1_network_config_valid(cfg) || !accept || !save) return ESP_ERR_INVALID_ARG;
    if (net.save) return ESP_ERR_INVALID_STATE;
    net.save = save;
    net.receive = accept;
    net.status = shared.status;
    net.status.reason = "standby";
    set_active(cfg);
    net.backoff = 1;
    net.status.first_radio=*cfg->ssid!=0;

    esp_log_level_set("wifi", ESP_LOG_NONE);
    esp_log_level_set("wifi_init", ESP_LOG_NONE);
    esp_log_level_set("wifi_prov", ESP_LOG_NONE);
    uint8_t mac[6];
    esp_err_t rc = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    if (rc != ESP_OK) return rc;
    snprintf(net.status.ap_ssid, sizeof(net.status.ap_ssid), "LED-Demo-%02X%02X", mac[4], mac[5]);
    memcpy(net.legacy_name, net.status.ap_ssid, sizeof(net.legacy_name));
    gpio_config_t led = {.pin_bit_mask = 1ULL << D1_GPIO_NET_LED, .mode = GPIO_MODE_OUTPUT};
    gpio_config_t key = {.pin_bit_mask = 1ULL << D1_GPIO_NET_KEY_N, .mode = GPIO_MODE_INPUT};
    if ((rc = gpio_config(&led)) != ESP_OK || (rc = gpio_set_level(D1_GPIO_NET_LED, 0)) != ESP_OK ||
        (rc = gpio_config(&key)) != ESP_OK) return rc;
    if ((rc = esp_netif_init()) != ESP_OK) return rc;
    rc = esp_event_loop_create_default();
    if (rc != ESP_OK && rc != ESP_ERR_INVALID_STATE) return rc;
    if ((rc = interfaces()) != ESP_OK) return rc;
    if ((rc = d1_cloud_init(verified_receive)) != ESP_OK) return rc;
    publish();
    if (xTaskCreatePinnedToCore(wifi_task, "d1_wifi", 8192, NULL, 7, NULL, 0) != pdPASS)
        return ESP_ERR_NO_MEM;
    portENTER_CRITICAL(&lock);
    shared.ready = true;
    portEXIT_CRITICAL(&lock);
    return ESP_OK;
}
