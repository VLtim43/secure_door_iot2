#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
  RFID_ACCESS_NONE,
  RFID_ACCESS_CHECKING,
  RFID_ACCESS_INPUT,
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

// Controller-owned input and cancellation for an entire multi-method attempt.
void rfid_access_digit(unsigned digit);
void rfid_access_erase(void);
rfid_access_result_t rfid_access_submit(void);
void rfid_access_cancel(void);
void rfid_access_prompt(char* output, size_t size);
