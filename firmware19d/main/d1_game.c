#include "d1_game.h"
#include "d1_stadia.h"
#include "d1_game_ink.h"
#include <string.h>

void d1_game_init(d1_game_t *g, const uint16_t best[D1_GAME_COUNT], uint32_t seed)
{
    memset(g, 0, sizeof(*g));
    memcpy(g->best, best, sizeof(g->best));
    g->seed = seed;
    g->difficulty = 1;
    g->need_neutral = true;
}

const char *d1_game_name(const d1_game_t *g)
{
    static const char *const names[] = {"snake", "pong", "brick", "race"};
    return names[g->id];
}

const char *d1_game_screen(const d1_game_t *g)
{
    return g->phase == D1_G_HUB ? "games" : d1_game_name(g);
}

bool d1_game_finished(const d1_game_t *g)
{
    return g->phase == D1_G_WON || g->phase == D1_G_OVER;
}

const char *d1_game_state(const d1_game_t *g)
{
    if (g->phase == D1_G_HUB) return g->linked ? "ready" : "find";
    if (g->phase == D1_G_PAUSED) return g->linked ? "pause" : "lost";
    if (g->phase == D1_G_PLAY) return "play";
    return g->phase == D1_G_WON ? "won" : "over";
}

uint16_t d1_game_score(const d1_game_t *g)
{
    if (g->phase == D1_G_HUB) return 0;
    if (g->id == D1_GAME_SNAKE) return g->snake.length;
    if (g->id == D1_GAME_RACE) return g->race.score;
    return g->ball.score;
}

static void release_keys(d1_game_t *g)
{
    g->previous = 0;
    g->need_neutral = true;
}

void d1_game_pause(d1_game_t *g)
{
    if (g->phase == D1_G_PLAY) {
        g->phase = D1_G_PAUSED;
        if (g->id == D1_GAME_SNAKE) d1_snake_pause(&g->snake);
    }
    release_keys(g);
}

static void start_or_resume(d1_game_t *g, uint32_t now)
{
    if (g->phase != D1_G_PAUSED) {
        g->seed = g->seed * 1664525u + 1013904223u + now;
        if (g->id == D1_GAME_SNAKE) {
            d1_snake_init(&g->snake, (uint8_t)g->best[g->id], g->seed);
        } else if (g->id == D1_GAME_RACE) {
            d1_race_init(&g->race, g->seed);
            d1_race_step(&g->race, 0, D1_STADIA_A, D1_STADIA_A);
        } else {
            d1_ball_init(&g->ball, g->id == D1_GAME_BRICK, g->seed);
            g->ball.difficulty = g->difficulty;
            d1_ball_step(&g->ball, 0, D1_STADIA_A, D1_STADIA_A);
        }
    }
    if (g->id == D1_GAME_SNAKE) {
        // The launcher has already seen a neutral report followed by A.
        d1_snake_tick(&g->snake, now, true, 0);
        d1_snake_tick(&g->snake, now, true, D1_STADIA_A);
    }
    g->phase = D1_G_PLAY;
    g->last_ms = now;
}

void d1_game_tick(d1_game_t *g, uint32_t now, bool connected, uint8_t buttons)
{
    g->linked = connected;
    if (!connected) {
        d1_game_pause(g);
        return;
    }
    buttons &= 63;
    if (g->need_neutral) {
        if (!buttons) g->need_neutral = false;
        return;
    }
    uint8_t pressed = (uint8_t)(buttons & ~g->previous);
    g->previous = buttons;
    if (g->phase != D1_G_PLAY) {
        // A held stick or a combination must not accidentally launch a game.
        if (pressed == D1_STADIA_A && buttons == pressed) {
            start_or_resume(g, now);
        } else if (pressed == D1_STADIA_MENU && buttons == pressed) {
            g->phase = D1_G_HUB;
            release_keys(g);
        } else if (g->phase == D1_G_HUB && buttons == pressed) {
            if (pressed == D1_STADIA_LEFT || pressed == D1_STADIA_RIGHT) {
                unsigned n = pressed == D1_STADIA_LEFT ? D1_GAME_COUNT-1 : 1;
                g->id = (uint8_t)((g->id+n) % D1_GAME_COUNT);
            } else if (g->id == D1_GAME_PONG) {
                if (pressed == D1_STADIA_UP && g->difficulty < 2) ++g->difficulty;
                if (pressed == D1_STADIA_DOWN && g->difficulty) --g->difficulty;
            }
        }
        return;
    }
    if (pressed & D1_STADIA_MENU) {
        d1_game_pause(g);
        return;
    }
    uint32_t dt = now - g->last_ms; // handles millisecond wrap
    g->last_ms = now;
    if (dt > 60) dt = 60;
    uint8_t result = 0;
    if (g->id == D1_GAME_SNAKE) {
        d1_snake_tick(&g->snake, now, true, buttons);
        if (d1_snake_finished(&g->snake))
            result = g->snake.phase == D1_SNAKE_WON ? 1 : 2;
    } else if (g->id == D1_GAME_RACE) {
        result = d1_race_step(&g->race, dt, buttons, pressed);
    } else {
        result = d1_ball_step(&g->ball, dt, buttons, pressed);
    }
    if (result) {
        g->phase = result == 1 ? D1_G_WON : D1_G_OVER;
        uint16_t score = d1_game_score(g);
        if (score > g->best[g->id]) g->best[g->id] = score;
        release_keys(g);
    }
}

