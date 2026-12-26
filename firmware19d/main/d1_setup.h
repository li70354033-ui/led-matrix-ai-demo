#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Network task owns the radio. No Wi-Fi API calls under a critical section.
void d1_setup_init(void);
bool d1_setup_open(void);
void d1_setup_close(void);
bool d1_setup_active(void);
bool d1_setup_expired(void);
bool d1_setup_ap(char name[33],char password[64]);
void d1_setup_radio(bool ap_ready);
void d1_setup_disconnected(void);
void d1_setup_tick(void);

// Available on the open, single-client hotspot during a physical setup session.
bool d1_setup_ready(void);
bool d1_setup_claim(char token[33]);
int d1_setup_auth(const char *token);
// Recheck a granted session before acting. Only explicit actions reset idle time.
bool d1_setup_touch(const char *token);
// Fence further HTTP actions while the reply is sent and radio exits.
void d1_setup_finish(const char *token);
void d1_setup_cancel(const char *token);
bool d1_setup_scan(const char *token);
size_t d1_setup_list(const char *token,char *buf,size_t cap);
const char *d1_setup_submit(const char *token,const char *form);

// Local display only. Never include the contents of this struct in diagnostics.
typedef struct {
    bool active, ready, pending, granted;
    unsigned challenge;
    char name[33], password[64], code[5];
} d1_setup_view_t;
void d1_setup_view(d1_setup_view_t *out);
