#include "controller.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "controller/rfid_controller/rfid_controller.h"
#include "controller/totp_controller/totp_controller.h"
#include "display/OLED/OLED_display.h"
#include "display/led/rgb_led.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt/mqtt_connect.h"
#include "servo/servo.h"

static const char* TAG = "controller";
enum {
  ERROR_FEEDBACK_US = 3000000,
  DECISION_PAYLOAD_SIZE = 256,
  QR_MAX_SECONDS = 30,
  CLAIM_BLINK_US = 250000,
};

typedef enum {
  EVENT_CARD_READ,
  EVENT_CARD_REMOVED,
  EVENT_IR_DIGIT,
  EVENT_IR_LEFT,
  EVENT_IR_RIGHT,
  EVENT_SHOW_QRCODE,
  EVENT_ACCESS_GRANTED,
  EVENT_DECISION,
  EVENT_PAIRING_SYNCED,
} event_type_t;

typedef struct {
  event_type_t type;
  union {
    char uid[64];
    int digit;
    char qr_text[TOTP_CODE_MAX_LENGTH + 1];
    char pairing_code[TOTP_CODE_MAX_LENGTH + 1];
    struct {
      char payload[DECISION_PAYLOAD_SIZE];
      size_t length;
    } decision;
  } data;
} controller_event_t;

typedef struct {
  char code[9];
} claim_update_t;

typedef struct {
  servo_event_t event;
  int seconds;
} servo_update_t;

typedef struct {
  char message[32];
} network_update_t;

static QueueHandle_t events;
// One-slot mailbox: the latest claim start/cancel cannot be lost to a full event queue.
static QueueHandle_t claim_updates;
static QueueHandle_t servo_updates;
static QueueHandle_t mqtt_updates;
static QueueHandle_t network_updates;
static int64_t error_feedback_until_us;
static char claim_code[9];
static int64_t next_claim_blink_us;
static bool claim_led_on;
static bool servo_open;
static rgb_led_color_t feedback_color;
static char main_text[48] = "Initializing...";
static char network_state[32] = "Initializing...";

// Give access feedback priority over the blinking door-claim indicator.
static void update_led(void) {
  rgb_led_color_t color = feedback_color;
  if (color == RGB_LED_COLOR_OFF && claim_code[0]) {
    color = claim_led_on ? RGB_LED_COLOR_CYAN : RGB_LED_COLOR_OFF;
  }
  rgb_led_set_color(color);
}

// Save the current access-feedback color before redrawing the shared LED.
static void set_feedback_color(rgb_led_color_t color) {
  feedback_color = color;
  update_led();
}

// Keep the claim code on screen while other messages update in the background.
static void render_main(void) {
  if (claim_code[0]) {
    oled_display_show_claim_code(claim_code);
    return;
  }
  oled_display_show_text(main_text);
}

// Replace normal text and stop any temporary TOTP QR/text display.
static void show_main(const char* text) {
  totp_controller_clear_display();
  strlcpy(main_text, text, sizeof(main_text));
  render_main();
}

// Show a denial/error for three seconds with red feedback.
static void show_error(const char* text) {
  show_main(text);
  set_feedback_color(RGB_LED_COLOR_RED);
  error_feedback_until_us = esp_timer_get_time() + ERROR_FEEDBACK_US;
}

// Clear expired error feedback and restore the latest network message.
static void clear_expired_error(void) {
  if (!error_feedback_until_us ||
      esp_timer_get_time() < error_feedback_until_us) {
    return;
  }

  error_feedback_until_us = 0;
  set_feedback_color(RGB_LED_COLOR_OFF);
  show_main(network_state);
}

// Apply the newest claim start/cancel even when the normal event queue is full.
static void update_claim(void) {
  claim_update_t update;
  if (xQueueReceive(claim_updates, &update, 0) != pdTRUE) {
    return;
  }
  strlcpy(claim_code, update.code, sizeof(claim_code));
  memset(&update, 0, sizeof(update));
  claim_led_on = false;
  next_claim_blink_us = 0;
  update_led();
  const char* totp_code = totp_controller_display_code();
  if (!claim_code[0] && totp_code) {
    oled_display_qrcode(totp_code);
    return;
  }
  render_main();
}

