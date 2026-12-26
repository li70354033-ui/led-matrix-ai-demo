#pragma once
#include <stdbool.h>
bool d1_web_init(void);
bool d1_ota_arm(const char *digest);
void d1_ota_cancel(void);
bool d1_ota_armed(void);
bool d1_ota_busy(void);
bool d1_ota_reboot_due(void);