static void game_icon(uint8_t f[96], unsigned id)
{
    // Each miniature uses the same silhouette as its playing field.
    if (id == D1_GAME_SNAKE) {
        gi_box(f,1,2,10,2); gi_box(f,9,3,2,5);
        gi_box(f,4,7,7,2); gi_box(f,4,8,2,6);
        gi_box(f,5,12,8,2); gi_box(f,15,12,2,2);
    } else if (id == D1_GAME_PONG) {
        gi_box(f,1,2,2,6); gi_box(f,14,8,2,6); gi_box(f,10,4,2,2);
        for (int y=1; y<16; y+=3) gi_pixel(f,7,y);
    } else if (id == D1_GAME_BRICK) {
        gi_box(f,1,6,1,6); gi_box(f,5,7,2,2);
        for (int i=0; i<4; ++i) {
            if (i != 1) gi_box(f,9,1+4*i,3,2);
            gi_box(f,13,1+4*i,3,2);
        }
    } else {
        for (int i=0; i<3; ++i) {
            gi_box(f,1+6*i,4,3,1); gi_box(f,1+6*i,10,3,1);
        }
        gi_box(f,2,6,6,1); gi_box(f,2,8,6,1);
        gi_pixel(f,2,7); gi_pixel(f,7,7);
        gi_box(f,10,0,5,3); gi_box(f,11,12,5,3);
    }
}

static void draw_hub(const d1_game_t *g, uint32_t now, uint8_t f[96])
{
    static const char *const names[] = {"SNAKE","PONG","BRICK","RACE"};
    game_icon(f, g->id);
    // Direction chevrons either side of the game title.
    for (int i=0; i<5; ++i) {
        int d=i<2 ? 2-i : i-2;
        gi_pixel(f,19+d,1+i); gi_pixel(f,46-d,1+i);
    }
    gi_text(f, g->id==D1_GAME_PONG || g->id==D1_GAME_RACE ? 25 : 23,1,names[g->id]);
    if (g->id==D1_GAME_PONG) {
        gi_text(f,20,10,"LV");
        gi_num(f,28,10,1u+g->difficulty);
        gi_text(f,36,10,"A");
        for (int i=0;i<3;++i) gi_box(f,42+i,10+i,1,5-i*2);
    } else if ((now/1800u)&1u) {
        gi_text(f,20,10,"HI");
        gi_num(f,32,10,g->best[g->id]);
    } else {
        gi_text(f,20,10,"A START");
    }
}

void d1_game_draw(const d1_game_t *g, uint32_t now, uint8_t f[96])
{
    memset(f, 0, 96);
    if (!g->linked) {
        static const uint16_t pad[10] = {
            0x3c3c,0x7ffe,0xc7e3,0x8811,0x9c05,0x8811,0x87e1,0x8c31,0x9819,0x700e
        };
        for (unsigned y=0; y<10; ++y)
            for (unsigned x=0; x<16; ++x)
                if (pad[y]&(0x8000u>>x)) gi_pixel(f,2+x,3+y);
        gi_text(f,22,1,g->phase==D1_G_PAUSED ? "LOST" : "PAD");
        gi_text(f,22,10,"BT");
        for (unsigned i=0; i<=now/360%3; ++i) gi_box(f,34+4*i,13,2,2);
    } else if (g->phase == D1_G_HUB) {
        draw_hub(g,now,f);
    } else if (g->phase == D1_G_PAUSED) {
        gi_box(f,1,2,2,12); gi_box(f,5,2,2,12);
        gi_text(f,11,1,"A GO");
        gi_text(f,11,10,"MENU BACK");
    } else if (d1_game_finished(g)) {
        gi_text(f,1,1,g->phase==D1_G_WON ? "WIN" : "END");
        gi_num(f,18,1,d1_game_score(g));
        if (g->id==D1_GAME_PONG) {
            gi_text(f,22,1,":"); gi_num(f,26,1,g->ball.rival);
        } else if (g->id==D1_GAME_RACE) {
            gi_text(f,35,1,"M");
        }
        if ((now/2000u)&1u) gi_text(f,1,10,"A GO  M BACK");
        else { gi_text(f,1,10,"BEST"); gi_num(f,21,10,g->best[g->id]); }
    } else if (g->id == D1_GAME_SNAKE) {
        d1_snake_draw(&g->snake,now,f);
    } else if (g->id == D1_GAME_RACE) {
        d1_race_draw(&g->race,f);
    } else d1_ball_draw(&g->ball,f);
}
