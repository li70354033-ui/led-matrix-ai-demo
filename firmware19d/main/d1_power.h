#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// D1-07B. USB_ACTIVE is positive evidence from the USB monitor, never inferred
// from CC or VBUS. Refresh at <= 50 ms even while a command is blocking.
typedef enum {
    D1_USB_UNKNOWN,
    D1_USB_ACTIVE,
    D1_USB_SUSPENDED,
    D1_USB_POWER_ONLY,  // Cold boot without host evidence. Requires separate CC checks.
} d1_usb_state_t;

typedef struct {
    const char *power_state, *reason, *usb_current;   // static strings, reason nullable
    bool ledpwr, led_in_en, led_pwr_en, display_arm;
    bool fault_latched, ina219, wifi_allowed, greeting_allowed;
    d1_usb_state_t usb_state;
    int pwr_pg, arm_fb, attached_snk, reg08, reg09;   // -1 = unknown
    int cc_ma, cc_age_ms, sample_age_ms;              // cc_ma: -1 invalid, 0 default, >0 advertised. Not the USB budget.
    int64_t sample_time_us;                          // INA trigger, -1 if invalid
    int drain_min_ua, drain_max_ua, drain_min_ms, drain_min_mv, drain_end_mv, drain_end_ua;
    bool usb_paused;                   // managed display only, all rails inhibited
    uint32_t usb_pauses;               // independent of latched electrical faults
    uint32_t power_session;                          // changes on a new rail request
    int v_led_mv, i_led_ua, p_mw;                     // valid iff ina219, signed shunt
    uint32_t arm_fall_count, fault_count;
} d1_power_status_t;

typedef struct {
    uint32_t seq, arm_fall_count;
    int64_t time_ms, sample_ms;                       // -1 if no sample
    const char *prior_state, *reason;
    int sample_pg, sample_arm_fb, sample_cc_ma;       // -1 = unknown
} d1_power_fault_t;

// All public calls are task-context only. Initialize once after d1_scan_init()
// with all three requests low. Owns I2C0 and the IRAM GPIO ISR service.
esp_err_t d1_power_init(void);
void d1_power_set_usb_state(d1_usb_state_t state);
// Local wired test. One-way veto, once per boot. Never grants power.
bool d1_power_test_suspend(void);
// Same one-shot veto, delayed until a validated storage stop begins.
bool d1_power_test_storage_suspend(void);
void d1_power_get_status(d1_power_status_t *out);
bool d1_power_wifi_allowed(void);
bool d1_power_ota_allowed(void);                       // idle, discharged only
int d1_power_take_peak_ua(void);                      // destructive, -1 = unknown
bool d1_power_next_fault(uint32_t after_seq, d1_power_fault_t *out);

// May block up to 1.5 s. Use a command task independent of the USB monitor.
// on returns ESP_OK only after feedback AND scan start. off revokes immediately.
// reset only unlocks a discharged board. Neither reset nor recovery starts it.
esp_err_t d1_power_request(bool on);
// Only an active, validated managed session can request a resumable stop.
// ESP_OK means OFF and discharged. Recheck USB pause and power before saving.
esp_err_t d1_power_storage_stop(uint32_t session);
// Internal fixed scene only. All interactive requests still require a host.
esp_err_t d1_power_start_greeting(d1_usb_state_t expected);
bool d1_power_keep_greeting(uint32_t session);
esp_err_t d1_power_reset(void);

esp_err_t d1_power_resume_screen(d1_usb_state_t source, uint32_t previous);
