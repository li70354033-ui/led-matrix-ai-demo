#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t refresh_hz, spi_hz;
    uint32_t frames, missed_rows, swaps, clipped_rows;
    uint8_t brightness;
    bool running, faulted;
    float row_us_min, row_us_avg, row_us_max;
    float jitter_us_p99, jitter_us_max;
    float spi_us_avg, spi_us_max;
} d1_scan_stats_t;

// Init once from a task after power GPIO setup with all three requests low.
// Only the power supervisor may start after completing dark tests and arming.
esp_err_t d1_scan_init(void);
esp_err_t d1_scan_start(void);
void d1_scan_stop(void);

// ISR or task. Blanks and latches a stop. Task cleanup via stop() is mandatory.
void d1_scan_emergency_blank(void);
// Supervisor polls this in READY. It also detects stale scan heartbeats.
bool d1_scan_running(void);

// Task APIs. Copy MSB-first rows, 6 bytes per row. Retry on INVALID_STATE
// during the short row-15 to row-0 handover. Zero brightness is always safe.
esp_err_t d1_scan_submit(const uint8_t frame[96]);
// A ticket is committed only after row 0 of this exact submission was latched.
// logical_id labels the source across successive frames. Zero is untracked.
esp_err_t d1_scan_submit_tagged(const uint8_t frame[96], uint32_t logical_id, uint32_t *ticket);
uint32_t d1_scan_committed(uint32_t *logical_id);
esp_err_t d1_scan_set_brightness(uint8_t level);  // 0..8, plus 15 in the wired B01 demonstration
esp_err_t d1_scan_set_refresh(uint16_t hz);       // 100..400, 200 by default
esp_err_t d1_scan_set_la(bool on);                // 2 MHz when true, else 10 MHz
void d1_scan_get_stats(d1_scan_stats_t *out);
const char *d1_scan_set_dbgpin(const char *mode);
const char *d1_scan_dbgpin(void);
void d1_scan_mark(const char *mode, bool active);

#ifdef __cplusplus
}
#endif
