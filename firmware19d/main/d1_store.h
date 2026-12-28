#pragma once
#include "d1_network.h"
#include "d1_play.h"

bool d1_store_init(d1_network_config_t *initial);
bool d1_store_pair(char *params);
bool d1_store_authorize(const char *token);
bool d1_store_paired(void);
bool d1_store_bound(void);
// One-shot callback from the single queued Wi-Fi trial. Any successful
// intervening wired pairing cancels the previous callback's permission.
esp_err_t d1_store_save_config(const d1_network_config_t *cfg);
esp_err_t d1_store_configure(d1_network_config_t *cfg);
void d1_store_changed(void);
esp_err_t d1_store_usb(d1_network_config_t *cfg);
bool d1_store_restored(void);
bool d1_store_same(const uint8_t *text,size_t size);
bool d1_store_message(const uint8_t *text,size_t size);
// Scene access is serialized by the controller after initialization. A NULL
// pointer and size 0 change only playback settings, retaining text and origin.
// Call with normalized text and quiescent rails for an actual flash write.
d1_play_t d1_store_prefs(void);
bool d1_store_has_prefs(void);
bool d1_store_phone_text(void);
bool d1_store_play_same(const uint8_t *text,size_t size,const d1_play_t *p,bool phone);
bool d1_store_play(const uint8_t *text,size_t size,const d1_play_t *p,bool phone);
// A damaged binding takes precedence over the scene status until re-paired.
const char *d1_store_status(void);

esp_err_t d1_store_phone(const d1_network_config_t *cfg);

void d1_store_cancel_phone(void);

// Owned by the serialized controller, independent of the text record.
uint8_t d1_store_best(void);
bool d1_store_save_best(uint8_t value);
// 0: legacy snake, 1: paddle duel, 2: bricks, 3: race. Missing records read 0.
// Only submit a positive score after quiescing the rails.
uint16_t d1_store_game_best(unsigned id);
bool d1_store_save_game_best(unsigned id,uint16_t value);
