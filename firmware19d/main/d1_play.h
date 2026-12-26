#pragma once
#include <stdbool.h>
typedef struct {unsigned bright,speed; bool right,force;} d1_play_t;
#define D1_PLAY_DEFAULT ((d1_play_t){8,30,false,false})

static inline bool d1_play_valid(const d1_play_t *p)
{
    return p && p->bright>=1 && p->bright<=8 && p->speed>=30 && p->speed<=120;
}
