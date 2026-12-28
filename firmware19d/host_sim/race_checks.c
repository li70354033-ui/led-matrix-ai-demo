// Build with main/d1_race.c and assertions enabled. No board or BLE required.
#include "d1_race.h"
#include "d1_stadia.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void start(d1_race_t *r, uint32_t seed)
{
    d1_race_init(r, seed);
    assert(!r->started && !r->score && r->lane == 1);
    assert(!d1_race_step(r, 60, D1_STADIA_A, 0));
    assert(!r->started);
    assert(!d1_race_step(r, 60, D1_STADIA_A, D1_STADIA_A));
    assert(r->started && !r->score && !r->fraction);
}

static void check_input(void)
{
    d1_race_t r;
    start(&r, 0);
    const uint8_t u = D1_STADIA_UP, d = D1_STADIA_DOWN;
    d1_race_step(&r, 0, u | d, u);
    assert(r.lane == 1);
    d1_race_step(&r, 0, u, u);
    assert(r.lane == 0);
    d1_race_step(&r, 0, 0, 0);
    d1_race_step(&r, 0, u, u);
    assert(r.lane == 0);
    d1_race_step(&r, 0, d, d);
    for (int i = 0; i < 100; ++i) d1_race_step(&r, 0, d, 0);
    assert(r.lane == 1 && r.score == 0);
    d1_race_step(&r, 0, 0, 0);
    d1_race_step(&r, 0, d, d);
    d1_race_step(&r, 0, 0, 0);
    d1_race_step(&r, 0, d, d);
    assert(r.lane == 2);
    d1_race_step(&r, UINT32_MAX, 0, 0);
    assert(r.score == 0 && r.fraction == 720);
    for (int i = 0; i < 47; ++i) d1_race_step(&r, 20, 0, 0);
    assert(r.score == 12 && !r.fraction);
    r.score = 600;
    for (int i = 0; i < 50; ++i) d1_race_step(&r, 20, 0, 0);
    assert(r.score == 624 && !r.fraction);
}

static int lit(const uint8_t *frame, int x, int y)
{
    return (frame[y*6 + x/8] >> (7-(x%8))) & 1;
}

static void check_frame(const d1_race_t *r)
{
    uint8_t storage[98], other[96] = {0};
    memset(storage, 0xff, sizeof(storage));
    d1_race_draw(r, storage+1);
    d1_race_draw(r, other);
    assert(storage[0] == 0xff && storage[97] == 0xff);
    assert(!memcmp(storage+1, other, sizeof(other)));
    if (!r->crashed) {
        int y = 6 * r->lane + 1;
        assert(lit(other,3,y) && !lit(other,5,y) && lit(other,8,y));
    }
}

static void check_hits(void)
{
    d1_race_t r;
    d1_race_init(&r, 1);
    check_frame(&r);
    start(&r, 0);
    for (int i = 0; i < 120; ++i)
        assert(!d1_race_step(&r, 20, 0, 0));
    assert(!r.crashed && r.x[0] == 9 && r.score == 28);
    // One tick could move two columns but must stop on the first contact.
    r.score = 600;
    assert(!d1_race_step(&r, 60, 0, 0));
    assert(r.crashed && r.x[0] == 8 && r.score == 600);
    for (int i = 0; i < 7; ++i) {
        assert(!d1_race_step(&r, 60, D1_STADIA_A, D1_STADIA_A));
        check_frame(&r);
    }
    assert(!d1_race_step(&r, 29, 0, 0));
    assert(d1_race_step(&r, 1, 0, 0) == 2);
    assert(d1_race_step(&r, 60, 0, 0) == 2 && r.score == 600);

    start(&r, 2);
    r.lane = 0;
    r.x[0] = -1; // Tail of the centre car is still beside the player.
    d1_race_step(&r, 0, D1_STADIA_DOWN, D1_STADIA_DOWN);
    assert(r.crashed && !r.score);
    start(&r, 2);
    r.lane = 0;
    r.x[0] = -2;
    d1_race_step(&r, 0, D1_STADIA_DOWN, D1_STADIA_DOWN);
    assert(!r.crashed && r.lane == 1);
}

// A conservative driver reacts only after the closest car is within
// 11 columns of the player's nose. It inserts a release between taps.
static void drive(uint32_t seed)
{
    d1_race_t r;
    start(&r, seed);
    int previous = 0;
    unsigned pairs = 0;
    for (unsigned j = 0; j < 8000; ++j) {
        assert(r.lane < 3 && r.fraction < 1000);
        int separation = r.x[0] - r.x[1];
        assert(separation == 26 || separation == -26);
        for (int i = 0; i < 2; ++i) {
            assert(r.x[i] >= -4 && r.x[i] <= 63 && r.blocked[i] < 7);
            if (r.x[i] < 48 && r.score < 950) assert(r.blocked[i]);
            if (r.blocked[i] & (r.blocked[i]-1)) ++pairs;
        }
        int input = 0;
        for (int i = 0; i < 2; ++i) {
            if (previous || r.x[i] > 19 || r.x[i] <= 8) continue;
            if (r.blocked[i] & (1u << r.lane)) {
                int open = 0;
                while (r.blocked[i] & (1u << open)) ++open;
                input = open > r.lane ? D1_STADIA_DOWN : D1_STADIA_UP;
            }
        }
        previous = input;
        unsigned dt = (seed % 2) ? 60 : (5 + (j * 17 + seed) % 56);
        unsigned score = r.score;
        uint8_t outcome = d1_race_step(&r, dt, (uint8_t)input, (uint8_t)input);
        assert(!r.crashed && r.score >= score && r.score <= score + 2);
        if (!(j % 11)) check_frame(&r);
        if (outcome) {
            assert(outcome == 1 && r.score == D1_RACE_FINISH && pairs);
            assert(d1_race_step(&r, 60, D1_STADIA_A, D1_STADIA_A) == 1);
            check_frame(&r);
            return;
        }
    }
    assert(0 && "finish not reached");
}

int main(void)
{
    check_input();
    check_hits();
    for (unsigned i = 0; i < 512; ++i) drive(i);
    puts("Race input, motion, collision, rendering and 512 full courses passed.");
    return 0;
}
