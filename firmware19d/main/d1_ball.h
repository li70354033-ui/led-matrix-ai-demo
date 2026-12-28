#pragma once

#include <stdbool.h>
#include <stdint.h>

// Shared 48x16 paddle court. Positions are the top-left lit pixel.
typedef struct {
    bool bricks, serving;
    uint16_t score;
    uint8_t rival, lives, level, difficulty, result;
    uint8_t player_y, cpu_y, x, y;
    int8_t dir, slope, aim_error;  // slope in eighths of a row per column
    uint8_t fraction, rally;
    uint16_t move_ms, cpu_ms, ball_ms;
    uint32_t wall, rng;
} d1_ball_t;

void d1_ball_init(d1_ball_t *b, bool bricks, uint32_t seed);
// Call only during play. A launches the ball on each serve. The owner handles
// pause, controller reconnects, final scores and restarts. 0 play, 1 won, 2 lost.
uint8_t d1_ball_step(d1_ball_t *b, uint32_t dt_ms, uint8_t buttons, uint8_t pressed);
void d1_ball_draw(const d1_ball_t *b, uint8_t frame[96]);
