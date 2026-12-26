#pragma once

#include <stdbool.h>
#include <stdint.h>

// D1-19 layout A. All positions are 2x2 logical cells, packed y*16+x.
// Only the owner of the game state calls this API. No BLE, flash or OS calls.
enum { D1_SNAKE_WIDTH = 16, D1_SNAKE_HEIGHT = 8, D1_SNAKE_CAPACITY = 128,
       D1_SNAKE_STEP_MS = 300, D1_SNAKE_BLINK_MS = 550 };
typedef enum {
    D1_SNAKE_FIND, D1_SNAKE_READY, D1_SNAKE_PLAY, D1_SNAKE_PAUSE,
    D1_SNAKE_LOST, D1_SNAKE_OVER, D1_SNAKE_WON
} d1_snake_phase_t;

typedef struct {
    uint8_t length, best;
    d1_snake_phase_t phase;
    uint8_t cells[D1_SNAKE_CAPACITY]; // tail first, head last
    uint8_t food, heading, turns[2], pending, previous;
    bool linked, need_neutral, require_a;
    uint32_t rng, step_ms;
} d1_snake_t;

void d1_snake_init(d1_snake_t *g, uint8_t best, uint32_t seed);
// buttons: levels for Up, Right, Down, Left, A, Menu/Start in bits 0..5.
// connected must mean usable reports, not just an established radio link.
void d1_snake_tick(d1_snake_t *g, uint32_t now_ms, bool connected, uint8_t buttons);
// Call before switching away, stopping scan or otherwise suspending the UI.
void d1_snake_pause(d1_snake_t *g);
void d1_snake_draw(const d1_snake_t *g, uint32_t now_ms, uint8_t out[96]);
const char *d1_snake_state(const d1_snake_t *g);
bool d1_snake_finished(const d1_snake_t *g);
