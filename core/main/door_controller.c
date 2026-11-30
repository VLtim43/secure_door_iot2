#include "door_controller.h"

#include <string.h>

#include "cJSON.h"
#include "display/led/rgb_led.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt/mqtt_connect.h"

static const char* TAG = "door";
enum { MAX_UID_LENGTH = 64, MAX_DECISION_LENGTH = 512, QUEUE_DEPTH = 4 };

typedef enum {
  DOOR_EVENT_CARD_READ,
  DOOR_EVENT_DECISION,
} door_event_type_t;

typedef struct {
  door_event_type_t type;
  union {
    char uid[MAX_UID_LENGTH];
    struct {
      char payload[MAX_DECISION_LENGTH];
      size_t length;
    } decision;
  };
} door_event_t;

static QueueHandle_t events;

void door_controller_card_read(const char* uid) {
  if (!events || !uid) {
    return;
  }

  door_event_t event = {.type = DOOR_EVENT_CARD_READ};
  if (strlcpy(event.uid, uid, sizeof(event.uid)) >= sizeof(event.uid)) {
    ESP_LOGW(TAG, "Card UID too long");
    return;
  }
  if (xQueueSend(events, &event, 0) != pdTRUE) {
    ESP_LOGW(TAG, "Card event queue full");
  }
}

static void on_card_decision(const char* payload, size_t length) {
  if (!events || length > MAX_DECISION_LENGTH) {
    ESP_LOGW(TAG, "Decision too large");
    return;
  }

  door_event_t event = {.type = DOOR_EVENT_DECISION};
  memcpy(event.decision.payload, payload, length);
  event.decision.length = length;
  if (xQueueSend(events, &event, 0) != pdTRUE) {
    ESP_LOGW(TAG, "Decision event queue full");
  }
}

static void handle_decision(const char* payload, size_t length) {
  cJSON* message = cJSON_ParseWithLength(payload, length);
  if (!message) {
    ESP_LOGW(TAG, "Invalid decision message");
    return;
  }

  const cJSON* uid = cJSON_GetObjectItemCaseSensitive(message, "uid");
  const cJSON* decision = cJSON_GetObjectItemCaseSensitive(message, "decision");
  if (cJSON_IsString(uid) && cJSON_IsString(decision)) {
    ESP_LOGI(TAG, "Card %s: %s", uid->valuestring, decision->valuestring);
    if (strcmp(decision->valuestring, "yes") == 0) {
      rgb_led_set_color(RGB_LED_COLOR_GREEN);
    } else if (strcmp(decision->valuestring, "no") == 0) {
      rgb_led_set_color(RGB_LED_COLOR_RED);
    }
  } else {
    ESP_LOGW(TAG, "Decision missing uid or decision");
  }
  cJSON_Delete(message);
}

static void controller_task(void* arg) {
  (void)arg;
  door_event_t event;
  while (xQueueReceive(events, &event, portMAX_DELAY) == pdTRUE) {
    switch (event.type) {
      case DOOR_EVENT_CARD_READ:
        if (mqtt_publish_card_uid(event.uid) < 0) {
          ESP_LOGW(TAG, "Card read not queued (MQTT offline or outbox full)");
        }
        break;
      case DOOR_EVENT_DECISION:
        handle_decision(event.decision.payload, event.decision.length);
        break;
    }
  }
}

void door_controller_start(void) {
  events = xQueueCreate(QUEUE_DEPTH, sizeof(door_event_t));
  configASSERT(events);
  ESP_ERROR_CHECK(mqtt_register_topic_handler("decision", on_card_decision)
                      ? ESP_OK : ESP_FAIL);
  configASSERT(xTaskCreate(controller_task, "door_controller", 4096, NULL, 5,
                           NULL) == pdPASS);
}
