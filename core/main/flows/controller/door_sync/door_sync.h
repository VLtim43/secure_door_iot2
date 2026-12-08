#pragma once

#include <stdbool.h>

enum { DOOR_SYNC_CODE_LENGTH = 8 };

// Start a two-minute setup window, or cancel it if one is already open.
void door_sync_toggle(void);

// Close the window immediately if requested; otherwise wait for expiry.
void stop_sync(bool cancel_now);
