#pragma once
#include <stdint.h>
#include <stdbool.h>

// Application snapshots are always nonblocking. 'connected' requires an
// encrypted Stadia subscription AND a validated input report.
typedef struct {
    bool connected, searching, bonded, initialized;
    uint32_t seq, disconnects, rejected;
    uint8_t buttons;  // bits 0..5 = up, right, down, left, A, Menu
    const char *state;
    // Wired diagnostics only. No BLE addresses, key material or raw HID payloads.
    uint16_t pnp_len, vid, pid, report_len;
    uint8_t id_source, report_id, report_type;
    int uuid_rc, read_rc;
    bool by_handle;
    int error;       // last BLE error, cleared on a valid input report
} d1_pad_status_t;

bool d1_pad_init(void);
void d1_pad_enable(bool enable);
void d1_pad_get(d1_pad_status_t *out);
// True means queued. A completed unpair is indicated by bonded=false.
bool d1_pad_forget(void);
