#pragma once

#include <stdbool.h>
#include <stddef.h>

enum { TOTP_CODE_MAX_LENGTH = 20 };

// Validate a backend pairing message and copy its code for the controller.
bool totp_controller_parse_key(const char* payload, size_t length,
                               char code[TOTP_CODE_MAX_LENGTH + 1]);
// Validate a backend confirmation message and copy its code.
bool totp_controller_parse_status(const char* payload, size_t length,
                                  char code[TOTP_CODE_MAX_LENGTH + 1]);
// Keep the displayed secret and confirmation window separate from door claiming.
bool totp_controller_begin(const char* code, int display_seconds);
// Return the active code while the QR/text display window remains open.
const char* totp_controller_display_code(void);
// Hide QR/text without invalidating the pending backend confirmation.
void totp_controller_clear_display(void);
// Accept confirmation only for the current, unexpired pairing code.
bool totp_controller_confirm(const char* code);
// Clear expired display/key state; return true if the display just expired.
bool totp_controller_tick(void);
bool totp_controller_has_timer(void);
