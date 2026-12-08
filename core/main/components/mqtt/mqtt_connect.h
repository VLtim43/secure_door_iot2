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
// Queue a QoS 1 message on doors/<thing-name>/<suffix>.
// True means queued locally, not delivered to AWS.
bool mqtt_enqueue(const char* suffix, const char* payload, size_t length);
