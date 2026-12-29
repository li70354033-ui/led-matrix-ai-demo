#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char ssid[33], password[65], ap_password[64];
    char uid[65], topic[65], appid[65], secret[97], host[97];
} d1_network_config_t;

typedef const char *(*d1_network_text_fn)(const uint8_t *utf8, size_t length);
typedef esp_err_t (*d1_network_save_fn)(const d1_network_config_t *candidate);

typedef struct {
    const char *mode, *cloud, *reason, *last_trial; // static codes; mode is off, ap or sta
    const char *trial_reason;
    unsigned radio_waits;
    unsigned hold_pct, short_seq;
    // Physical key only. This event never carries an actual join code.
    unsigned mailbox_seq;
    bool mailbox_window;
    bool has_wifi, cloud_trial;
    const char *cloud_result; // none, pending, saved or failed
    // Only the committed binding is visible. Never expose the trial or credentials.
    char ip[16], ap_ssid[33], topic[65], host[97];
    const char *before_ap, *binding_error, *connect_error; // boot-local static codes
    unsigned clients, accepted, rejected, reconnects;
    bool allowed, connected, subscribed, session_present;
    bool trial, time_synced, first_radio;
    unsigned channel, last_bytes;
    // Message diagnostics never echo payloads, rejected topics or credentials.
    const char *last_reject;
    unsigned rejected_bytes, last_replaced;
    int64_t reject_ms;
    bool last_failed;
    int rssi;
    bool ps_none;
    unsigned ip_ms;
    struct d1_link_times {
        unsigned start, first, calls, total, longest, auth, ack, sub;
    } times; // ms since boot (start/auth/ack/sub), durations in ms otherwise

} d1_network_status_t;

// Pass an all-zero config for an unpaired device. No implicit hard-coded SSID,
// cloud host or password. Save runs in a task after a successful station trial.
esp_err_t d1_network_init(const d1_network_config_t *cfg, d1_network_text_fn accept,
                          d1_network_save_fn save);
bool d1_network_config_valid(const d1_network_config_t *cfg);
esp_err_t d1_network_configure(const d1_network_config_t *cfg);
// Fill only the router fields for an authorized setup cloud-only request.
// Keep the resulting struct private and wipe it immediately after submission.
bool d1_network_use_saved_wifi(d1_network_config_t *cfg);
// Omit the topic to retain the current binding. Do not pass service AP credentials.
esp_err_t d1_network_configure_phone(const d1_network_config_t *cfg);
esp_err_t d1_network_enter_ap(void);
esp_err_t d1_network_off(void);
esp_err_t d1_network_configure_usb(const d1_network_config_t *cfg);
esp_err_t d1_network_exit_ap(void);
// Reserve the AP before starting HTTP. On false return do not start it.
// Release only after a failed start or a successful httpd_stop.
bool d1_network_http_active(bool active);
// Reserve an idle radio for wired pairing. Remains off until reboot even if
// subsequent credential validation or persistence fails.
bool d1_network_pause_for_pairing(void);
void d1_network_get_status(d1_network_status_t *out);
