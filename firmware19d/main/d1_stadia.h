#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum {
    D1_STADIA_UP=1, D1_STADIA_RIGHT=2, D1_STADIA_DOWN=4,
    D1_STADIA_LEFT=8, D1_STADIA_A=16, D1_STADIA_MENU=32
};
bool d1_stadia_name(const uint8_t *s, size_t len);
bool d1_stadia_pnp(const uint8_t *p, size_t len);
// A Stadia-named peer on LED002 exposes the BLE Series gamepad PnP ID.
bool d1_stadia_series_pnp(const uint8_t *p, size_t len);
bool d1_stadia_series_decode(uint8_t id, const uint8_t *p, size_t len, uint8_t previous, uint8_t *out);
bool d1_stadia_ref(const uint8_t *ref, size_t len);
// HOGP characteristic values omit the report ID. Pass id=3 from 0x2908.
bool d1_stadia_decode(uint8_t id, const uint8_t *p, size_t len, uint8_t previous, uint8_t *out);
