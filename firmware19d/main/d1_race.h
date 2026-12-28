#pragma once

#include <stdbool.h>
#include <stdint.h>

enum { D1_RACE_FINISH = 1000 };

typedef struct {
    uint16_t score;       // Metres travelled, one per safe column.
    uint8_t lane;         // 0 = top, 1 = centre, 2 = bottom.
    bool started;
    uint32_t rng;
    uint16_t fraction, crash_ms;
    bool crashed;
    int8_t x[2];          // Left edges of the two approaching groups.
    uint8_t blocked[2];   // One bit per occupied lane.
} d1_race_t;

void d1_race_init(d1_race_t *r, uint32_t seed);
// Only call during play. pressed contains the rising edges of buttons.
// Returns 0 during play (including crash animation), 1 at finish, 2 on loss.
uint8_t d1_race_step(d1_race_t *r, uint32_t dt_ms, uint8_t buttons, uint8_t pressed);
void d1_race_draw(const d1_race_t *r, uint8_t frame[96]);
