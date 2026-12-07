#ifndef OLED_DISPLAY_H
#define OLED_DISPLAY_H

#include <stdbool.h>

void oled_display_start(void);
// Show main screen: MQTT icon plus text, up to seven 16-character lines.
void oled_display_show_text(const char* text);
// Show the 8-character door-claim code on a dedicated 2x-size line.
void oled_display_show_claim_code(const char* code);
void oled_display_set_mqtt_connected(bool connected);

// Switch to QR-only screen; the next show_text() returns to main screen.
void oled_display_qrcode(const char* text);

#endif
