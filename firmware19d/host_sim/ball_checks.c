// cc -std=c11 -I../main ball_checks.c ../main/d1_ball.c -o ball_checks
#include "d1_ball.h"
#include "d1_stadia.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t tick(d1_ball_t *b, uint32_t dt)
{
    return d1_ball_step(b, dt, 0, 0);
}

static void launch(d1_ball_t *b)
{
    assert(b->serving);
    uint8_t result = d1_ball_step(b, 20, D1_STADIA_A, D1_STADIA_A);
    assert(!b->serving && !result && b->dir == 1);
}

static bool pixel(const uint8_t *frame, int x, int y)
{
    return (frame[6*y + x/8] & (128 >> (x%8))) != 0;
}

static void serve_and_bounce(void)
{
    d1_ball_t b;
    d1_ball_init(&b, false, 0);
    assert(b.serving && b.difficulty == 1);
    d1_ball_step(&b, 20, D1_STADIA_A, 0);
    assert(b.serving); // held A cannot serve through a scene transition
    d1_ball_step(&b, 20, D1_STADIA_DOWN, D1_STADIA_DOWN);
    assert(b.player_y == 6 && b.y == 7);
    d1_ball_step(&b, 20, D1_STADIA_DOWN, 0);
    assert(b.player_y == 6);
    for (int i = 0; i < 50; ++i) d1_ball_step(&b, 20, D1_STADIA_DOWN, 0);
    assert(b.player_y == 11 && b.y == 12);
    d1_ball_step(&b, 20, D1_STADIA_DOWN | D1_STADIA_UP, D1_STADIA_UP);
    assert(b.player_y == 11);
    for (int i = 0; i < 50; ++i) d1_ball_step(&b, 20, D1_STADIA_UP, 0);
    assert(b.player_y == 0 && b.y == 1);
    launch(&b);
    assert(b.x == 3);
    tick(&b, 51);
    assert(b.x == 3);
    tick(&b, 1);
    assert(b.x == 4);
    tick(&b, UINT32_MAX);
    assert(b.x == 5); // no fast-forward after a stall
    for (int side = 0; side < 2; ++side) {
        for (int y = 0; y <= 14; ++y) {
            b.player_y = b.cpu_y = 5;
            b.cpu_ms = 100;
            b.x = side ? 44 : 2;
            b.y = (uint8_t)y;
            b.rally = 0; b.fraction = 0; b.ball_ms = 0;
            b.dir = side ? 1 : -1;
            int before = b.dir;
            tick(&b, 52);
            if (y >= 4 && y <= 9) {
                assert(b.dir == -before && b.rally == 1);
                assert(b.slope == 2 * (y-5) - 3 + (y < 7 ? -1 : 1));
            } else assert(b.dir == before && b.rally == 0);
        }
    }
    b.dir = 1;
    b.x = 5;
    b.y = 0;
    b.slope = -6;
    b.fraction = 3;
    tick(&b, 52);
    assert(b.slope == 6 && b.y == 1);
    b.y = 14;
    b.fraction = 5;
    tick(&b, 52);
    assert(b.slope == -6 && b.y == 13);
}

static void points_and_lives(void)
{
    for (int win = 0; win <= 1; ++win) {
        d1_ball_t b;
        d1_ball_init(&b, false, 123);
        for (int i = 1; i <= 5; ++i) {
            launch(&b);
            b.x = win ? 46 : 0;
            b.dir = win ? 1 : -1;
            uint8_t result = tick(&b, 60);
            assert(result == (i == 5 ? (win ? 1 : 2) : 0));
            assert(b.score == (win ? i : 0) && b.rival == (win ? 0 : i));
        }
        d1_ball_t before = b;
        assert(tick(&b, 60) == before.result && !memcmp(&b, &before, sizeof(b)));
    }
    d1_ball_t b;
    d1_ball_init(&b, true, 0);
    for (int i = 2; i >= 0; --i) {
        launch(&b);
        b.x = 0;
        b.dir = -1;
        uint8_t result = tick(&b, 60);
        assert(result == (i ? 0 : 2) && b.lives == i && b.level == 1 && !b.score);
    }
}

