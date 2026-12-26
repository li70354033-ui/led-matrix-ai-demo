#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct {unsigned id, x, y;} d1_pattern_t;
bool d1_pattern_parse(const char *name, d1_pattern_t *out);
void d1_pattern_frame(d1_pattern_t p, uint64_t elapsed_us, uint8_t frame[96]);
