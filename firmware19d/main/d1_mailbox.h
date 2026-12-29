#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Controller calls these without waiting for the network.
bool d1_mailbox_enabled(void);
void d1_mailbox_request(void);
void d1_mailbox_cancel(void);
bool d1_mailbox_overlay(char text[7]);

// Boot and wired board commissioning. No browser or radio command can install credentials.
bool d1_mailbox_init(void);
bool d1_mailbox_provision(char *params);
const char *d1_mailbox_mqtt(const uint8_t *message, size_t len);

// Called only by the mailbox worker, without holding its own lock.
const char *d1_mailbox_accept(const uint8_t *msg, size_t len, uint32_t *content_id);
void d1_mailbox_receipt(uint32_t content_id, bool *shown, bool *saved);
