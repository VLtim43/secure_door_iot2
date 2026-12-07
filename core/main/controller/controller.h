#pragma once

#include <stdbool.h>

// Start the event queue and register the decision topic before mqtt_start().
void controller_start(void);
void controller_card_read(const char* uid);
void controller_card_removed(void);
void controller_ir_digit(int digit);
void controller_ir_left(void);
void controller_ir_right(void);
// Show a pairing QR code for 30 seconds.
void controller_show_qrcode(const char* text);
// Queue an access grant, including from the debug button.
void controller_access_granted(void);
// Show or clear the temporary door-claim code on the OLED.
void controller_door_claim_code(const char* code);
void controller_mqtt_connected(bool connected);
// Display Wi-Fi or time-sync failures without exposing credentials.
void controller_network_status(const char* message);
