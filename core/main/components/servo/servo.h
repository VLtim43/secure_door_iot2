#pragma once

#include <stdbool.h>

typedef enum {
  SERVO_EVENT_OPENING,
  SERVO_EVENT_COUNTDOWN,
  SERVO_EVENT_CLOSING,
  SERVO_EVENT_CLOSED,
} servo_event_t;

// Callback runs outside the controller task; queue work instead of drawing here.
typedef void (*servo_event_callback_t)(servo_event_t event, int seconds);

// Configure PWM and command the closed position at startup.
void servo_start(void);
void servo_set_event_callback(servo_event_callback_t callback);

// Return true only when the opening command starts a new servo cycle.
bool servo_request_open(void);