// Toggle cyan claim feedback at a quarter-second interval.
static void tick_claim(void) {
  if (!claim_code[0] || esp_timer_get_time() < next_claim_blink_us) {
    return;
  }
  claim_led_on = !claim_led_on;
  next_claim_blink_us = esp_timer_get_time() + CLAIM_BLINK_US;
  update_led();
}

// Queue ordinary input events without blocking producer tasks.
static void send_event(const controller_event_t* event) {
  if (!events || xQueueSend(events, event, 0) != pdTRUE) {
    ESP_LOGW(TAG, "Event queue unavailable or full");
  }
}

// Copy the scanned UID into the controller queue for an RFID lookup.
void controller_card_read(const char* uid) {
  if (!uid) {
    return;
  }

  controller_event_t event = {.type = EVENT_CARD_READ};
  if (strlcpy(event.data.uid, uid, sizeof(event.data.uid)) >=
      sizeof(event.data.uid)) {
    ESP_LOGW(TAG, "Card UID too long");
    return;
  }
  send_event(&event);
}

// Notify the controller that a card has left the reader.
void controller_card_removed(void) {
  controller_event_t event = {.type = EVENT_CARD_REMOVED};
  send_event(&event);
}

// Queue a remote digit for future PIN/TOTP input handling.
void controller_ir_digit(int digit) {
  controller_event_t event = {.type = EVENT_IR_DIGIT, .data.digit = digit};
  send_event(&event);
}

// Request the TOTP QR view from the IR remote.
void controller_ir_left(void) {
  controller_event_t event = {.type = EVENT_IR_LEFT};
  send_event(&event);
}

// Request the TOTP text view from the IR remote.
void controller_ir_right(void) {
  controller_event_t event = {.type = EVENT_IR_RIGHT};
  send_event(&event);
}

// Queue a pairing code received through MQTT for OLED display.
void controller_show_qrcode(const char* text) {
  if (!text) {
    return;
  }

  controller_event_t event = {.type = EVENT_SHOW_QRCODE};
  if (strlcpy(event.data.qr_text, text, sizeof(event.data.qr_text)) >=
      sizeof(event.data.qr_text)) {
    ESP_LOGW(TAG, "QR text too long");
    return;
  }
  send_event(&event);
}

// Queue an access grant, including the current debug-button shortcut.
void controller_access_granted(void) {
  controller_event_t event = {.type = EVENT_ACCESS_GRANTED};
  send_event(&event);
}

// Overwrite the one-slot mailbox so a cancel always supersedes a claim start.
void controller_door_claim_code(const char* code) {
  claim_update_t update = {0};
  if (code && strlcpy(update.code, code, sizeof(update.code)) >=
                  sizeof(update.code)) {
    return;
  }
  xQueueOverwrite(claim_updates, &update);
}

// Keep the newest MQTT connection status for the OLED icon.
void controller_mqtt_connected(bool connected) {
  xQueueOverwrite(mqtt_updates, &connected);
}

// Keep the latest Wi-Fi/time-sync message for the status screen.
void controller_network_status(const char* message) {
  if (!message) {
    return;
  }
  network_update_t update = {0};
  if (strlcpy(update.message, message, sizeof(update.message)) >=
      sizeof(update.message)) {
    return;
  }
  xQueueOverwrite(network_updates, &update);
}

// Copy a bounded MQTT decision before the MQTT callback's buffer is reused.
static void on_mqtt_decision(const char* payload, size_t length) {
  if (length == 0 || length > DECISION_PAYLOAD_SIZE) {
    ESP_LOGW(TAG, "Invalid decision length");
    return;
  }

  controller_event_t event = {
      .type = EVENT_DECISION,
      .data.decision.length = length,
  };
  memcpy(event.data.decision.payload, payload, length);
  send_event(&event);
}

