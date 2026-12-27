// One exact-topic, read-only MQTT 3.1.1 session over verified TLS.
// The small codec below has no socket, heap, GPIO or system-clock dependency.
#include "d1_cloud.h"
#include "d1_render.h"
#include <string.h>

enum { MQTT_PORT = 9503, MAX_RX = 4096, KEEP_ALIVE = 45, CLIENT_LEN = 14 };
typedef struct {
    char host[97], topic[65], appid[65], secret[97], uid[33];
} link_t;

static void wipe(void *p, size_t n)
{
    volatile unsigned char *b = p;
    while (n--) *b++ = 0;
}

static uint8_t *mqtt_string(uint8_t *p, const char *s)
{
    size_t n = strlen(s);
    *p++ = (uint8_t)(n >> 8);
    *p++ = (uint8_t)n;
    memcpy(p, s, n);
    return p + n;
}

// 3 byte fixed header + 10 byte variable header + (2+14) + (2+64) + (2+96).
// Account UID mode needs just 2+10+(2+32) bytes. Both use a clean session.
enum { TX_CAPACITY = 3 + 10 + 2 + CLIENT_LEN + 2 + 64 + 2 + 96 };
static size_t mqtt_connect(uint8_t out[TX_CAPACITY], const link_t *cfg, const char *id)
{
    bool by_uid = cfg->uid[0] != 0;
    const uint8_t header[] = {0, 4, 'M', 'Q', 'T', 'T', 4, by_uid ? 0x02 : 0xc2, 0, KEEP_ALIVE};
    uint8_t *p = out + 3;
    memcpy(p, header, sizeof(header));
    // Bemfa UID is itself a credential. Keep it out of the public, MAC-based
    // client_id and send no username/password fields, including empty ones.
    p = mqtt_string(p + sizeof(header), by_uid ? cfg->uid : id);
    if (!by_uid) {
        p = mqtt_string(p, cfg->appid);
        p = mqtt_string(p, cfg->secret);
    }
    size_t n = (size_t)(p - (out + 3));
    out[0] = 0x10;
    if (n < 128) {
        out[1] = (uint8_t)n;
        memmove(out + 2, out + 3, n);
        return n + 2;
    }
    out[1] = (uint8_t)(0x80 | (n & 0x7f));
    out[2] = (uint8_t)(n >> 7);
    return n + 3;
}

static size_t mqtt_subscribe(uint8_t out[TX_CAPACITY], const char *topic)
{
    out[0] = 0x82;
    out[1] = (uint8_t)(5 + strlen(topic));
    out[2] = 0;
    out[3] = 1; // packet identifier
    *mqtt_string(out + 4, topic) = 0; // QoS 0
    return out[1] + 2u;
}

typedef struct {
    uint8_t type, phase;
    unsigned length, used;
    const char *reject;
    uint8_t body[2 + 64 + D1_RENDER_MAX_TEXT];
} packet_t;

typedef enum { INCOMPLETE, COMPLETE, INVALID } decode_t;
// Incremental fixed header and Remaining Length. Bound oversized publishes and
// drain their bytes, so the next packet in the same TLS record stays aligned.
static decode_t mqtt_byte(packet_t *p, uint8_t b)
{
    switch (p->phase) {
    case 0:
        p->type = b;
        p->phase = 1;
        return INCOMPLETE;
    case 1:
        p->length = b & 0x7f;
        p->phase = (b & 0x80) ? 2 : 3;
        return b ? INCOMPLETE : COMPLETE;
    case 2:
        if (b == 0 || (b & 0x80)) return INVALID;
        p->length += (unsigned)b << 7;
        p->phase = 3;
        return p->length > MAX_RX ? INVALID : INCOMPLETE;
    default:
        if (p->used < sizeof(p->body)) p->body[p->used] = b;
        return ++p->used == p->length ? COMPLETE : INCOMPLETE;
    }
}

