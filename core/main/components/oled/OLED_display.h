#ifndef OLED_DISPLAY_H
#define OLED_DISPLAY_H

#include <stdbool.h>

void oled_display_start(void);
// Show main screen: pairing status, Wi-Fi/AWS indicators, and text.
void oled_display_show_text(const char* text);
// Show the door sync code on a dedicated 2x-size line.
void oled_display_show_sync_code(const char* code);
// Show the TOTP setup secret on a dedicated 2x-size line.
void oled_display_show_totp_secret(const char* secret);
void oled_display_set_wifi_connected(bool connected);
void oled_display_set_mqtt_connected(bool connected);
// Set the pairing icon for the next non-QR screen redraw.
void oled_display_set_paired(bool paired);
// Set whether a valid offline RFID cache is available.
void oled_display_set_cache_ready(bool ready);

// Switch to QR-only screen; the next show_text() returns to main screen.
void oled_display_qrcode(const char* text);

#endif
