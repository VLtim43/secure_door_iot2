#include "controller.h"

#include <string.h>

#include "display/OLED/OLED_display.h"
#include "display/led/rgb_led.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char* TAG = "controller";

typedef enum {
  EVENT_CARD_READ,
  EVENT_CARD_REMOVED,
  EVENT_IR_DIGIT,
  EVENT_SHOW_QRCODE,
} event_type_t;

typedef struct {
  event_type_t type;
  char uid[64];
  int digit;
  char qr_text[64];
} controller_event_t;

static QueueHandle_t events;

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

static void controller_task(void* arg) {
  (void)arg;
  controller_event_t event;

  while (xQueueReceive(events, &event, portMAX_DELAY) == pdTRUE) {
    switch (event.type) {
      case EVENT_CARD_READ:
        ESP_LOGI(TAG, "Card read: %s", event.uid);
        rgb_led_set_color(RGB_LED_COLOR_BLUE);
        break;
      case EVENT_CARD_REMOVED:
        rgb_led_set_color(RGB_LED_COLOR_OFF);
        break;
      case EVENT_IR_DIGIT:
        ESP_LOGI(TAG, "IR digit: %d", event.digit);
        break;
      case EVENT_SHOW_QRCODE:
        oled_display_qrcode(event.qr_text);
        break;
    }
  }
}

void controller_start(void) {
  events = xQueueCreate(8, sizeof(controller_event_t));
  configASSERT(events);
  configASSERT(xTaskCreate(controller_task, "controller", 4096, NULL, 5,
                           NULL) == pdPASS);
}
