#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Shared by the scheduler and its per-device presence hint to the mailbox.
enum { D1_MAILBOX_IDLE_MINUTES = 60 };

typedef struct {
    char host[97], token[65];
} d1_mailbox_config_t;

typedef struct {
    char code[7];
    unsigned ttl;
    uint32_t seq;
    bool inviting;
    size_t len;
    uint8_t text[1024];
} d1_mailbox_reply_t;

// One blocking request. code is NUL-terminated; text is exactly len bytes.
// A failed call clears the reply. The caller retains ownership of config.
bool d1_mailbox_post(const d1_mailbox_config_t *config, const char *action,
                     uint32_t seq, unsigned flags, const char *ticket,
                     d1_mailbox_reply_t *reply);