// Queue a valid TOTP secret for the controller to display.
static void on_mqtt_pairing(const char* payload, size_t length) {
  if (length == 0 || length > DECISION_PAYLOAD_SIZE) {
    ESP_LOGW(TAG, "Invalid pairing message length");
    return;
  }

  char code[TOTP_CODE_MAX_LENGTH + 1] = {0};
  if (!totp_controller_parse_key(payload, length, code)) {
    ESP_LOGW(TAG, "Invalid pairing code");
    return;
  }
  controller_show_qrcode(code);
  memset(code, 0, sizeof(code));
}

// Queue a confirmed TOTP pairing only when the message has a valid code.
static void on_mqtt_pairing_status(const char* payload, size_t length) {
  if (length == 0 || length > DECISION_PAYLOAD_SIZE) {
    ESP_LOGW(TAG, "Invalid pairing status length");
    return;
  }

  char code[TOTP_CODE_MAX_LENGTH + 1] = {0};
  if (!totp_controller_parse_status(payload, length, code)) {
    ESP_LOGW(TAG, "Invalid pairing status");
    return;
  }

  controller_event_t event = {.type = EVENT_PAIRING_SYNCED};
  strlcpy(event.data.pairing_code, code, sizeof(event.data.pairing_code));
  send_event(&event);
  memset(code, 0, sizeof(code));
}

// Display a validated TOTP code without logging its contents.
static void show_qr_for_seconds(const char* text, int seconds) {
  if (!totp_controller_begin(text, seconds)) {
    ESP_LOGW(TAG, "Invalid TOTP QR code");
    return;
  }

  error_feedback_until_us = 0;
  set_feedback_color(RGB_LED_COLOR_OFF);
  if (!claim_code[0]) {
    oled_display_qrcode(text);
  }
}

// Show the current TOTP pairing code as text when the IR right key is pressed.
static void show_pairing_text(void) {
  const char* code = totp_controller_display_code();
  if (!code || claim_code[0]) {
    ESP_LOGI(TAG, "RIGHT ignored: pairing display inactive");
    return;
  }

  char display_text[TOTP_CODE_MAX_LENGTH + 17];
  snprintf(display_text, sizeof(display_text), "Pairing code:\n%s", code);
  // Do not call show_main(): it would end the pairing display.
  oled_display_show_text(display_text);
}

// Restore the current TOTP QR code when the IR left key is pressed.
static void show_pairing_qr(void) {
  const char* code = totp_controller_display_code();
  if (!code || claim_code[0]) {
    ESP_LOGI(TAG, "LEFT ignored: pairing display inactive");
    return;
  }

  oled_display_qrcode(code);
}

// Keep only the latest servo transition without blocking its timer callback.
static void on_servo_event(servo_event_t servo_event, int seconds) {
  // Servo timer callbacks must never block on the regular controller queue.
  servo_update_t update = {.event = servo_event, .seconds = seconds};
  xQueueOverwrite(servo_updates, &update);
}

// Update OLED/LED feedback for opening, countdown, closing, and closed states.
static void show_servo_state(const servo_update_t* update) {
  char message[32];
  switch (update->event) {
    case SERVO_EVENT_OPENING:
      servo_open = true;
      error_feedback_until_us = 0;
      show_main("Opening...");
      break;
    case SERVO_EVENT_COUNTDOWN:
      snprintf(message, sizeof(message), "Closing in:\n%d s", update->seconds);
      show_main(message);
      break;
    case SERVO_EVENT_CLOSING:
      show_main("Closing...");
      break;
    case SERVO_EVENT_CLOSED:
      servo_open = false;
      show_main(network_state);
      set_feedback_color(RGB_LED_COLOR_OFF);
      break;
  }
}

// Translate RFID lookup outcomes into access feedback or a servo request.
static void handle_rfid_result(rfid_result_t result) {
  switch (result) {
    case RFID_RESULT_CHECKING:
      error_feedback_until_us = 0;
      show_main("Checking card...");
      set_feedback_color(RGB_LED_COLOR_BLUE);
      break;
    case RFID_RESULT_OFFLINE:
      show_error("Network offline");
      break;
    case RFID_RESULT_GRANTED:
      error_feedback_until_us = 0;
      show_main("Access granted");
      set_feedback_color(RGB_LED_COLOR_GREEN);
      servo_request_open();
      break;
    case RFID_RESULT_DENIED:
      show_error("Access denied");
      break;
    case RFID_RESULT_TIMEOUT:
      show_error("Card timeout");
      break;
    case RFID_RESULT_NONE:
      break;
  }
}

