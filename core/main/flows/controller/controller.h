#pragma once

#include <stdbool.h>

// Start the event queue and register the decision topic before mqtt_start().
void controller_start(void);
void controller_card_read(const char* uid);
void controller_card_removed(void);
void controller_ir_left(void);
void controller_ir_right(void);
// Queue an access grant, including from the debug button.
void controller_access_granted(void);
// Show or clear the temporary door sync code on the OLED.
void controller_door_sync_code(const char* code);
void controller_mqtt_connected(bool connected);
// Queue text for the OLED status view.
void controller_show_status(const char* message);
