#pragma once

// Start the event queue and register the decision topic before mqtt_start().
void controller_start(void);
void controller_card_read(const char* uid);
void controller_card_removed(void);
void controller_ir_digit(int digit);
// Queue a QR code for display. No caller triggers this yet.
void controller_show_qrcode(const char* text);
// Post an approval from a future auth method; no caller yet.
void controller_access_granted(void);
