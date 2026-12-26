#include "d1_snake.h"
#include <string.h>

enum { UP, RIGHT, DOWN, LEFT };
enum { DIRS = 15, PLAY_KEY = 16, MENU_KEY = 32 };

void d1_snake_init(d1_snake_t *g, uint8_t best, uint32_t seed)
{
    memset(g, 0, sizeof(*g));
    g->best = (best >= 3 && best <= D1_SNAKE_CAPACITY) ? best : 0;
    g->rng = seed ? seed : 0x600dbeefu;
    g->phase = D1_SNAKE_FIND;
    g->need_neutral = true;
}

const char *d1_snake_state(const d1_snake_t *g)
{
    static const char *const states[] = {"find", "ready", "play", "pause", "lost", "over", "won"};
    return states[g->phase];
}

bool d1_snake_finished(const d1_snake_t *g)
{
    return g->phase == D1_SNAKE_OVER || g->phase == D1_SNAKE_WON;
}

static void snake_clear_keys(d1_snake_t *g)
{
    g->previous = 0;
    g->pending = 0;
    g->need_neutral = true;
}

void d1_snake_pause(d1_snake_t *g)
{
    if (g->phase == D1_SNAKE_PLAY) g->phase = D1_SNAKE_PAUSE;
    g->require_a = true;
    snake_clear_keys(g);
}

static void snake_finish(d1_snake_t *g, d1_snake_phase_t result)
{
    if (g->length > g->best) g->best = g->length;
    g->phase = result;
    snake_clear_keys(g);
}

// Rank the free cells instead of retrying random coordinates on a full board.
// The caller handles a win before the free count can reach zero.
static void snake_spawn(d1_snake_t *g)
{
    uint16_t occupied[D1_SNAKE_HEIGHT] = {0};
    for (unsigned i = 0; i < g->length; ++i) {
        unsigned cell = g->cells[i];
        occupied[cell >> 4] |= (uint16_t)(1u << (cell & 15));
    }
    uint32_t x = g->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g->rng = x;
    unsigned rank = x % (D1_SNAKE_CAPACITY - g->length);
    for (unsigned i = 0; i < D1_SNAKE_CAPACITY; ++i) {
        if ((occupied[i >> 4] & (1u << (i & 15))) == 0 && rank-- == 0) {
            g->food = (uint8_t)i;
            return;
        }
    }
}

static void snake_begin(d1_snake_t *g)
{
    g->length = 3;
    g->heading = RIGHT;
    for (unsigned i = 0; i < 3; ++i) g->cells[i] = (uint8_t)(4 * D1_SNAKE_WIDTH + 4 + i);
    snake_spawn(g);
}

static void snake_turn(d1_snake_t *g, uint8_t held, uint8_t pressed)
{
    // Ignore contradictory reports and two fresh axes with no ordering.
    if ((held & 5) == 5 || (held & 10) == 10 || !pressed ||
        (pressed & (pressed - 1)) || g->pending == 2) return;
    uint8_t d = pressed == 1 ? UP : pressed == 2 ? RIGHT : pressed == 4 ? DOWN : LEFT;
    uint8_t last = g->pending ? g->turns[g->pending-1] : g->heading;
    if ((last ^ d) & 1) g->turns[g->pending++] = d; // only perpendicular turns
}

static void snake_step(d1_snake_t *g)
{
    if (g->pending) {
        g->heading = g->turns[0];
        if (--g->pending) g->turns[0] = g->turns[1];
    }
    int head = g->cells[g->length - 1];
    int col = (head & 15) + (g->heading == RIGHT) - (g->heading == LEFT);
    int row = (head >> 4) + (g->heading == DOWN) - (g->heading == UP);
    if (col < 0 || col >= D1_SNAKE_WIDTH || row < 0 || row >= D1_SNAKE_HEIGHT) {
        snake_finish(g, D1_SNAKE_OVER);
        return;
    }
    uint8_t next = (uint8_t)(row * D1_SNAKE_WIDTH + col);
    bool grew = next == g->food;
    // A non-growing move releases the tail simultaneously with head movement.
    for (unsigned i = grew ? 0 : 1; i < g->length; ++i) {
        if (g->cells[i] == next) {
            snake_finish(g, D1_SNAKE_OVER);
            return;
        }
    }
    if (grew) {
        g->cells[g->length++] = next;
        if (g->length == D1_SNAKE_CAPACITY) snake_finish(g, D1_SNAKE_WON);
        else snake_spawn(g);
    } else {
        memmove(g->cells, g->cells + 1, g->length - 1);
        g->cells[g->length - 1] = next;
    }
}

