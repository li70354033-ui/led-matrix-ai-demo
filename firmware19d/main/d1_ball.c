#include "d1_ball.h"
#include "d1_game_ink.h"
#include "d1_stadia.h"
#include <string.h>

enum {
    PLAYER_X = 1, CPU_X = 46, BAT_H = 5, BALL = 2,
    BAT_MAX = 16 - BAT_H, BALL_MAX = 16 - BALL,
    BRICK_X = 28, BRICK_Y = 1, COLS = 5, ROWS = 4, LEVELS = 3,
    POINTS = 5
};

static uint32_t next_random(d1_ball_t *b)
{
    uint32_t x = b->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    b->rng = x;
    return x;
}

static void serve(d1_ball_t *b)
{
    b->x = PLAYER_X + 2;
    b->y = b->player_y + 1;
    b->serving = true;
    b->dir = 1;
    b->cpu_y = BAT_MAX / 2;
    b->fraction = b->rally = 0;
    b->ball_ms = b->cpu_ms = 0;
}

static void new_wall(d1_ball_t *b)
{
    b->wall = (1u << (ROWS * COLS)) - 1u;
    serve(b);
}

void d1_ball_init(d1_ball_t *b, bool bricks, uint32_t seed)
{
    memset(b, 0, sizeof(*b));
    b->rng = seed ? seed : 0x463ad82bu;
    b->difficulty = 1;
    b->bricks = bricks;
    b->player_y = BAT_MAX / 2;
    if (bricks) {
        b->level = 1;
        b->lives = 3;
        new_wall(b);
    } else {
        serve(b);
    }
}

static uint8_t bat_position(int y)
{
    return y < 0 ? 0 : y > BAT_MAX ? BAT_MAX : (uint8_t)y;
}

static int move_player(d1_ball_t *b, uint32_t dt, uint8_t buttons, uint8_t pressed)
{
    uint8_t vertical = buttons & (D1_STADIA_UP | D1_STADIA_DOWN);
    int direction = (vertical == D1_STADIA_DOWN) - (vertical == D1_STADIA_UP);
    if (!direction) b->move_ms = 0;
    else if ((pressed & vertical) || !b->move_ms) {
        b->player_y = bat_position(b->player_y + direction);
        b->move_ms = 105;  // initial delay allows accurate one-row taps
    } else if (dt >= b->move_ms) {
        b->player_y = bat_position(b->player_y + direction);
        b->move_ms = (uint16_t)(45 - (dt - b->move_ms) % 45);
    } else b->move_ms -= dt;
    return direction;
}

static void cpu_aim(d1_ball_t *b)
{
    int spread = 2 - b->difficulty;
    b->aim_error = (int)(next_random(b) % (2 * spread + 1)) - spread;
}

static void move_cpu(d1_ball_t *b, uint32_t dt)
{
    // The opponent watches the actual ball, never the future landing row.
    // Its reaction interval, pursuit range and aim improve with difficulty.
    if (dt < b->cpu_ms) {
        b->cpu_ms -= dt;
        return;
    }
    unsigned delay = 150 - 40 * b->difficulty;
    b->cpu_ms += delay - dt;
    int target = BAT_MAX / 2;
    if (b->dir > 0 && b->x >= 29 - 7 * b->difficulty)
        target = b->y - 1 + b->aim_error;
    b->cpu_y = bat_position(b->cpu_y + (target > b->cpu_y) - (target < b->cpu_y));
}

static bool bat_hit(d1_ball_t *b, int top)
{
    if (b->y + BALL <= top || b->y >= top + BAT_H) return false;
    // Measure centre difference in half-rows. Edge shots are the steepest.
    int offset = 2 * (b->y - top) + BALL - BAT_H;
    b->slope = offset + (offset < 0 ? -1 : 1);
    b->fraction = 0;
    b->dir = -b->dir;
    if (b->rally < 20) ++b->rally;
    if (!b->bricks && b->dir > 0) cpu_aim(b);
    return true;
}

static bool brick_hit(d1_ball_t *b, int x, int y)
{
    if (x + BALL <= BRICK_X) return false;
    // A 2x2 ball in a 4x4 grid can only touch nearby 3x2 tiles.
    for (unsigned row = 0; row < ROWS; ++row) {
        int top = BRICK_Y + 4 * (int)row;
        if (y + BALL <= top || y >= top + 2) continue;
        for (unsigned col = 0; col < COLS; ++col) {
            int left = BRICK_X + 4 * (int)col;
            if (x + BALL <= left || x >= left + 3) continue;
            uint32_t mask = 1u << (row * COLS + col);
            if (!(b->wall & mask)) continue;
            b->wall &= ~mask;
            ++b->score;
            if (!b->wall) {
                if (b->level == LEVELS) b->result = 1;
                else {
                    ++b->level;
                    new_wall(b);
                }
            }
            return true;
        }
    }
    return false;
}

