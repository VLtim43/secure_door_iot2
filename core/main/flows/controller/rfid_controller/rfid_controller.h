#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
  RFID_RESULT_NONE,
  RFID_RESULT_CHECKING,
  RFID_RESULT_OFFLINE,
  RFID_RESULT_GRANTED,
  RFID_RESULT_DENIED,
  RFID_RESULT_TIMEOUT,
} rfid_result_t;

// Send a card lookup only when no other card request is pending.
rfid_result_t rfid_controller_read(const char* uid);
// Match a backend decision to the outstanding UID and request ID.
rfid_result_t rfid_controller_decision(const char* payload, size_t length);
// Expire an unanswered request without granting access.
rfid_result_t rfid_controller_tick(void);
bool rfid_controller_pending(void);