static void brick_faces(void)
{
    d1_ball_t b;
    d1_ball_init(&b, true, 0);
    uint8_t frame[96];
    d1_ball_draw(&b, frame);
    int count = 0;
    for (int y = 0; y < 16; y++)
        for (int x = 28; x < 48; x++) count += pixel(frame, x, y);
    assert(count == 20 * 6);
    launch(&b);
    b.x = 25; b.y = 1; b.slope = 2; b.ball_ms = 45;
    tick(&b, 60); // two physics steps, first contact on step two
    assert(b.score == 1 && b.x == 26 && b.dir == -1 && !(b.wall & 1));
    b.dir = 1; b.ball_ms = 0; b.fraction = 0;
    tick(&b, 49);
    assert(b.x == 27 && b.score == 1); // cleared brick is passable
    b.x = 27; b.y = 3; b.slope = 4; b.fraction = 6;
    tick(&b, 49);
    assert(b.x == 28 && b.y == 3 && b.dir == 1 && b.slope == -4);
    assert(b.score == 2 && !(b.wall & (1u << 5)));
    b.x = 46; b.y = 3; b.fraction = 0;
    tick(&b, 49);
    assert(b.x == 46 && b.dir == -1);
    d1_ball_init(&b, true, 11);
    for (int level = 1; level <= 3; ++level) {
        assert(b.level == level && b.wall == 0xfffffu);
        launch(&b);
        for (int i = 0; i < 20; ++i) {
            b.x = (uint8_t)(26 + (i % 5) * 4);
            b.y = (uint8_t)(1 + (i / 5) * 4);
            b.fraction = 0; b.ball_ms = 0;
            b.slope = 2; b.dir = 1;
            uint8_t result = tick(&b, 56 - 7 * level);
            assert(b.score == (level - 1) * 20 + i + 1);
            assert(result == (b.score == 60 ? 1 : 0));
            if (i != 19) assert(b.dir == -1 && !(b.wall & (1u << i)));
        }
    }
}

static void stress(void)
{
    uint32_t rng = 12;
    for (int mode = 0; mode < 4; ++mode) {
        d1_ball_t b;
        d1_ball_init(&b, mode == 3, rng);
        b.difficulty = (uint8_t)(mode % 3);
        uint8_t prev = 0;
        for (int i = 0; i < 40000; ++i) {
            rng = rng * 1664525u + 1013904223u;
            uint8_t keys = (uint8_t)(rng >> 26);
            uint8_t result = d1_ball_step(&b, rng % 61, keys, keys & ~prev);
            prev = keys;
            assert(b.x <= 46 && b.y <= 14 && b.player_y <= 11 && b.cpu_y <= 11);
            assert(b.fraction <= 7 && (b.dir == 1 || b.dir == -1));
            assert(b.slope >= -6 && b.slope <= 6);
            assert(b.result == result && result <= 2);
            if (b.bricks) {
                unsigned left = 0;
                for (uint32_t v = b.wall; v; v >>= 1) left += v & 1;
                assert(b.level >= 1 && b.level <= 3 && b.score + left == 20u * b.level);
            } else assert(b.score <= 5 && b.rival <= 5);
            uint8_t frame[98];
            memset(frame, 0x55, sizeof(frame));
            d1_ball_draw(&b, frame + 1);
            assert(frame[0] == 0x55 && frame[97] == 0x55);
            assert(pixel(frame + 1, b.x, b.y) && pixel(frame + 1, b.x+1, b.y+1));
            if (result) {
                d1_ball_init(&b, mode == 3, rng);
                b.difficulty = (uint8_t)(mode % 3);
            }
        }
    }
}

int main(void)
{
    serve_and_bounce();
    points_and_lives();
    brick_faces();
    stress();
    puts("Ball checks passed: serves, rebounds, points, lives, 60 bricks, 160000 ticks");
    return 0;
}
