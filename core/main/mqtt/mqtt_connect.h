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
// Publish one card scan with its request ID. Returns message ID or -1.
int mqtt_publish_card_uid(const char* uid, const char* request_id);
// Enqueue a door sync start/cancel; returns message ID or -1 when offline.
int mqtt_publish_door_sync(const char* action, const char* code,
                           long long issued_at, long long expires_at);