void d1_snake_tick(d1_snake_t *g, uint32_t now_ms, bool connected, uint8_t buttons)
{
    if (!connected) {
        if (g->phase == D1_SNAKE_PLAY || g->phase == D1_SNAKE_PAUSE)
            g->phase = D1_SNAKE_LOST;
        else if (g->phase == D1_SNAKE_READY) g->phase = D1_SNAKE_FIND;
        g->linked = false;
        g->require_a = true;
        snake_clear_keys(g);
        return;
    }
    g->linked = true;
    if (g->phase == D1_SNAKE_FIND) g->phase = D1_SNAKE_READY;
    if (g->phase == D1_SNAKE_LOST) g->phase = D1_SNAKE_PAUSE;

    buttons &= DIRS | PLAY_KEY | MENU_KEY;
    if (g->need_neutral) {
        if (!buttons) g->need_neutral = false;
        return;
    }
    uint8_t rising = (uint8_t)(buttons & ~g->previous);
    g->previous = buttons;
    if (g->phase != D1_SNAKE_PLAY) {
        bool menu_resume = g->phase == D1_SNAKE_PAUSE && !g->require_a && (rising & MENU_KEY);
        if ((rising & PLAY_KEY) || menu_resume) {
            if (g->phase != D1_SNAKE_PAUSE) snake_begin(g);
            g->phase = D1_SNAKE_PLAY;
            g->require_a = false;
            g->pending = 0;
            g->step_ms = now_ms;
        }
        return;
    }
    if (rising & MENU_KEY) {
        g->phase = D1_SNAKE_PAUSE;
        snake_clear_keys(g);
        return;
    }
    snake_turn(g, buttons & DIRS, rising & DIRS);
    uint32_t elapsed = now_ms - g->step_ms; // wrap-safe for monotonic millisecond ticks
    if (elapsed >= D1_SNAKE_STEP_MS) {
        // Tolerate normal task jitter but never fast-forward after a stall.
        g->step_ms = elapsed <= D1_SNAKE_STEP_MS + 35 ? g->step_ms + D1_SNAKE_STEP_MS : now_ms;
        snake_step(g);
    }
}

// Display layout A: columns 0..31 for play, 32 dark, 33..47 for HUD.
// Each logical row is six bytes in the same MSB-first order as the scanner.
static void snake_dot(uint8_t out[96], unsigned x, unsigned y)
{
    out[y * 6 + x / 8] |= (uint8_t)(0x80u >> (x & 7));
}

static void snake_stamp(uint8_t out[96], unsigned x, unsigned y, unsigned width, unsigned height,
                  const uint8_t *rows)
{
    for (unsigned j = 0; j < height; ++j)
        for (unsigned i = 0; i < width; ++i)
            if (rows[j] & (1u << (width - i - 1))) snake_dot(out,x+i,y+j);
}

static void snake_number(uint8_t out[96], unsigned y, unsigned value)
{
    static const uint8_t normal[10][7] = {
        {6,9,9,9,9,9,6},{2,6,2,2,2,2,7},{6,9,1,2,4,8,15},{14,1,1,6,1,1,14},
        {2,6,10,10,15,2,2},{15,8,8,14,1,1,14},{6,8,8,14,9,9,6},
        {15,1,1,2,2,4,4},{6,9,9,6,9,9,6},{6,9,9,7,1,1,6}
    };
    static const uint8_t narrow[10][7] = {
        {2,5,5,5,5,5,2},{2,6,2,2,2,2,7},{6,1,1,2,4,4,7},{6,1,1,2,1,1,6},
        {1,3,5,5,7,1,1},{7,4,4,6,1,1,6},{3,4,4,6,5,5,2},
        {7,1,1,2,2,4,4},{2,5,5,2,5,5,2},{2,5,5,3,1,1,6}
    };
    if (value < 100) {
        snake_stamp(out,39,y,4,7,normal[value/10]);
        snake_stamp(out,44,y,4,7,normal[value%10]);
    } else {
        for (unsigned j=0; j<7; ++j) snake_dot(out,39,y+j);
        snake_stamp(out,41,y,3,7,narrow[value/10%10]);
        snake_stamp(out,45,y,3,7,narrow[value%10]);
    }
}

