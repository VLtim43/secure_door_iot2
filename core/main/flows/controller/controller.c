#include "controller.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "components/mqtt/mqtt_connect.h"
#include "components/oled/OLED_display.h"
#include "components/rgb_led/rgb_led.h"
#include "components/servo/servo.h"
#include "door_sync/door_sync.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "rfid_controller/rfid_controller.h"
#include "totp_controller/totp_controller.h"

static const char* TAG = "controller";
enum {
  MAX_EVENT_PAYLOAD = 256,
  CONTROLLER_POLL_MS = 50,
  ERROR_FEEDBACK_US = 3000000,
  QR_DISPLAY_SECONDS = 30,
  SYNC_BLINK_US = 250000,
};

typedef enum {
  EVENT_CARD_READ,
  EVENT_CARD_REMOVED,
  EVENT_IR_LEFT,
  EVENT_IR_RIGHT,
  EVENT_PAIRING_CODE,
  EVENT_ACCESS_GRANTED,
  EVENT_DECISION,
  EVENT_PAIRING_SYNCED,
} event_type_t;

typedef struct {
  event_type_t type;
  union {
    char uid[64];
    char pairing_code[TOTP_CODE_MAX_LENGTH + 1];
    struct {
      char payload[MAX_EVENT_PAYLOAD];
      size_t length;
    } decision;
  } data;
} controller_event_t;

typedef struct {
  char code[DOOR_SYNC_CODE_LENGTH + 1];
} sync_update_t;

typedef struct {
  servo_event_t event;
  int seconds;
} servo_update_t;

typedef struct {
  char message[32];
} status_update_t;

static QueueHandle_t events;
static QueueHandle_t sync_updates;
static QueueHandle_t servo_updates;
static QueueHandle_t mqtt_updates;
static QueueHandle_t status_updates;

// Only the controller task reads or writes display and LED state.
static int64_t error_feedback_until_us;
static char sync_code[DOOR_SYNC_CODE_LENGTH + 1];
static int64_t next_sync_blink_us;
static bool sync_led_on;
static bool servo_open;
static rgb_led_color_t feedback_color;
static char main_text[48] = "Initializing...";
static char status_text[32] = "Initializing...";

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

// Queue an access grant, including the current debug-button shortcut.
void controller_access_granted(void) {
  controller_event_t event = {.type = EVENT_ACCESS_GRANTED};
  send_event(&event);
}

// Overwrite the one-slot mailbox so a cancel always supersedes a sync start.
void controller_door_sync_code(const char* code) {
  sync_update_t update = {0};
  if (code &&
      strlcpy(update.code, code, sizeof(update.code)) >= sizeof(update.code)) {
    return;
  }
  xQueueOverwrite(sync_updates, &update);
}

// Keep the newest MQTT connection status for the OLED icon.
void controller_mqtt_connected(bool connected) {
  xQueueOverwrite(mqtt_updates, &connected);
}

// Keep the latest Wi-Fi/time-sync message for the status screen.
void controller_show_status(const char* message) {
  if (!message) {
    return;
  }
  status_update_t update = {0};
  if (strlcpy(update.message, message, sizeof(update.message)) >=
      sizeof(update.message)) {
    return;
  }
  xQueueOverwrite(status_updates, &update);
}

