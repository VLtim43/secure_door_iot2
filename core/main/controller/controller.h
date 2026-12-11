#pragma once

#include <stdbool.h>

// Restore the saved sync state and start the controller task.
void controller_start(void);
// Queue IR input for the active backend-requested authentication step.
void controller_access_digit(unsigned digit);
void controller_access_erase(void);
void controller_access_submit(void);
void controller_access_cancel(void);
// Queue a single-click request to start or cancel sync.
void controller_request_sync_toggle(void);
// Queue a local debug open without starting an access attempt.
void controller_request_debug_open(void);
// Queue a 30-second Wi-Fi disconnect for offline testing.
void controller_request_wifi_simulation(void);
// Queue a three-click request to clear local sync state.
void controller_clear_sync_status(void);
void controller_clear_offline_cache(void);
// Queue a card-presented event from the RFID reader.
void controller_card_presented(const char* uid);
// Queue a card-removed event from the RFID reader.
void controller_card_removed(void);
// Switch the active TOTP setup screen to QR.
void controller_show_totp_qr(void);
// Switch the active TOTP setup screen to text.
void controller_show_totp_text(void);
// Queue MQTT connection state for the OLED icon.
void controller_update_mqtt_connection(bool connected);
void controller_update_wifi_connection(bool connected);
// Queue Wi-Fi/MQTT status without covering an active sync code.
void controller_show_network_status(const char* message);
