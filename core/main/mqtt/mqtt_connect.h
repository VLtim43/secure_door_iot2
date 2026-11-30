#pragma once

#include <stdbool.h>
#include <stddef.h>

// Called from the MQTT event task; keep handlers short and copy data if needed
// after the callback returns. Payload is not null-terminated.
typedef void (*mqtt_message_handler_t)(const char* payload, size_t length);

void mqtt_start(void);
bool mqtt_is_connected(void);
// Register before mqtt_start(). Subscribes to doors/<thing-name>/<suffix>
// on every connection. Returns false if full, invalid, or already registered.
bool mqtt_register_topic_handler(const char* suffix,
                                 mqtt_message_handler_t handler);
// Returns the MQTT message ID, or -1 if the scan could not be queued.
int mqtt_publish_card_uid(const char* uid);
