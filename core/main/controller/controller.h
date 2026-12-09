#pragma once

#include <stdbool.h>

// Restore the saved sync state and start the controller task.
void controller_start(void);
// Queue a double-click request to start or cancel sync.
void controller_request_sync_toggle(void);
// Queue a test open; ignore it while syncing.
void controller_request_debug_open(void);
// Switch an active sync code to QR.
void controller_show_sync_qr(void);
// Switch an active sync code to text.
void controller_show_sync_text(void);
// Queue MQTT connection state for the OLED icon.
void controller_update_mqtt_connection(bool connected);
// Queue Wi-Fi/MQTT status without covering an active sync code.
void controller_show_network_status(const char* message);
