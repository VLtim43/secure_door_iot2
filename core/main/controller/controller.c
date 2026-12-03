#include "controller.h"

#include <stdbool.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "config/pins.h"
#include "display/OLED/OLED_display.h"
#include "display/led/rgb_led.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt/mqtt_connect.h"
#include "servo/servo.h"

static const char* TAG = "controller";
enum {
  CARD_REPLY_TIMEOUT_US = 15000000,
  ERROR_FEEDBACK_US = 3000000,
  DECISION_PAYLOAD_SIZE = 256,
  QR_MAX_SECONDS = 30,
  QR_MAX_TEXT_LENGTH = 20,
};

typedef enum {
  EVENT_CARD_READ,
  EVENT_CARD_REMOVED,
  EVENT_IR_DIGIT,
  EVENT_IR_LEFT,
  EVENT_IR_RIGHT,
  EVENT_SHOW_QRCODE,
  EVENT_ACCESS_GRANTED,
  EVENT_SERVO_STATE,
  EVENT_DECISION,
  EVENT_PAIRING_SYNCED,
  EVENT_MQTT_STATUS,
} event_type_t;

typedef struct {
  event_type_t type;
  char uid[64];
  int digit;
  char qr_text[64];
  char pairing_code[QR_MAX_TEXT_LENGTH + 1];
  servo_event_t servo_event;
  int seconds;
  char decision_payload[DECISION_PAYLOAD_SIZE];
  size_t decision_length;
  bool mqtt_connected;
} controller_event_t;

typedef struct {
  bool active;
  char uid[64];
  char request_id[17];
  int64_t deadline_us;
} pending_request_t;

static QueueHandle_t events;
// Only the controller task reads or writes this deadline.
static int64_t error_feedback_until_us;
static int64_t qr_until_us;
static char active_qr_text[QR_MAX_TEXT_LENGTH + 1];
static int64_t pairing_expires_us;
static char last_pairing_code[QR_MAX_TEXT_LENGTH + 1];

static void show_main(const char* text) {
  qr_until_us = 0;
  memset(active_qr_text, 0, sizeof(active_qr_text));
  oled_display_show_text(text);
}

static void show_error(const char* text) {
  show_main(text);
  rgb_led_set_color(RGB_LED_COLOR_RED);
  error_feedback_until_us = esp_timer_get_time() + ERROR_FEEDBACK_US;
}

static void clear_expired_error(void) {
  if (!error_feedback_until_us ||
      esp_timer_get_time() < error_feedback_until_us) {
    return;
  }

  error_feedback_until_us = 0;
  rgb_led_set_color(RGB_LED_COLOR_OFF);
  show_main("Initializing...");
}

static void clear_expired_qr(void) {
  if (!qr_until_us || esp_timer_get_time() < qr_until_us) {
    return;
  }

  show_main("Initializing...");
}

static void clear_expired_pairing(void) {
  if (!pairing_expires_us || esp_timer_get_time() < pairing_expires_us) {
    return;
  }

  pairing_expires_us = 0;
  memset(last_pairing_code, 0, sizeof(last_pairing_code));
}

