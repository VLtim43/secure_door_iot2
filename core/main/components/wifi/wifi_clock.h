#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Save station credentials for the next boot without changing pairing.
esp_err_t wifi_clock_save_credentials(const char* ssid, const char* password);

// Start station Wi-Fi and keep retrying when it disconnects.
void wifi_clock_start(void);

// Report whether the station has a network connection.
bool wifi_clock_is_connected(void);

// Disconnect Wi-Fi for a short period to test offline behavior.
void wifi_clock_simulate_offline(void);

// Wait for Wi-Fi and a synchronized clock from a background task.
void wifi_clock_wait_for_sync(void);
