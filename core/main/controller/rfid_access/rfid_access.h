#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
  RFID_ACCESS_NONE,
  RFID_ACCESS_CHECKING,
  RFID_ACCESS_GRANTED,
  RFID_ACCESS_DENIED,
  RFID_ACCESS_OFFLINE,
  RFID_ACCESS_TIMEOUT,
} rfid_access_result_t;

// Publish one card lookup unless another lookup is already pending.
rfid_access_result_t rfid_access_request(const char* uid);

// Accept only a decision matching the current UID and request ID.
rfid_access_result_t rfid_access_handle_decision(const char* payload,
                                                 size_t length);

// Return timeout when the backend did not answer in time.
rfid_access_result_t rfid_access_check_timeout(void);

// Report whether one backend decision is pending.
bool rfid_access_is_pending(void);
