#pragma once

// Start the event queue before starting RFID or IR.
void controller_start(void);
void controller_card_read(const char* uid);
void controller_card_removed(void);
void controller_ir_digit(int digit);
// Queue a QR code for display. No caller triggers this yet.
void controller_show_qrcode(const char* text);
