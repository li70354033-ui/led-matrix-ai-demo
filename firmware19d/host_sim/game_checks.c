// Exercise the real launcher and all four cores through the Stadia button API.
#include "d1_game.h"
#include "d1_stadia.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint16_t initial[D1_GAME_COUNT] = {3, 2, 8, 120};
static const char *const names[] = {"snake", "pong", "brick", "race"};
static uint32_t now;

static void tick(d1_game_t *g, uint8_t keys)
{
    now += 20;
    d1_game_tick(g, now, true, keys);
}

static void tap(d1_game_t *g, uint8_t key)
{
    tick(g, key);
    tick(g, 0);
}

static void check_frame(const d1_game_t *g)
{
    uint8_t storage[98], blank[96] = {0}, second[96] = {0};
    memset(storage, 0xff, sizeof(storage));
    d1_game_draw(g, now, storage + 1);
    d1_game_draw(g, now, second);
    assert(storage[0] == 0xff && storage[97] == 0xff);
    assert(!memcmp(storage + 1, second, 96) && memcmp(blank, second, 96));
}

static void open_game(d1_game_t *g, unsigned id)
{
    d1_game_init(g, initial, 818);
    tick(g, 0);
    for (unsigned i = 0; i < id; ++i) tap(g, D1_STADIA_RIGHT);
    assert(g->id == id && g->phase == D1_G_HUB);
    tick(g, D1_STADIA_A);
    assert(g->phase == D1_G_PLAY && !d1_game_finished(g));
    assert(!strcmp(d1_game_state(g), "play"));
    assert(!strcmp(d1_game_screen(g), names[id]));
    if (id == D1_GAME_SNAKE) assert(g->snake.phase == D1_SNAKE_PLAY);
    else if (id == D1_GAME_RACE) assert(g->race.started);
    else assert(!g->ball.serving && g->ball.bricks == (id == D1_GAME_BRICK));
    check_frame(g);
}

static void menu(void)
{
    d1_game_t g;
    d1_game_init(&g, initial, 0);
    assert(!strcmp(d1_game_state(&g), "find"));
    check_frame(&g);
    tick(&g, D1_STADIA_A);
    tick(&g, D1_STADIA_LEFT);
    assert(g.phase == D1_G_HUB && g.id == D1_GAME_SNAKE && g.need_neutral);
    tick(&g, 0);
    assert(!strcmp(d1_game_state(&g), "ready"));
    assert(!strcmp(d1_game_screen(&g), "games"));
    tap(&g, D1_STADIA_A | D1_STADIA_RIGHT);
    tap(&g, D1_STADIA_LEFT | D1_STADIA_RIGHT);
    tap(&g, D1_STADIA_DOWN);
    assert(g.phase == D1_G_HUB && g.difficulty == 1 && g.id == D1_GAME_SNAKE);
    uint8_t frames[D1_GAME_COUNT][96];
    for (unsigned i = 0; i < D1_GAME_COUNT; ++i) {
        assert(g.id == i && !strcmp(d1_game_name(&g), names[i]));
        assert(!d1_game_score(&g));
        d1_game_draw(&g, 100, frames[i]);
        for (unsigned j = 0; j < i; ++j) assert(memcmp(frames[i], frames[j], 96));
        tick(&g, D1_STADIA_RIGHT);
        tick(&g, D1_STADIA_RIGHT);
        tick(&g, 0);
        assert(g.id == (i+1) % D1_GAME_COUNT);
    }
    tap(&g, D1_STADIA_LEFT);
    assert(g.id == D1_GAME_RACE);
    tap(&g, D1_STADIA_RIGHT);
    tap(&g, D1_STADIA_RIGHT);
    assert(g.id == D1_GAME_PONG);
    tap(&g, D1_STADIA_DOWN);
    tap(&g, D1_STADIA_DOWN);
    assert(!g.difficulty);
    for (int i = 0; i < 3; ++i) tap(&g, D1_STADIA_UP);
    assert(g.difficulty == 2);
    tap(&g, D1_STADIA_A);
    assert(g.ball.difficulty == 2);
}

