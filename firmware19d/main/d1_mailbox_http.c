#include "d1_mailbox_http.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log_level.h"

static bool valid_host(const d1_mailbox_config_t *cfg)
{
    static const char suffix[] = ".dev-hz.cloudbasefunction.cn";
    const char *end = memchr(cfg->host, 0, sizeof(cfg->host));
    if (!end || (size_t)(end - cfg->host) < sizeof(suffix)) return false;
    const char *dot = end - (sizeof(suffix) - 1);
    if (dot - cfg->host > 63 || strcmp(dot, suffix) || cfg->host[0] == '-' || dot[-1] == '-') return false;
    for (const char *p = cfg->host; p < dot; ++p) {
        if (!(*p >= 'a' && *p <= 'z') && !(*p >= '0' && *p <= '9') && *p != '-') return false;
    }
    return true;
}

static bool lower_hex(const char *s, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        if (!(s[i] >= '0' && s[i] <= '9') && !(s[i] >= 'a' && s[i] <= 'f')) return false;
    }
    return s[length] == 0;
}

// Canonical positive decimal only. The six-digit pairing code is a string.
static uint32_t positive(const uint8_t *p, size_t len)
{
    if (!len || *p == '0') return 0;
    uint32_t value = 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned digit = (unsigned)p[i] - '0';
        if (digit > 9 || value > (UINT32_MAX - digit) / 10) return 0;
        value = value * 10 + digit;
    }
    return value;
}

