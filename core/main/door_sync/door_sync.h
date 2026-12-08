#pragma once

#include <stdbool.h>

// Begin a two-minute door sync window and show a fresh code on the OLED.
void door_sync_start(void);

// Return whether a sync window is active.
bool door_sync_is_active(void);

// End the sync window early and clear the code.
void door_sync_cancel(void);

// Clear the code when its temporary window expires.
void door_sync_tick(void);