// Copy a bounded MQTT decision before the MQTT callback's buffer is reused.
static void on_mqtt_decision(const char* payload, size_t length) {
  if (length == 0 || length > MAX_EVENT_PAYLOAD) {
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
  if (length == 0 || length > MAX_EVENT_PAYLOAD) {
    ESP_LOGW(TAG, "Invalid pairing message length");
    return;
  }

  controller_event_t event = {.type = EVENT_PAIRING_CODE};
  if (!totp_controller_parse_key(payload, length, event.data.pairing_code)) {
    ESP_LOGW(TAG, "Invalid pairing code");
    return;
  }
  send_event(&event);
  memset(event.data.pairing_code, 0, sizeof(event.data.pairing_code));
}

// Queue a confirmed TOTP pairing only when the message has a valid code.
static void on_mqtt_pairing_status(const char* payload, size_t length) {
  if (length == 0 || length > MAX_EVENT_PAYLOAD) {
    ESP_LOGW(TAG, "Invalid pairing status length");
    return;
  }

  controller_event_t event = {.type = EVENT_PAIRING_SYNCED};
  if (!totp_controller_parse_status(payload, length, event.data.pairing_code)) {
    ESP_LOGW(TAG, "Invalid pairing status");
    return;
  }

  send_event(&event);
  memset(event.data.pairing_code, 0, sizeof(event.data.pairing_code));
}

// Keep only the latest servo transition without blocking its timer callback.
static void on_servo_event(servo_event_t servo_event, int seconds) {
  // Servo timer callbacks must never block on the regular controller queue.
  servo_update_t update = {.event = servo_event, .seconds = seconds};
  xQueueOverwrite(servo_updates, &update);
}

// Give access feedback priority over the blinking door sync indicator.
static void update_led(void) {
  rgb_led_color_t color = feedback_color;
  if (color == RGB_LED_COLOR_OFF && sync_code[0] && sync_led_on) {
    color = RGB_LED_COLOR_CYAN;
  }
  rgb_led_set_color(color);
}

// Remember access feedback so sync blinking cannot overwrite it.
static void set_feedback_color(rgb_led_color_t color) {
  feedback_color = color;
  update_led();
}

// Keep the door sync code on screen while normal text changes in the background.
static void render_main(void) {
  if (sync_code[0]) {
    oled_display_show_sync_code(sync_code);
    return;
  }
  oled_display_show_text(main_text);
}

// Replacing the normal screen ends its temporary TOTP view.
static void show_main_text(const char* text) {
  totp_controller_clear_display();
  strlcpy(main_text, text, sizeof(main_text));
  render_main();
}

// Replace any timed error with the current access result.
static void show_access_feedback(const char* text, rgb_led_color_t color) {
  error_feedback_until_us = 0;
  show_main_text(text);
  set_feedback_color(color);
}

// Show a denial or error for three seconds.
static void show_error_feedback(const char* text) {
  show_main_text(text);
  set_feedback_color(RGB_LED_COLOR_RED);
  error_feedback_until_us = esp_timer_get_time() + ERROR_FEEDBACK_US;
}

// Return to the status view when an error or TOTP display times out.
static void expire_feedback(void) {
  if (error_feedback_until_us &&
      esp_timer_get_time() >= error_feedback_until_us) {
    error_feedback_until_us = 0;
    set_feedback_color(RGB_LED_COLOR_OFF);
    show_main_text(status_text);
  }

  if (totp_controller_tick()) {
    show_main_text(status_text);
  }
}

// Show the new door sync code, or restore the earlier view when it clears.
static void show_door_sync_code(const char* code) {
  strlcpy(sync_code, code, sizeof(sync_code));
  sync_led_on = false;
  next_sync_blink_us = 0;
  update_led();

  const char* totp_code = totp_controller_display_code();
  if (!sync_code[0] && totp_code) {
    oled_display_qrcode(totp_code);
    return;
  }
  render_main();
}

// Toggle cyan door sync feedback at a quarter-second interval.
static void blink_sync_led(void) {
  int64_t now = esp_timer_get_time();
  if (!sync_code[0] || now < next_sync_blink_us) {
    return;
  }
  sync_led_on = !sync_led_on;
  next_sync_blink_us = now + SYNC_BLINK_US;
  update_led();
}

// Remember the status even if another view has priority right now.
static void update_status_text(const char* message) {
  strlcpy(status_text, message, sizeof(status_text));
  if (!rfid_controller_pending() && !totp_controller_display_code()) {
    show_main_text(status_text);
  }
}

// Keep the icon up to date and show Ready once the broker connects.
static void update_mqtt_status(bool connected) {
  oled_display_set_mqtt_connected(connected);
  if (connected) {
    update_status_text("Ready");
  }
}

// Start the timed TOTP display without overwriting an active door sync code.
static void show_pairing_code(const char* code) {
  if (!totp_controller_begin(code, QR_DISPLAY_SECONDS)) {
    ESP_LOGW(TAG, "Invalid TOTP QR code");
    return;
  }

  error_feedback_until_us = 0;
  set_feedback_color(RGB_LED_COLOR_OFF);
  if (!sync_code[0]) {
    oled_display_qrcode(code);
  }
}

// Switch the active TOTP view to text without restarting its timer.
static void show_pairing_text(void) {
  const char* code = totp_controller_display_code();
  if (!code || sync_code[0]) {
    ESP_LOGI(TAG, "RIGHT ignored: pairing display inactive");
    return;
  }

  char display_text[TOTP_CODE_MAX_LENGTH + sizeof("Pairing code:\n")];
  snprintf(display_text, sizeof(display_text), "Pairing code:\n%s", code);
  oled_display_show_text(display_text);
}

// Restore the QR view without restarting the TOTP display timer.
static void show_pairing_qr(void) {
  const char* code = totp_controller_display_code();
  if (!code || sync_code[0]) {
    ESP_LOGI(TAG, "LEFT ignored: pairing display inactive");
    return;
  }
  oled_display_qrcode(code);
}

// Display the servo cycle without taking ownership of the servo timer.
static void show_servo_state(servo_event_t event, int seconds) {
  char message[32];
  switch (event) {
    case SERVO_EVENT_OPENING:
      servo_open = true;
      error_feedback_until_us = 0;
      show_main_text("Opening...");
      break;
    case SERVO_EVENT_COUNTDOWN:
      snprintf(message, sizeof(message), "Closing in:\n%d s", seconds);
      show_main_text(message);
      break;
    case SERVO_EVENT_CLOSING:
      show_main_text("Closing...");
      break;
    case SERVO_EVENT_CLOSED:
      servo_open = false;
      show_main_text(status_text);
      set_feedback_color(RGB_LED_COLOR_OFF);
      break;
  }
}

// Translate RFID lookup outcomes into access feedback or a servo request.
static void handle_rfid_result(rfid_result_t result) {
  switch (result) {
    case RFID_RESULT_CHECKING:
      show_access_feedback("Checking card...", RGB_LED_COLOR_BLUE);
      break;
    case RFID_RESULT_OFFLINE:
      show_error_feedback("Network offline");
      break;
    case RFID_RESULT_GRANTED:
      show_access_feedback("Access granted", RGB_LED_COLOR_GREEN);
      servo_request_open();
      break;
    case RFID_RESULT_DENIED:
      show_error_feedback("Access denied");
      break;
    case RFID_RESULT_TIMEOUT:
      show_error_feedback("Card timeout");
      break;
    case RFID_RESULT_NONE:
      break;
  }
}

// Apply mailboxes and expire timers on every controller iteration.
static void controller_tick(void) {
  sync_update_t sync_update;
  if (xQueueReceive(sync_updates, &sync_update, 0) == pdTRUE) {
    show_door_sync_code(sync_update.code);
    memset(sync_update.code, 0, sizeof(sync_update.code));
  }
  status_update_t status_update;
  if (xQueueReceive(status_updates, &status_update, 0) == pdTRUE) {
    update_status_text(status_update.message);
  }
  bool mqtt_connected;
  if (xQueueReceive(mqtt_updates, &mqtt_connected, 0) == pdTRUE) {
    update_mqtt_status(mqtt_connected);
  }
  handle_rfid_result(rfid_controller_tick());
  expire_feedback();
  servo_update_t servo_event;
  if (xQueueReceive(servo_updates, &servo_event, 0) == pdTRUE) {
    show_servo_state(servo_event.event, servo_event.seconds);
  }
  blink_sync_led();
}

// Route an input or backend message to the corresponding flow.
static void handle_event(controller_event_t* event) {
  switch (event->type) {
    case EVENT_CARD_READ:
      ESP_LOGI(TAG, "Card read");
      handle_rfid_result(rfid_controller_read(event->data.uid));
      break;
    case EVENT_CARD_REMOVED:
      if (!rfid_controller_pending() && !servo_open) {
        set_feedback_color(RGB_LED_COLOR_OFF);
      }
      break;
    case EVENT_IR_LEFT:
      show_pairing_qr();
      break;
    case EVENT_IR_RIGHT:
      show_pairing_text();
      break;
    case EVENT_PAIRING_CODE:
      show_pairing_code(event->data.pairing_code);
      memset(event->data.pairing_code, 0, sizeof(event->data.pairing_code));
      break;
    case EVENT_ACCESS_GRANTED:
      servo_request_open();
      break;
    case EVENT_DECISION:
      handle_rfid_result(rfid_controller_decision(event->data.decision.payload,
                                                  event->data.decision.length));
      break;
    case EVENT_PAIRING_SYNCED: {
      bool confirmed = totp_controller_confirm(event->data.pairing_code);
      memset(event->data.pairing_code, 0, sizeof(event->data.pairing_code));
      if (!confirmed) {
        ESP_LOGW(TAG, "Ignoring unmatched pairing status");
        break;
      }
      show_main_text("Device synced");
      break;
    }
  }
}

// Serialize inputs, status updates, and OLED/LED output on one task.
static void controller_task(void* arg) {
  (void)arg;
  controller_event_t event;

  while (true) {
    BaseType_t received =
        xQueueReceive(events, &event, pdMS_TO_TICKS(CONTROLLER_POLL_MS));
    controller_tick();
    if (received == pdTRUE) {
      handle_event(&event);
      controller_tick();
    }
  }
}

// Create queues and subscribe to MQTT topics before mqtt_start().
void controller_start(void) {
  events = xQueueCreate(8, sizeof(controller_event_t));
  sync_updates = xQueueCreate(1, sizeof(sync_update_t));
  servo_updates = xQueueCreate(1, sizeof(servo_update_t));
  mqtt_updates = xQueueCreate(1, sizeof(bool));
  status_updates = xQueueCreate(1, sizeof(status_update_t));
  if (!events || !sync_updates || !servo_updates || !mqtt_updates ||
      !status_updates) {
    ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
  }
  bool topics_registered =
      mqtt_register_topic_handler("decision", on_mqtt_decision) &&
      mqtt_register_topic_handler("pairing", on_mqtt_pairing) &&
      mqtt_register_topic_handler("pairing-status", on_mqtt_pairing_status);
  ESP_ERROR_CHECK(topics_registered ? ESP_OK : ESP_FAIL);
  servo_set_event_callback(on_servo_event);
  BaseType_t task_created =
      xTaskCreate(controller_task, "controller", 4096, NULL, 5, NULL);
  ESP_ERROR_CHECK(task_created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