// Accept full UTF-8 scalars. Glyph availability is a separate renderer decision.
static bool valid_text(const uint8_t *p, size_t len)
{
    for (size_t i = 0; i < len;) {
        const uint8_t b = p[i++];
        if (b < 0x80) {
            if (b < 0x20 || b == 0x7f) return false;
            continue;
        }
        if (b < 0xc2 || b > 0xf4) return false;
        unsigned extra = b < 0xe0 ? 1 : b < 0xf0 ? 2 : 3;
        if (len - i < extra) return false;
        uint32_t cp = b & (0x3fu >> extra);
        for (unsigned j = 0; j < extra; ++j) {
            const uint8_t part = p[i++];
            if ((part & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (part & 0x3f);
        }
        if (cp <= 0x9f || (extra == 2 && cp < 0x800) || (extra == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff || cp == 0x2028 || cp == 0x2029) return false;
    }
    return true;
}

static bool parse_reply(const uint8_t *p, size_t n, bool pair, d1_mailbox_reply_t *reply)
{
    if (n < 3 || p[1] != ' ') return false;
    if (pair) {
        if (p[0] != 'P' || n < 10 || n > 12 || p[8] != ' ') return false;
        for (size_t i = 2; i < 8; ++i) if (p[i] < '0' || p[i] > '9') return false;
        const uint32_t ttl = positive(p + 9, n - 9);
        if (!ttl || ttl > 120) return false;
        memcpy(reply->code, p + 2, 6);
        reply->ttl = ttl;
        reply->inviting = true;
        return true;
    }
    if (p[2] != '0' && p[2] != '1') return false;
    if (p[0] == 'M') {
        if (n < 7 || p[3] != ' ') return false;
        const uint8_t *lf = memchr(p + 4, '\n', n - 4);
        if (!lf) return false;
        const uint32_t seq = positive(p + 4, (size_t)(lf - (p + 4)));
        const size_t len = n - (size_t)(lf + 1 - p);
        if (!seq || !len || len > sizeof(reply->text) || !valid_text(lf + 1, len)) return false;
        reply->seq = seq;
        reply->len = len;
        memcpy(reply->text, lf + 1, len);
    } else if (p[0] != 'N' || n != 3) {
        return false;
    }
    reply->inviting = p[2] == '1';
    return true;
}

typedef struct {
    bool plain, chunked, invalid;
} headers_t;

static esp_err_t header_event(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_HEADER) return ESP_OK;
    headers_t *h = event->user_data;
    const char *value = event->header_value;
    if (!strcasecmp(event->header_key, "Content-Type")) {
        if (h->plain || strncasecmp(value, "text/plain", 10)) h->invalid = true;
        else {
            value += 10;
            if (*value == ';') {
                ++value;
                while (*value == ' ' || *value == '\t') ++value;
                if (strcasecmp(value, "charset=utf-8") && strcasecmp(value, "charset=\"utf-8\"")) h->invalid = true;
            } else if (*value) h->invalid = true;
            h->plain = true;
        }
    } else if (!strcasecmp(event->header_key, "Transfer-Encoding")) {
        if (h->chunked || strcasecmp(value, "chunked")) h->invalid = true;
        h->chunked = true;
    } else if (!strcasecmp(event->header_key, "Content-Encoding") && strcasecmp(value, "identity")) {
        h->invalid = true;
    }
    return ESP_OK;
}

static void wipe(void *ptr, size_t n)
{
    volatile uint8_t *p = ptr;
    while (n--) *p++ = 0;
}

bool d1_mailbox_post(const d1_mailbox_config_t *config, const char *action,
                     uint32_t seq, unsigned flags, const char *ticket,
                     d1_mailbox_reply_t *reply)
{
    if (!reply) return false;
    memset(reply, 0, sizeof(*reply));
    if (!config || !valid_host(config) || !lower_hex(config->token, 64) ||
        !action || flags > 7 || !ticket) return false;
    const bool pair = !strcmp(action, "pair");
    if (!pair && strcmp(action, "sync") && strcmp(action, "cancel")) return false;
    if ((pair || *ticket) && !lower_hex(ticket, 16)) return false;

    // ESP-IDF 6.0.1 logs the complete outbound header at DEBUG level.
    if (esp_log_level_get("HTTP_CLIENT") >= ESP_LOG_DEBUG) return false;
    headers_t headers = {0};
    const esp_http_client_config_t opts = {
        .host = config->host, .port = 443, .path = "/d1/device",
        .method = HTTP_METHOD_POST, .transport_type = HTTP_TRANSPORT_OVER_SSL,
        .crt_bundle_attach = esp_crt_bundle_attach, .skip_cert_common_name_check = false,
        .disable_auto_redirect = true, .max_authorization_retries = -1, .timeout_ms = 6000,
        .event_handler = header_event, .user_data = &headers,
    };
    esp_http_client_handle_t client = esp_http_client_init(&opts);
    if (!client) return false;

    char bearer[7 + 65] = "Bearer ";
    memcpy(bearer + 7, config->token, sizeof(config->token));
    char body[112];
    const int count = snprintf(body, sizeof(body),
        "{\"action\":\"%s\",\"seq\":%" PRIu32 ",\"flags\":%u,\"ticket\":\"%s\",\"idleMinutes\":%d}",
        action, seq, flags, ticket, D1_MAILBOX_IDLE_MINUTES);
    // One extra byte detects oversized chunked bodies even without a Content-Length.
    uint8_t wire[sizeof("M 1 4294967295\n") + sizeof(reply->text)];
    bool success = false;
    if (count > 0 && (size_t)count < sizeof(body) &&
        esp_http_client_set_header(client, "Content-Type", "application/json") == ESP_OK &&
        esp_http_client_set_header(client, "Authorization", bearer) == ESP_OK &&
        esp_http_client_open(client, count) == ESP_OK &&
        esp_http_client_write(client, body, count) == count) {
        const int64_t length = esp_http_client_fetch_headers(client);
        if (esp_http_client_get_status_code(client) == 200 && headers.plain && !headers.invalid &&
            (headers.chunked ? length == 0 : length > 0 && length < (int64_t)sizeof(wire))) {
            const int n = esp_http_client_read_response(client, (char *)wire, sizeof(wire));
            success = n > 0 && (size_t)n < sizeof(wire) && !headers.invalid &&
                      (headers.chunked || length == n) && esp_http_client_is_complete_data_received(client) &&
                      parse_reply(wire, (size_t)n, pair, reply);
        }
    }
    esp_http_client_cleanup(client);
    wipe(bearer, sizeof(bearer));
    wipe(body, sizeof(body));
    wipe(wire, sizeof(wire));
    return success;
}