// Apply mailboxes and expire timers on every controller iteration.
static void controller_tick(void) {
  update_claim();
  network_update_t network_update;
  if (xQueueReceive(network_updates, &network_update, 0) == pdTRUE) {
    strlcpy(network_state, network_update.message, sizeof(network_state));
    if (!rfid_controller_pending() && !totp_controller_display_code()) {
      show_main(network_state);
    }
  }
  bool mqtt_connected;
  if (xQueueReceive(mqtt_updates, &mqtt_connected, 0) == pdTRUE) {
    oled_display_set_mqtt_connected(mqtt_connected);
    if (mqtt_connected) {
      strlcpy(network_state, "Ready", sizeof(network_state));
      if (!rfid_controller_pending() && !totp_controller_display_code()) {
        show_main(network_state);
      }
    }
  }
  handle_rfid_result(rfid_controller_tick());
  clear_expired_error();
  if (totp_controller_tick()) {
    show_main(network_state);
  }
  servo_update_t servo_event;
  if (xQueueReceive(servo_updates, &servo_event, 0) == pdTRUE) {
    show_servo_state(&servo_event);
  }
  tick_claim();
}

// Serialize inputs, status updates, and OLED/LED output on one task.
static void controller_task(void* arg) {
  (void)arg;
  controller_event_t event;

  while (true) {
    if (xQueueReceive(events, &event, pdMS_TO_TICKS(50)) != pdTRUE) {
      controller_tick();
      continue;
    }
    controller_tick();
    switch (event.type) {
      case EVENT_CARD_READ:
        ESP_LOGI(TAG, "Card read");
        handle_rfid_result(rfid_controller_read(event.data.uid));
        break;
      case EVENT_CARD_REMOVED:
        if (!rfid_controller_pending() && !servo_open) {
          set_feedback_color(RGB_LED_COLOR_OFF);
        }
        break;
      case EVENT_IR_DIGIT:
        // Digit handling is not implemented yet; never log future PIN/TOTP input.
        break;
      case EVENT_IR_LEFT:
        show_pairing_qr();
        break;
      case EVENT_IR_RIGHT:
        show_pairing_text();
        break;
      case EVENT_SHOW_QRCODE:
        show_qr_for_seconds(event.data.qr_text, QR_MAX_SECONDS);
        memset(event.data.qr_text, 0, sizeof(event.data.qr_text));
        break;
      case EVENT_ACCESS_GRANTED:
        servo_request_open();
        break;
      case EVENT_DECISION:
        handle_rfid_result(rfid_controller_decision(
            event.data.decision.payload, event.data.decision.length));
        break;
      case EVENT_PAIRING_SYNCED:
        if (!totp_controller_confirm(event.data.pairing_code)) {
          ESP_LOGW(TAG, "Ignoring unmatched pairing status");
          break;
        }
        show_main("Device synced");
        break;
    }
    controller_tick();
  }
}

// Create queues and subscribe to MQTT topics before mqtt_start().
void controller_start(void) {
  events = xQueueCreate(8, sizeof(controller_event_t));
  configASSERT(events);
  claim_updates = xQueueCreate(1, sizeof(claim_update_t));
  configASSERT(claim_updates);
  servo_updates = xQueueCreate(1, sizeof(servo_update_t));
  configASSERT(servo_updates);
  mqtt_updates = xQueueCreate(1, sizeof(bool));
  configASSERT(mqtt_updates);
  network_updates = xQueueCreate(1, sizeof(network_update_t));
  configASSERT(network_updates);
  configASSERT(mqtt_register_topic_handler("decision", on_mqtt_decision));
  configASSERT(mqtt_register_topic_handler("pairing", on_mqtt_pairing));
  configASSERT(
      mqtt_register_topic_handler("pairing-status", on_mqtt_pairing_status));
  servo_set_event_callback(on_servo_event);
  configASSERT(xTaskCreate(controller_task, "controller", 4096, NULL, 5,
                           NULL) == pdPASS);
}