static void debug_button_task(void* arg) {
  (void)arg;
  bool last_sample = false;
  bool stable_pressed = false;
  int stable_samples = 0;

  while (true) {
    // Debug button is active-low.
    bool pressed = gpio_get_level(BUTTON_GPIO) == 0;

    if (pressed != last_sample) {
      stable_samples = 0;
    }
    last_sample = pressed;
    if (stable_samples < 2) {
      stable_samples++;
    }
    if (stable_samples >= 2 && pressed != stable_pressed) {
      stable_pressed = pressed;
      if (pressed) {
        // One open request per debounced press; holding button does not repeat.
        controller_access_granted();
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

static void send_event(const controller_event_t* event) {
  if (!events || xQueueSend(events, event, 0) != pdTRUE) {
    ESP_LOGW(TAG, "Event queue unavailable or full");
  }
}

void controller_card_read(const char* uid) {
  if (!uid) {
    return;
  }

  controller_event_t event = {.type = EVENT_CARD_READ};
  if (strlcpy(event.uid, uid, sizeof(event.uid)) >= sizeof(event.uid)) {
    ESP_LOGW(TAG, "Card UID too long");
    return;
  }
  send_event(&event);
}

void controller_card_removed(void) {
  controller_event_t event = {.type = EVENT_CARD_REMOVED};
  send_event(&event);
}

void controller_ir_digit(int digit) {
  controller_event_t event = {.type = EVENT_IR_DIGIT, .digit = digit};
  send_event(&event);
}

void controller_ir_left(void) {
  controller_event_t event = {.type = EVENT_IR_LEFT};
  send_event(&event);
}

void controller_ir_right(void) {
  controller_event_t event = {.type = EVENT_IR_RIGHT};
  send_event(&event);
}

void controller_show_qrcode(const char* text) {
  if (!text) {
    return;
  }

  controller_event_t event = {.type = EVENT_SHOW_QRCODE};
  if (strlcpy(event.qr_text, text, sizeof(event.qr_text)) >=
      sizeof(event.qr_text)) {
    ESP_LOGW(TAG, "QR text too long");
    return;
  }
  send_event(&event);
}

void controller_access_granted(void) {
  controller_event_t event = {.type = EVENT_ACCESS_GRANTED};
  send_event(&event);
}

void controller_mqtt_connected(bool connected) {
  controller_event_t event = {
      .type = EVENT_MQTT_STATUS,
      .mqtt_connected = connected,
  };
  send_event(&event);
}

static void on_mqtt_decision(const char* payload, size_t length) {
  if (length == 0 || length > DECISION_PAYLOAD_SIZE) {
    ESP_LOGW(TAG, "Invalid decision length");
    return;
  }

  controller_event_t event = {
      .type = EVENT_DECISION,
      .decision_length = length,
  };
  memcpy(event.decision_payload, payload, length);
  send_event(&event);
}

static bool qr_text_is_valid(const char* text) {
  size_t length = strlen(text);
  if (length == 0 || length > QR_MAX_TEXT_LENGTH) {
    return false;
  }

  for (const char* c = text; *c; c++) {
    if ((*c < 'A' || *c > 'Z') && (*c < '0' || *c > '9')) {
      return false;
    }
  }
  return true;
}

// Queue a valid pairing code for the controller to show as a QR code.
static void on_mqtt_pairing(const char* payload, size_t length) {
  if (length == 0 || length > DECISION_PAYLOAD_SIZE) {
    ESP_LOGW(TAG, "Invalid pairing message length");
    return;
  }

  cJSON* message = cJSON_ParseWithLength(payload, length);
  if (!message) {
    ESP_LOGW(TAG, "Invalid pairing JSON");
    return;
  }

  const cJSON* code = cJSON_GetObjectItemCaseSensitive(message, "code");
  if (cJSON_IsString(code) && code->valuestring &&
      qr_text_is_valid(code->valuestring)) {
    controller_show_qrcode(code->valuestring);
  } else {
    ESP_LOGW(TAG, "Invalid pairing code");
  }
  cJSON_Delete(message);
}

// Queue a confirmed pairing only when the message contains a valid code.
static void on_mqtt_pairing_status(const char* payload, size_t length) {
  if (length == 0 || length > DECISION_PAYLOAD_SIZE) {
    ESP_LOGW(TAG, "Invalid pairing status length");
    return;
  }

  cJSON* message = cJSON_ParseWithLength(payload, length);
  if (!message) {
    ESP_LOGW(TAG, "Invalid pairing status JSON");
    return;
  }

  const cJSON* status = cJSON_GetObjectItemCaseSensitive(message, "status");
  const cJSON* code = cJSON_GetObjectItemCaseSensitive(message, "code");
  if (!cJSON_IsString(status) || !status->valuestring ||
      strcmp(status->valuestring, "synced") != 0 || !cJSON_IsString(code) ||
      !code->valuestring || !qr_text_is_valid(code->valuestring)) {
    ESP_LOGW(TAG, "Invalid pairing status");
    cJSON_Delete(message);
    return;
  }

  controller_event_t event = {.type = EVENT_PAIRING_SYNCED};
  strlcpy(event.pairing_code, code->valuestring, sizeof(event.pairing_code));
  send_event(&event);
  cJSON_Delete(message);
}

static void show_qr_for_seconds(const char* text, int seconds) {
  if (!qr_text_is_valid(text)) {
    ESP_LOGW(TAG, "QR text must be 1-20 uppercase letters or digits");
    return;
  }

  error_feedback_until_us = 0;
  strlcpy(active_qr_text, text, sizeof(active_qr_text));
  strlcpy(last_pairing_code, text, sizeof(last_pairing_code));
  pairing_expires_us = esp_timer_get_time() + 120000000;
  oled_display_qrcode(text);
  qr_until_us = esp_timer_get_time() + (int64_t)seconds * 1000000;
}

static void show_pairing_text(void) {
  if (!qr_until_us || !active_qr_text[0]) {
    ESP_LOGI(TAG, "RIGHT ignored: pairing display inactive");
    return;
  }

  char display_text[sizeof(active_qr_text) + 16];
  snprintf(display_text, sizeof(display_text), "Pairing code:\n%s",
           active_qr_text);
  // Do not call show_main(): it would end the pairing display.
  oled_display_show_text(display_text);
}

static void show_pairing_qr(void) {
  if (!qr_until_us || !active_qr_text[0]) {
    ESP_LOGI(TAG, "LEFT ignored: pairing display inactive");
    return;
  }

  oled_display_qrcode(active_qr_text);
}

static void check_card_timeout(pending_request_t* pending) {
  if (!pending->active || esp_timer_get_time() < pending->deadline_us) {
    return;
  }

  pending->active = false;
  ESP_LOGW(TAG, "Card decision timed out");
  show_error("Card timeout");
}

static void request_card_decision(const char* uid, pending_request_t* pending) {
  if (pending->active) {
    ESP_LOGI(TAG, "Card request already pending");
    return;
  }

  error_feedback_until_us = 0;
  snprintf(pending->request_id, sizeof(pending->request_id), "%08" PRIx32
           "%08" PRIx32, esp_random(), esp_random());
  strlcpy(pending->uid, uid, sizeof(pending->uid));
  pending->active = true;
  pending->deadline_us = esp_timer_get_time() + CARD_REPLY_TIMEOUT_US;
  if (mqtt_publish_card_uid(pending->uid, pending->request_id) < 0) {
    pending->active = false;
    ESP_LOGW(TAG, "Card not sent (MQTT offline or outbox full)");
    show_error("Network offline");
    return;
  }

  show_main("Checking card...");
  rgb_led_set_color(RGB_LED_COLOR_BLUE);
}

static void handle_decision(const controller_event_t* event,
                            pending_request_t* pending) {
  cJSON* message = cJSON_ParseWithLength(event->decision_payload,
                                         event->decision_length);
  if (!message) {
    ESP_LOGW(TAG, "Invalid decision JSON");
    return;
  }

  const cJSON* uid = cJSON_GetObjectItemCaseSensitive(message, "uid");
  const cJSON* request_id =
      cJSON_GetObjectItemCaseSensitive(message, "request_id");
  const cJSON* decision = cJSON_GetObjectItemCaseSensitive(message, "decision");
  if (!pending->active || !cJSON_IsString(uid) || !cJSON_IsString(request_id) ||
      !cJSON_IsString(decision) ||
      strcmp(uid->valuestring, pending->uid) != 0 ||
      strcmp(request_id->valuestring, pending->request_id) != 0) {
    ESP_LOGW(TAG, "Ignoring unmatched card decision");
    cJSON_Delete(message);
    return;
  }

  if (strcmp(decision->valuestring, "yes") == 0) {
    pending->active = false;
    error_feedback_until_us = 0;
    show_main("Access granted");
    rgb_led_set_color(RGB_LED_COLOR_GREEN);
    controller_access_granted();
  } else if (strcmp(decision->valuestring, "no") == 0) {
    pending->active = false;
    show_error("Access denied");
  } else {
    ESP_LOGW(TAG, "Unknown card decision");
  }
  cJSON_Delete(message);
}

static void on_servo_event(servo_event_t servo_event, int seconds) {
  controller_event_t event = {
      .type = EVENT_SERVO_STATE,
      .servo_event = servo_event,
      .seconds = seconds,
  };
  send_event(&event);
}

static void show_servo_state(const controller_event_t* event) {
  char message[32];
  switch (event->servo_event) {
    case SERVO_EVENT_OPENING:
      error_feedback_until_us = 0;
      show_main("Opening...");
      break;
    case SERVO_EVENT_COUNTDOWN:
      snprintf(message, sizeof(message), "Closing in:\n%d s", event->seconds);
      show_main(message);
      break;
    case SERVO_EVENT_CLOSING:
      show_main("Closing...");
      break;
    case SERVO_EVENT_CLOSED:
      show_main("Initializing...");
      rgb_led_set_color(RGB_LED_COLOR_OFF);
      break;
  }
}

static void controller_task(void* arg) {
  (void)arg;
  controller_event_t event;
  pending_request_t pending = {0};

  while (true) {
    if (xQueueReceive(events, &event,
                        pending.active || error_feedback_until_us || qr_until_us ||
                                pairing_expires_us
                          ? pdMS_TO_TICKS(100)
                          : portMAX_DELAY) !=
        pdTRUE) {
      check_card_timeout(&pending);
      clear_expired_error();
      clear_expired_qr();
      clear_expired_pairing();
      continue;
    }
    check_card_timeout(&pending);
    clear_expired_error();
    clear_expired_qr();
    clear_expired_pairing();
    switch (event.type) {
      case EVENT_CARD_READ:
        ESP_LOGI(TAG, "Card read: %s", event.uid);
        request_card_decision(event.uid, &pending);
        break;
      case EVENT_CARD_REMOVED:
        if (!pending.active) {
          rgb_led_set_color(RGB_LED_COLOR_OFF);
        }
        break;
      case EVENT_IR_DIGIT:
        ESP_LOGI(TAG, "IR digit: %d", event.digit);
        break;
      case EVENT_IR_LEFT:
        show_pairing_qr();
        break;
      case EVENT_IR_RIGHT:
        show_pairing_text();
        break;
      case EVENT_SHOW_QRCODE:
        show_qr_for_seconds(event.qr_text, QR_MAX_SECONDS);
        memset(event.qr_text, 0, sizeof(event.qr_text));
        break;
      case EVENT_ACCESS_GRANTED:
        servo_request_open();
        break;
      case EVENT_SERVO_STATE:
        show_servo_state(&event);
        break;
      case EVENT_DECISION:
        handle_decision(&event, &pending);
        break;
      case EVENT_PAIRING_SYNCED:
        if (!pairing_expires_us ||
            strcmp(event.pairing_code, last_pairing_code) != 0) {
          ESP_LOGW(TAG, "Ignoring unmatched pairing status");
          break;
        }
        pairing_expires_us = 0;
        memset(last_pairing_code, 0, sizeof(last_pairing_code));
        show_main("Device synced");
        break;
      case EVENT_MQTT_STATUS:
        oled_display_set_mqtt_connected(event.mqtt_connected);
        break;
    }
  }
}

void controller_start(void) {
  gpio_config_t button_config = {
      .pin_bit_mask = 1ULL << BUTTON_GPIO,
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_ENABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  ESP_ERROR_CHECK(gpio_config(&button_config));

  events = xQueueCreate(8, sizeof(controller_event_t));
  configASSERT(events);
  configASSERT(mqtt_register_topic_handler("decision", on_mqtt_decision));
  configASSERT(mqtt_register_topic_handler("pairing", on_mqtt_pairing));
  configASSERT(
      mqtt_register_topic_handler("pairing-status", on_mqtt_pairing_status));
  servo_set_event_callback(on_servo_event);
  configASSERT(xTaskCreate(controller_task, "controller", 4096, NULL, 5,
                           NULL) == pdPASS);
  configASSERT(xTaskCreate(debug_button_task, "debug_button", 2048, NULL, 5,
                           NULL) == pdPASS);
}
