#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int baseline_ua, rows_ua[16], cols_ua[48]; // raw measured rail means
    uint16_t bad_rows;
    uint64_t bad_cols;
    bool pass;
} d1_selftest_result_t;

// Wired command task only. Requires existing power permission AND brightness
// 4..8. Never turns on a rail, arms a display or raises brightness.
// NULL means a complete measurement (inspect pass). Error leaves out intact.
const char *d1_selftest_run(d1_selftest_result_t *out);
void d1_selftest_cancel(void);
bool d1_selftest_active(void);