typedef enum { BAD_PACKET, CONN_OK, SUB_OK, PONG, REJECT, TEXT } event_t;
static event_t mqtt_event(packet_t *p, const char *topic,
                          const uint8_t **text, size_t *len)
{
    const uint8_t *b = p->body;
    if (p->type == 0x20 && p->length == 2 && !b[0] && !b[1]) return CONN_OK;
    if (p->type == 0x90 && p->length == 3 && !b[0] && b[1] == 1 && !b[2]) return SUB_OK;
    if (p->type == 0xd0 && !p->length) return PONG;
    if ((p->type & 0xf0) != 0x30) return BAD_PACKET;
    // RETAIN (replayed on subscribe), DUP, nonzero QoS, wrong topic or
    // oversized/empty data never reach the display callback.
    const size_t t = strlen(topic);
    *text = NULL;
    *len = 0;
    p->reject = NULL;
    if (p->type != 0x30) p->reject = (p->type & 1) ? "retained" : "publish_flags";
    else if (p->length < 2 + t || b[0] || b[1] != t || memcmp(b + 2, topic, t))
        p->reject = "wrong_topic";
    if (p->reject) return REJECT;
    *len = p->length - 2 - t;
    // A packet may have been drained with only its prefix in body. Never
    // hand out a pointer to a partial payload.
    if (*len > D1_RENDER_MAX_TEXT) p->reject = "too_long";
    else if (!*len) p->reject = "empty";
    if (p->reject) return REJECT;
    *text = b + 2 + t;
    return TEXT;
}

#include <stdio.h>
#include "sdkconfig.h"
#include "d1_power.h"
#include "esp_crt_bundle.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if !CONFIG_MBEDTLS_CERTIFICATE_BUNDLE || !CONFIG_MBEDTLS_HAVE_TIME_DATE || CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY
#error "D1 cloud requires a CA bundle, certificate lifetime and peer verification"
#endif

typedef struct {
    link_t cfg;
    struct d1_link_times times;
    uint32_t epoch;
    unsigned accepted, rejected, last_bytes, retries;
    const char *last_reject;
    unsigned rejected_bytes, last_replaced;
    int64_t reject_ms;
    bool last_failed;
    bool enabled, subscribed, session_present;
    const char *state, *connect_error;
    d1_network_text_fn receive;
} shared_t;
static shared_t cloud = {.state = "off"};
static portMUX_TYPE cloud_lock = portMUX_INITIALIZER_UNLOCKED;

void d1_cloud_set(const d1_network_config_t *cfg)
{
    bool enabled = cfg && *cfg->topic && d1_network_config_valid(cfg);
    portENTER_CRITICAL(&cloud_lock);
    ++cloud.epoch;
    cloud.times = (struct d1_link_times){0};
    cloud.enabled = enabled;
    cloud.subscribed = false;
    cloud.session_present = false;
    cloud.state = cloud.enabled ? "connecting" : "off";
    cloud.connect_error = NULL;
    wipe(&cloud.cfg, sizeof(cloud.cfg));
    if (cloud.enabled) {
        memcpy(cloud.cfg.topic, cfg->topic, sizeof(cloud.cfg.topic));
        memcpy(cloud.cfg.host, cfg->host, sizeof(cloud.cfg.host));
        if (*cfg->uid) {
            memcpy(cloud.cfg.uid, cfg->uid, sizeof(cloud.cfg.uid));
        } else {
            memcpy(cloud.cfg.appid, cfg->appid, sizeof(cloud.cfg.appid));
            memcpy(cloud.cfg.secret, cfg->secret, sizeof(cloud.cfg.secret));
        }
    }
    portEXIT_CRITICAL(&cloud_lock);
}

void d1_cloud_status(d1_network_status_t *out)
{
    portENTER_CRITICAL(&cloud_lock);
    out->cloud = cloud.state;
    out->connect_error = cloud.connect_error;
    out->times = cloud.times;
    out->subscribed = cloud.subscribed;
    out->session_present = cloud.session_present;
    out->accepted = cloud.accepted;
    out->rejected = cloud.rejected;
    out->last_bytes = cloud.last_bytes;
    out->last_reject = cloud.last_reject ? cloud.last_reject : "none";
    out->rejected_bytes = cloud.rejected_bytes;
    out->reject_ms = cloud.reject_ms;
    out->last_replaced = cloud.last_replaced;
    out->last_failed = cloud.last_failed;
    out->reconnects += cloud.retries;
    portEXIT_CRITICAL(&cloud_lock);
}

static bool valid(uint32_t epoch)
{
    portENTER_CRITICAL(&cloud_lock);
    bool result = cloud.epoch == epoch && cloud.enabled;
    portEXIT_CRITICAL(&cloud_lock);
    return result && d1_power_wifi_allowed();
}

