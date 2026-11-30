#pragma once

// Start the event queue and register MQTT handlers before mqtt_start().
void door_controller_start(void);
// Queue a scanned UID for publication; safe to call from normal task callbacks.
void door_controller_card_read(const char* uid);
