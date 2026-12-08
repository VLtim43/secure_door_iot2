#pragma once

// Start station Wi-Fi and keep retrying when it disconnects.
void wifi_clock_start(void);

// Wait for Wi-Fi and a synchronized clock from a background task.
void wifi_clock_wait_for_sync(void);
