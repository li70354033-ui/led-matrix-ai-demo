#pragma once
#include "d1_policy.h"
#define D1_RESPONSE_BYTES 3584
const char *d1_cloud_receive(const uint8_t *message,size_t len);
bool d1_http_command(char *line, char *reply, size_t size);
const char *d1_http_bitmap(const uint8_t *data,size_t bytes,const d1_scroll_params_t *params);

esp_err_t d1_control_save_config(const d1_network_config_t *cfg);

bool d1_control_prepare_radio(void);
// Only the Stadia control task calls these. A successful reservation must
// always be released, even after cancelled pairing or a driver error.
bool d1_control_pad_dark(void);
void d1_control_pad_release(void);

size_t d1_control_play(char *out,size_t cap);
const char *d1_control_nearby(const char *action,const uint8_t *data,size_t len,unsigned *replacements);
