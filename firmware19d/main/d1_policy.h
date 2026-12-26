#pragma once
#include "d1_network.h"

typedef struct { unsigned width, speed; bool right, force; } d1_scroll_params_t;
bool d1_form(char *form, d1_network_config_t *out);
bool d1_scroll_query(char *query, size_t bytes, d1_scroll_params_t *out);
bool d1_http_cmd_allowed(const char *s);
bool d1_line_safe(const char *s, size_t n);
bool d1_hex(const char *s, uint8_t *out, size_t bytes);
bool d1_app_prefix(const uint8_t *image, size_t bytes, const char *current);
bool d1_safe_equal(const uint8_t *a, const uint8_t *b, size_t n);
void d1_wipe(void *ptr, size_t n);

bool d1_phone_form(char *form,d1_network_config_t *out);
