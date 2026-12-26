#pragma once
#include <stdbool.h>
bool d1_console_init(void);
void d1_console_run(bool boot_checks_ok, bool nvs_ok, bool scanner_ok, bool power_ok);

void d1_sof_counts(unsigned *confirmed, unsigned *conflicts);
unsigned d1_sof_edge(void);
