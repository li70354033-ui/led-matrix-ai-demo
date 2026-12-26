#pragma once

#include "d1_network.h"

// Internal to the network task. Only call set when link authorization changes.
// NULL revokes the current session, including DNS/TLS attempts in flight.
esp_err_t d1_cloud_init(d1_network_text_fn receive);
void d1_cloud_set(const d1_network_config_t *config);
void d1_cloud_status(d1_network_status_t *out);