static void miss(d1_ball_t *b)
{
    if (b->bricks) {
        if (--b->lives == 0) b->result = 2;
    } else if (b->dir < 0) {
        if (++b->rival == POINTS) b->result = 2;
    } else {
        if (++b->score == POINTS) b->result = 1;
    }
    if (!b->result) serve(b);
}

// Split each one-column step into independent axes. At most one pixel per
// axis is traversed before testing for contact, even on a delayed frame.
static void advance(d1_ball_t *b)
{
    int nx = b->x + b->dir;
    if (nx < 0 || (nx > 48 - BALL && !b->bricks)) {
        miss(b);
        return;
    }
    if (b->dir < 0 && nx == PLAYER_X && bat_hit(b, b->player_y)) return;
    if (!b->bricks && b->dir > 0 && nx == CPU_X - BALL + 1 && bat_hit(b, b->cpu_y)) return;
    if (nx > 48 - BALL || (b->bricks && brick_hit(b, nx, b->y))) {
        if (b->serving || b->result) return;
        b->dir = -b->dir;
    } else b->x = (uint8_t)nx;

    b->fraction += b->slope < 0 ? -b->slope : b->slope;
    if (b->fraction < 8) return;
    b->fraction -= 8;
    int ny = b->y + (b->slope > 0 ? 1 : -1);
    if (ny < 0 || ny > BALL_MAX) {
        b->slope = -b->slope;
        ny = b->y + (b->slope > 0 ? 1 : -1);
    }
    if (b->bricks && brick_hit(b, b->x, ny)) b->slope = -b->slope;
    else b->y = (uint8_t)ny;
}

uint8_t d1_ball_step(d1_ball_t *b, uint32_t dt_ms, uint8_t buttons, uint8_t pressed)
{
    if (b->result) return b->result;
    if (dt_ms > 60) dt_ms = 60;
    if (b->difficulty > 2) b->difficulty = 2;
    int move = move_player(b, dt_ms, buttons, pressed);
    if (b->serving) {
        b->y = b->player_y + 1;
        if (pressed & D1_STADIA_A) {
            b->serving = false;
            b->slope = move ? move * 5 : (next_random(b) & 1) ? 3 : -3;
            if (!b->bricks) cpu_aim(b);
        }
        return 0;
    }
    if (!b->bricks) move_cpu(b, dt_ms);
    unsigned interval = b->bricks ? 56 - 7 * b->level : 52 - b->rally;
    b->ball_ms += dt_ms;
    while (b->ball_ms >= interval) {
        b->ball_ms -= interval;
        advance(b);
        if (b->serving || b->result) break;
    }
    return b->result;
}

void d1_ball_draw(const d1_ball_t *b, uint8_t frame[96])
{
    memset(frame, 0, 96);
    gi_box(frame, PLAYER_X, b->player_y, 1, BAT_H);
    gi_box(frame, b->x, b->y, BALL, BALL);
    if (b->bricks) {
        for (unsigned j = 0; j < ROWS * COLS; ++j) {
            if (b->wall & (1u << j))
                gi_box(frame, BRICK_X + 4 * (j % COLS), BRICK_Y + 4 * (j / COLS), 3, 2);
        }
        if (b->serving) {
            gi_text(frame, 7, 1, "L");
            gi_num(frame, 11, 1, b->level);
            gi_num(frame, 18, 1, b->score);
            gi_text(frame, 7, 10, "A");
            for (unsigned i = 0; i < b->lives; ++i) gi_box(frame, 14 + 4 * i, 11, 2, 2);
        }
    } else {
        gi_box(frame, CPU_X, b->cpu_y, 1, BAT_H);
        if (b->serving) {
            gi_num(frame, 18, 2, b->score);
            gi_text(frame, 22, 2, ":");
            gi_num(frame, 26, 2, b->rival);
            gi_text(frame, 22, 9, "A");
        } else {
            for (int y = 1; y < 16; y += 3) gi_box(frame, 23, y, 1, 1);
        }
    }
}