static void snake_draw_pad(uint8_t out[96], bool ready, bool light)
{
    static const uint16_t icon[] = {0x3e7c,0x4182,0x9005,0xb811,0x9001,0x87e1,0x8811,0x700e};
    for (unsigned j=0; j<8; ++j)
        for (unsigned x=0; x<16; ++x)
            if (icon[j] & (0x8000u >> x)) snake_dot(out,8+x,2+j);
    if (ready) {
        // A single letter A below the gamepad prompts the first start.
        static const uint8_t letter[] = {6,9,15,9,9};
        snake_stamp(out,14,11,4,5,letter);
    } else {
        for (unsigned i=0; i<(light ? 3u : 2u); ++i) {
            unsigned x = 11 + i * 4;
            snake_dot(out,x,12); snake_dot(out,x+1,12); snake_dot(out,x,13); snake_dot(out,x+1,13);
        }
    }
}

static void snake_draw_pause(uint8_t out[96])
{
    for (unsigned y=3; y<=12; ++y)
        for (unsigned i=0; i<4; ++i) {snake_dot(out,11+i,y); snake_dot(out,17+i,y);}
    for (unsigned i=0; i<3; ++i) {
        snake_dot(out,1+i,1); snake_dot(out,30-i,1); snake_dot(out,1+i,14); snake_dot(out,30-i,14);
        snake_dot(out,1,1+i); snake_dot(out,30,1+i); snake_dot(out,1,14-i); snake_dot(out,30,14-i);
    }
}

static void snake_draw_result(uint8_t out[96], bool win)
{
    static const uint8_t words[2][3][7] = {
        {{31,16,16,30,16,16,31},{17,25,25,21,19,19,17},{30,17,17,17,17,17,30}},
        {{17,17,17,21,21,21,10},{31,4,4,4,4,4,31},{17,25,25,21,19,19,17}}
    };
    for (unsigned i=0; i<3; ++i) snake_stamp(out,6+7*i,4,5,7,words[win][i]);
    if (win) {
        static const uint8_t star[] = {2,7,2};
        snake_stamp(out,1,1,3,3,star); snake_stamp(out,28,1,3,3,star);
        snake_stamp(out,1,12,3,3,star); snake_stamp(out,28,12,3,3,star);
    }
}

static void snake_tile(uint8_t out[96], uint8_t cell, int omit)
{
    unsigned x = 2u * (cell & 15), y = 2u * (cell >> 4);
    for (int i=0; i<4; ++i)
        if (i != omit) snake_dot(out, x+(i & 1), y+(i >> 1));
}

void d1_snake_draw(const d1_snake_t *g, uint32_t now_ms, uint8_t out[96])
{
    static const uint8_t bt[] = {4,22,13,6,13,22,4};
    static const uint8_t cross[] = {0,17,10,4,10,17,0};
    static const uint8_t cup[] = {31,21,21,14,4,4,14};
    static const int8_t notch[] = {3,2,0,1}; // trailing corner by heading
    bool light = ((now_ms / D1_SNAKE_BLINK_MS) & 1u) == 0;
    memset(out,0,96);
    if (g->phase == D1_SNAKE_FIND || g->phase == D1_SNAKE_READY)
        snake_draw_pad(out, g->phase == D1_SNAKE_READY, light);
    else if (g->phase == D1_SNAKE_PLAY) {
        for (unsigned i=0; i<g->length; ++i)
            snake_tile(out,g->cells[i],i+1 == g->length ? notch[g->heading] : -1);
        if (light) snake_tile(out,g->food,-1);
    } else if (d1_snake_finished(g)) snake_draw_result(out,g->phase == D1_SNAKE_WON);
    else snake_draw_pause(out);

    if (g->linked || (g->phase == D1_SNAKE_FIND && light)) snake_stamp(out,33,0,5,7,bt);
    else if (g->phase != D1_SNAKE_FIND) snake_stamp(out,33,0,5,7,cross);
    snake_stamp(out,33,9,5,7,cup);
    snake_number(out,0,g->length);
    snake_number(out,9,g->best);
}
