#pragma once

#include <stdbool.h>

// Begin a two-minute door-claim window and show a fresh code on the OLED.
void door_claim_start(void);

// Return whether a claim window is active.
bool door_claim_is_active(void);

// End the claim window early and clear the code.
void door_claim_cancel(void);

// Clear the code when its temporary window expires.
void door_claim_tick(void);
