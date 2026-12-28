#pragma once
#include "d1_snake.h"
#include "d1_ball.h"
#include "d1_race.h"

// Numeric IDs are also used by the independent on-device high score keys.
enum { D1_GAME_SNAKE, D1_GAME_PONG, D1_GAME_BRICK, D1_GAME_RACE, D1_GAME_COUNT };
typedef enum { D1_G_HUB, D1_G_PLAY, D1_G_PAUSED, D1_G_WON, D1_G_OVER } d1_game_phase_t;
typedef struct {
    d1_game_phase_t phase;
    uint8_t id, difficulty, previous;
    bool linked, need_neutral;
    uint32_t last_ms, seed;
    uint16_t best[D1_GAME_COUNT];
    union {
        d1_snake_t snake;
        d1_ball_t ball;
        d1_race_t race;
    };
} d1_game_t;

// Owned by the console task. No display, radio, storage or wall clock calls.
void d1_game_init(d1_game_t *g, const uint16_t best[D1_GAME_COUNT], uint32_t seed);
void d1_game_pause(d1_game_t *g);
void d1_game_tick(d1_game_t *g, uint32_t now_ms, bool connected, uint8_t buttons);
void d1_game_draw(const d1_game_t *g, uint32_t now_ms, uint8_t frame[96]);
const char *d1_game_name(const d1_game_t *g);
const char *d1_game_screen(const d1_game_t *g);
const char *d1_game_state(const d1_game_t *g);
uint16_t d1_game_score(const d1_game_t *g);
bool d1_game_finished(const d1_game_t *g);
