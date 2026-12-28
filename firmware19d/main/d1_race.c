#include "d1_race.h"
#include "d1_game_ink.h"
#include "d1_stadia.h"
#include <string.h>

enum {
    RACE_X = 3, RACE_WIDTH = 6, RACE_TRAFFIC = 5,
    RACE_GAP = (48 + RACE_TRAFFIC - 1) / 2,
    RACE_CRASH_MS = 450
};

void d1_race_init(d1_race_t *r, uint32_t seed)
{
    memset(r, 0, sizeof(*r));
    r->lane = 1;
    r->rng = seed;
    r->x[0] = 37;
    r->blocked[0] = 2; // The first car always teaches a single lane change.
    r->x[1] = r->x[0] + RACE_GAP;
}

static uint8_t race_traffic(d1_race_t *r, uint8_t previous)
{
    // Keep the finish stripe separate from the last group of cars.
    if (D1_RACE_FINISH - r->score <= 48) return 0;
    r->rng = r->rng * 1664525u + 1013904223u;
    unsigned lane = (r->rng >> 8) % 3;
    bool pair = r->score >= 600 || (r->score >= 100 && (r->rng >> 31));
    uint8_t mask = pair ? 7 : 0;
    if ((mask ^ (1u << lane)) == previous) lane = (lane + 1) % 3;
    return (uint8_t)(mask ^ (1u << lane));
}

static bool race_hit(const d1_race_t *r)
{
    for (int i = 0; i < 2; ++i) {
        if ((r->blocked[i] & (1u << r->lane)) &&
            r->x[i] < RACE_X + RACE_WIDTH && r->x[i] + RACE_TRAFFIC > RACE_X)
            return true;
    }
    return false;
}

uint8_t d1_race_step(d1_race_t *r, uint32_t dt_ms, uint8_t buttons, uint8_t pressed)
{
    if (dt_ms > 60) dt_ms = 60; // No fast-forward after a stall.
    if (r->crashed) {
        if (r->crash_ms < RACE_CRASH_MS) r->crash_ms += (uint16_t)dt_ms;
        return r->crash_ms >= RACE_CRASH_MS ? 2 : 0;
    }
    if (r->score == D1_RACE_FINISH) return 1;
    if (!r->started) {
        if (pressed & D1_STADIA_A) r->started = true;
        return 0;
    }

    int direction = buttons & (D1_STADIA_UP | D1_STADIA_DOWN);
    if (direction == D1_STADIA_UP && (pressed & D1_STADIA_UP) && r->lane > 0)
        --r->lane;
    if (direction == D1_STADIA_DOWN && (pressed & D1_STADIA_DOWN) && r->lane < 2)
        ++r->lane;
    // Changing into traffic also counts, even without a horizontal step.
    r->crashed = race_hit(r);
    unsigned speed = r->score >= 600 ? 24 : 12 + 2 * (r->score / 100);
    r->fraction += (uint16_t)(dt_ms * speed);
    while (!r->crashed && r->fraction >= 1000) {
        r->fraction -= 1000;
        for (int i = 0; i < 2; ++i) {
            // Groups are 26 columns apart. At most 10 columns overlap the
            // player, leaving 16 free steps (>= 667 ms at top speed).
            if (--r->x[i] <= -RACE_TRAFFIC) r->x[i] = 47;
            if (r->x[i] == 47) r->blocked[i] = race_traffic(r, r->blocked[1-i]);
        }
        r->crashed = race_hit(r);
        if (!r->crashed && ++r->score == D1_RACE_FINISH) return 1;
    }
    return 0;
}

void d1_race_draw(const d1_race_t *r, uint8_t frame[96])
{
    memset(frame, 0, 96);
    for (int x = -(int)(r->score % 7); x < 48; x += 7) {
        if (!r->started && x >= 14 && x <= 31) continue;
        gi_box(frame, x, 4, 3, 1);
        gi_box(frame, x, 10, 3, 1);
    }
    if (!r->started) gi_text(frame, 16, 5, "A GO");
    int finish = RACE_X + RACE_WIDTH + D1_RACE_FINISH - r->score;
    if (finish < 48) {
        for (int y = 0; y < 16; ++y) gi_pixel(frame, finish + (y & 1), y);
    }
    for (int i = 0; i < 2; ++i) {
        for (int lane = 0; lane < 3; ++lane) {
            if (!(r->blocked[i] & (1u << lane))) continue;
            gi_box(frame, r->x[i] + 1, lane * 6, RACE_TRAFFIC - 2, 3);
            gi_box(frame, r->x[i], lane * 6 + 1, RACE_TRAFFIC, 1);
        }
    }
    int y = r->lane * 6;
    if (r->crashed) {
        // Replace the overlap with a pulsing cross at the impact point.
        for (int j = y; j < y + 3; ++j) {
            frame[j*6] = 0;
            frame[j*6+1] &= 0x07;
        }
        if ((r->crash_ms / 110) % 2 == 0) {
            gi_box(frame, RACE_X + 2, y + 1, 2, 1);
            for (int j = y; j < y + 3; j += 2) {
                gi_box(frame, RACE_X, j, 2, 1);
                gi_box(frame, RACE_X + 4, j, 2, 1);
            }
        }
    } else {
        gi_box(frame, RACE_X + 1, y, RACE_WIDTH - 2, 1);
        gi_box(frame, RACE_X, y + 1, 2, 1);
        gi_box(frame, RACE_X + RACE_WIDTH - 2, y + 1, 2, 1);
        gi_box(frame, RACE_X + 1, y + 2, RACE_WIDTH - 2, 1);
    }
}