static void report(uint32_t epoch, const char *state, bool online, bool retry)
{
    portENTER_CRITICAL(&cloud_lock);
    if (cloud.epoch == epoch) {
        cloud.subscribed = online;
        cloud.state = state;
        if (retry) {
            ++cloud.retries;
            cloud.connect_error = state;
        } else if (online) cloud.connect_error = NULL;
    }
    portEXIT_CRITICAL(&cloud_lock);
}

static void wait_tick(void)
{
    vTaskDelay(pdMS_TO_TICKS(20) + 1);
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// Only static reason codes cross this boundary. Keep the last failure after
// a subsequent success, but mark which outcome was the latest.
static void record_rx(uint32_t epoch, const char *reason, size_t bytes, unsigned replaced)
{
    int64_t stamp = now_ms();
    portENTER_CRITICAL(&cloud_lock);
    if (epoch == cloud.epoch) {
        cloud.last_failed = reason != NULL;
        if (reason) {
            ++cloud.rejected;
            cloud.last_reject = reason;
            cloud.rejected_bytes = (unsigned)bytes;
            cloud.reject_ms = stamp;
        } else {
            ++cloud.accepted;
            cloud.last_bytes = (unsigned)bytes;
            cloud.last_replaced = replaced;
        }
    }
    portEXIT_CRITICAL(&cloud_lock);
}

static bool again(ssize_t n)
{
    return n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE;
}

static bool send_packet(uint32_t epoch, esp_tls_t *tls, const uint8_t *p, size_t n)
{
    int64_t limit = now_ms() + 3000;
    while (n && valid(epoch) && now_ms() < limit) {
        ssize_t written = esp_tls_conn_write(tls, p, n);
        if (again(written)) { wait_tick(); continue; }
        if (written <= 0 || (size_t)written > n) return false;
        p += written;
        n -= written;
    }
    return n == 0;
}

#ifdef ESP_PLATFORM
// CPU0 also runs IDLE0. Do not boost the TLS task permanently. IDF's idle
// task can sleep for a complete tick even when this equal-priority task is
// runnable. Offer it the remainder of the idle time slice during handshake.
// No locks, logging, blocking or work on the idle task's stack.
#include "esp_freertos_hooks.h"
static TaskHandle_t tls_worker;
static bool tls_computing;
static bool idle_handoff(void)
{
    if (__atomic_load_n(&tls_computing, __ATOMIC_RELAXED) && eTaskGetState(tls_worker) == eReady) {
        taskYIELD();
        return false;
    }
    return true;
}
#endif

static const char *session(uint32_t epoch, esp_tls_t *tls, const link_t *cfg,
                           const char *id, unsigned *retry)
{
    esp_tls_cfg_t options = {
        .crt_bundle_attach = esp_crt_bundle_attach,
        .common_name = cfg->host,
        .skip_common_name = false,
        .non_block = true,
        // Allow a lost SYN to be retransmitted in the dedicated TLS task.
        .timeout_ms = 7000,
    };
    portENTER_CRITICAL(&cloud_lock);
    if (epoch == cloud.epoch) cloud.times = (struct d1_link_times){.start=(unsigned)now_ms()};
    portEXIT_CRITICAL(&cloud_lock);
    report(epoch, "tcp", false, false);
    int64_t handshake_by = 0;
    for (;;) {
        if (!valid(epoch)) return "off";
        if (handshake_by && now_ms() >= handshake_by) return "tls_timeout";
        const int64_t enter = now_ms();
#ifdef ESP_PLATFORM
        __atomic_store_n(&tls_computing, true, __ATOMIC_RELAXED);
#endif
        int rc = esp_tls_conn_new_async(cfg->host, (int)strlen(cfg->host), MQTT_PORT, &options, tls);
        if (!valid(epoch)) return "off";
#ifdef ESP_PLATFORM
        __atomic_store_n(&tls_computing, false, __ATOMIC_RELAXED);
#endif
        unsigned elapsed = (unsigned)(now_ms() - enter);
        portENTER_CRITICAL(&cloud_lock);
        if (epoch == cloud.epoch) {
            if (!cloud.times.calls++) cloud.times.first = elapsed;
            cloud.times.total += elapsed;
            if (elapsed > cloud.times.longest) cloud.times.longest = elapsed;
        }
        portEXIT_CRITICAL(&cloud_lock);
        if (rc < 0) return "tls_failed";
        if (handshake_by && now_ms() >= handshake_by) return "tls_timeout";
        if (rc == 1) break;
        esp_tls_conn_state_t phase;
        if (esp_tls_get_conn_state(tls, &phase) != ESP_OK) return "tls_failed";
        // IDF 6.0.1 initializes fd_sets only in INIT. A timed-out select()
        // clears them. Have the worker close this socket and retry on a new
        // handle instead of polling empty sets until the handshake deadline.
        if (phase == ESP_TLS_CONNECTING) return "tcp_timeout";
        if (phase != ESP_TLS_HANDSHAKE) return "tls_failed";
        if (!handshake_by) {
            handshake_by = now_ms() + 45000;
            report(epoch, "tls", false, false);
        }
        wait_tick();
    }

    portENTER_CRITICAL(&cloud_lock);
    if (epoch == cloud.epoch) cloud.times.auth = (unsigned)now_ms();
    portEXIT_CRITICAL(&cloud_lock);
    report(epoch, "auth", false, false);
    uint8_t tx[TX_CAPACITY], rx[256];
    size_t size = mqtt_connect(tx, cfg, id);
    bool sent = send_packet(epoch, tls, tx, size);
    wipe(tx, sizeof(tx));
    if (!sent) return "send_failed";
    enum { AUTH, SUBSCRIBE, ONLINE } stage = AUTH;
    // One TLS worker owns this buffer. Keep the enlarged packet off the
    // handshake stack and clear partial packets across reconnects.
    static packet_t packet;
    memset(&packet, 0, sizeof(packet));
    int64_t ack_by = now_ms() + 8000;
    int64_t ping_at = 0, pong_by = 0, partial_by = 0;
    while (valid(epoch)) {
        int64_t t = now_ms();
        if (stage != ONLINE && t >= ack_by) return "ack_timeout";
        if (partial_by && t >= partial_by) return "packet_timeout";
        if (pong_by && t >= pong_by) return "ping_timeout";
        if (stage == ONLINE && !pong_by && t >= ping_at) {
            const uint8_t ping[] = {0xc0, 0};
            if (!send_packet(epoch, tls, ping, sizeof(ping))) return "send_failed";
            pong_by = t + 10000;
        }
        ssize_t count = esp_tls_conn_read(tls, rx, sizeof(rx));
        if (again(count)) { wait_tick(); continue; }
        if (count <= 0) return "disconnected";
        // A positive TLS status outside the caller's read buffer cannot be
        // MQTT data. Abort before passing any uninitialised bytes to the codec.
        if ((size_t)count > sizeof(rx)) return "tls_failed";
        for (ssize_t i = 0; i < count; ++i) {
            if (!packet.phase) partial_by = now_ms() + 5000;
            decode_t r = mqtt_byte(&packet, rx[i]);
            if (r == INVALID) {
                if ((packet.type & 0xf0) == 0x30 && stage == ONLINE)
                    record_rx(epoch, packet.length > MAX_RX ? "packet_limit" : "bad_header", 0, 0);
                return "protocol";
            }
            if (r == INCOMPLETE) continue;
            partial_by = 0;
            const uint8_t *text = NULL;
            size_t length = 0;
            event_t event = mqtt_event(&packet, cfg->topic, &text, &length);
            if (!valid(epoch)) return "off";
            if (stage == AUTH) {
                // Some UID endpoints report Session Present even on a clean
                // CONNECT. MQTT 3.1.1 3.2.2.2 allows proceeding. Still require
                // an exact successful return code, clear reserved bits and a
                // new SUBACK before admitting a single exact-topic message.
                bool present=packet.type==0x20 && packet.length==2 && packet.body[0]==1;
                if (present && !packet.body[1] && cfg->uid[0]) event=CONN_OK;
                if (event != CONN_OK) {
                    if (packet.type!=0x20 || packet.length!=2) return "connack_invalid";
                    if (packet.body[0]>1) return "connack_invalid";
                    if (present && !packet.body[1]) return "connack_session";
                    switch (packet.body[1]) {
                    case 1: return "protocol_refused";
                    case 2: return "client_id_refused";
                    case 3: return "broker_unavailable";
                    case 4: return "credentials_refused";
                    case 5: return "not_authorized";
                    default: return "connack_invalid";
                    }
                }
                portENTER_CRITICAL(&cloud_lock);
                if (epoch==cloud.epoch) {
                    cloud.session_present=present;
                    cloud.times.ack=(unsigned)now_ms();
                }
                portEXIT_CRITICAL(&cloud_lock);
                report(epoch, "subscribing", false, false);
                size = mqtt_subscribe(tx, cfg->topic);
                if (!send_packet(epoch, tls, tx, size)) return "send_failed";
                stage = SUBSCRIBE;
                ack_by = now_ms() + 8000;
            } else if (stage == SUBSCRIBE && event == SUB_OK) {
                portENTER_CRITICAL(&cloud_lock);
                if (epoch == cloud.epoch) cloud.times.sub=(unsigned)now_ms();
                portEXIT_CRITICAL(&cloud_lock);
                report(epoch, "online", true, false);
                stage = ONLINE;
                *retry = 1;
                ping_at = now_ms() + 25000;
            } else if (event == PONG && pong_by) {
                pong_by = 0;
                ping_at = now_ms() + 25000;
            } else if (event == TEXT || event == REJECT) {
                // MQTT permits early PUBLISH before SUBACK. Never act on one.
                const char *why = stage == ONLINE ? packet.reject : "before_suback";
                size_t used = 0;
                unsigned replaced = 0;
                if (!why) {
                    // The validated payload is mutable, and substitutions only shrink it.
                    uint8_t *normalized = packet.body + (text - packet.body);
                    d1_render_result_t rc = d1_render_normalize(normalized, &used, text, length, &replaced);
                    if (rc != D1_RENDER_OK) why = d1_render_reason(rc);
                    else if (!valid(epoch)) why = "link_changed";
                    else why = cloud.receive(normalized, used);
                    wipe(normalized, length);
                }
                record_rx(epoch, why, length, replaced);
            } else return stage == SUBSCRIBE ? "subscribe_failed" : "protocol";
            memset(&packet, 0, sizeof(packet));
        }
        vTaskDelay(1); // yield even under a busy or malicious publisher
    }
    return "off";
}

static char client_id[CLIENT_LEN + 1];

static void worker(void *arg)
{
#ifdef ESP_PLATFORM
    tls_worker = xTaskGetCurrentTaskHandle();
    // No slot simply means ordinary IDLE-priority scheduling.
    (void)esp_register_freertos_idle_hook_for_cpu(idle_handoff, 0);
#endif
    (void)arg;
    unsigned retry = 1;
    uint32_t prior = 0;
    for (;;) {
        link_t cfg;
        portENTER_CRITICAL(&cloud_lock);
        uint32_t epoch = cloud.epoch;
        bool enabled = cloud.enabled;
        if (enabled) cfg = cloud.cfg;
        portEXIT_CRITICAL(&cloud_lock);
        if (!enabled) { vTaskDelay(pdMS_TO_TICKS(150)); continue; }
        if (epoch != prior) { retry = 1; prior = epoch; }
        esp_tls_t *tls = esp_tls_init();
        const char *reason = tls ? session(epoch, tls, &cfg, client_id, &retry) : "tls_memory";
        wipe(&cfg, sizeof(cfg));
        report(epoch, reason, false, true);
        if (tls) esp_tls_conn_destroy(tls);
        bool refused=!strcmp(reason,"credentials_refused") || !strcmp(reason,"not_authorized") ||
                     !strcmp(reason,"client_id_refused") || !strcmp(reason,"connack_session");
        int64_t resume = now_ms() + (refused ? 120 : retry) * 1000 + esp_random() % 400;
        if (retry < 60) retry = retry >= 32 ? 60 : retry * 2;
        while (valid(epoch) && now_ms() < resume) vTaskDelay(pdMS_TO_TICKS(100));
    }
}

esp_err_t d1_cloud_init(d1_network_text_fn receive)
{
    if (!receive || cloud.receive) return ESP_ERR_INVALID_ARG;
    uint8_t mac[6];
    esp_err_t rc = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (rc != ESP_OK) return rc;
    snprintf(client_id, sizeof(client_id), "d1%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    cloud.receive = receive;
    // Share CPU0 with its idle task during long software certificate checks.
    // Keep the task watchdog active, including both idle tasks.
    if (xTaskCreatePinnedToCore(worker, "d1_tls", 12288, NULL, tskIDLE_PRIORITY, NULL, 0) != pdPASS) {
        cloud.receive = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