static void interruption(unsigned id)
{
    d1_game_t g;
    open_game(&g, id);
    for (int i = 0; i < 20; ++i) tick(&g, 0);
    uint16_t score = d1_game_score(&g);
    tick(&g, D1_STADIA_MENU);
    tick(&g, D1_STADIA_MENU);
    tick(&g, D1_STADIA_A);
    assert(g.phase == D1_G_PAUSED && !strcmp(d1_game_state(&g), "pause"));
    check_frame(&g);
    tick(&g, 0);
    tick(&g, D1_STADIA_A);
    assert(g.phase == D1_G_PLAY && d1_game_score(&g) == score);
    d1_game_tick(&g, now + 10, false, D1_STADIA_A);
    assert(!g.linked && !strcmp(d1_game_state(&g), "lost"));
    check_frame(&g);
    now += 120000;
    tick(&g, D1_STADIA_A);
    tick(&g, D1_STADIA_UP);
    assert(g.linked && g.need_neutral && !strcmp(d1_game_state(&g), "pause"));
    tick(&g, 0);
    tick(&g, D1_STADIA_A);
    assert(g.phase == D1_G_PLAY && d1_game_score(&g) == score && g.last_ms == now);
    if (id == D1_GAME_SNAKE) assert(g.snake.phase == D1_SNAKE_PLAY);
    d1_game_pause(&g); // Side button or system handoff.
    assert(g.phase == D1_G_PAUSED && g.need_neutral);
    tick(&g, 0);
    tap(&g, D1_STADIA_MENU);
    assert(g.phase == D1_G_HUB && g.id == id && !d1_game_score(&g));
    assert(!memcmp(g.best, initial, sizeof(initial)));
}

static void scores(void)
{
    d1_game_t g;
    open_game(&g, D1_GAME_SNAKE);
    g.snake.food = (uint8_t)(g.snake.cells[2] + 1);
    now += D1_SNAKE_STEP_MS - 20;
    tick(&g, 0);
    assert(d1_game_score(&g) == 4 && g.best[D1_GAME_SNAKE] == 3);
    g.snake.food = 0;
    for (int i = 0; i < 150 && !d1_game_finished(&g); ++i) tick(&g, 0);
    assert(!strcmp(d1_game_state(&g), "over") && g.best[D1_GAME_SNAKE] == 4);
    check_frame(&g);
    tick(&g, D1_STADIA_A); // A held across a result is not a new launch.
    assert(d1_game_finished(&g));
    tick(&g, 0);
    tap(&g, D1_STADIA_A);
    assert(g.phase == D1_G_PLAY && g.snake.length == 3 && g.snake.best == 4);
    tap(&g, D1_STADIA_MENU);
    tap(&g, D1_STADIA_MENU);
    // Inject completed ball rounds to isolate the hub's best-score handling.
    tap(&g, D1_STADIA_RIGHT);
    tap(&g, D1_STADIA_A);
    g.ball.score = 5;
    g.ball.result = 1;
    tick(&g, 0);
    assert(!strcmp(d1_game_state(&g), "won") && g.best[D1_GAME_PONG] == 5);
    check_frame(&g);
    tick(&g, 0);
    tap(&g, D1_STADIA_MENU);
    tap(&g, D1_STADIA_RIGHT);
    tap(&g, D1_STADIA_A);
    g.ball.score = 6;
    g.ball.result = 2;
    tick(&g, 0);
    assert(g.phase == D1_G_OVER && d1_game_score(&g) == 6 && g.best[D1_GAME_BRICK] == 8);
    tick(&g, 0);
    tap(&g, D1_STADIA_MENU);
    tap(&g, D1_STADIA_RIGHT);
    now = UINT32_MAX - 25;
    tick(&g, D1_STADIA_A);
    assert(g.id == D1_GAME_RACE);
    tick(&g, 0); // Millisecond counter wraps here.
    assert(g.race.fraction == 240);
    now += 40000;
    tick(&g, 0);
    assert(g.race.score == 0 && g.race.fraction == 960);
    g.race.score = D1_RACE_FINISH - 1;
    tick(&g, 0);
    assert(g.phase == D1_G_WON && d1_game_score(&g) == D1_RACE_FINISH);
    const uint16_t best[D1_GAME_COUNT] = {4, 5, 8, D1_RACE_FINISH};
    assert(!memcmp(g.best, best, sizeof(best)));
    check_frame(&g);
    now += 2000;
    check_frame(&g);
    tick(&g, 0);
    tap(&g, D1_STADIA_A);
    assert(!d1_game_score(&g) && !memcmp(g.best, best, sizeof(best)));
}

int main(void)
{
    menu();
    for (unsigned i = 0; i < D1_GAME_COUNT; ++i) interruption(i);
    scores();
    puts("Launcher, controller, pause, resume, rollover and separate scores passed.");
    return 0;
}
