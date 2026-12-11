#include "mqtt_connect.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "components/wifi/wifi_clock.h"
#include "config/pins.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "controller/controller.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "secrets.h"

static const char* TAG = "mqtt_connect";
enum { MAX_TOPIC_HANDLERS = 8, MAX_TOPIC_LENGTH = 96, MAX_MESSAGE_LENGTH = 512 };

typedef struct {
  char topic[MAX_TOPIC_LENGTH];
  mqtt_message_handler_t handler;
} topic_handler_t;

static topic_handler_t topic_handlers[MAX_TOPIC_HANDLERS];
static size_t topic_handler_count;
static char incoming_payload[MAX_MESSAGE_LENGTH];
static mqtt_message_handler_t incoming_handler;
static int incoming_length;

static EventGroupHandle_t mqtt_events;
static esp_mqtt_client_handle_t client;
static const EventBits_t MQTT_CONNECTED = BIT0;
static size_t subscription_ack_count;

// Build the shared topic prefix for subscriptions and publishes.
static bool format_door_topic(char topic[MAX_TOPIC_LENGTH], const char* suffix) {
  int length =
      snprintf(topic, MAX_TOPIC_LENGTH, "doors/%s/%s", THING_NAME, suffix);
  return length >= 0 && length < MAX_TOPIC_LENGTH;
}

// Register a door-specific MQTT suffix before the client starts.
bool mqtt_register_topic_handler(const char* suffix,
                                 mqtt_message_handler_t handler) {
  if (client || !suffix || !*suffix || *suffix == '/' ||
      suffix[strlen(suffix) - 1] == '/' || strpbrk(suffix, "+#") || !handler ||
      topic_handler_count >= MAX_TOPIC_HANDLERS) {
    return false;
  }

  char topic[MAX_TOPIC_LENGTH];
  if (!format_door_topic(topic, suffix)) {
    return false;
  }

  for (size_t i = 0; i < topic_handler_count; i++) {
    if (strcmp(topic_handlers[i].topic, topic) == 0) {
      return false;
    }
  }

  topic_handler_t* entry = &topic_handlers[topic_handler_count++];
  strlcpy(entry->topic, topic, sizeof(entry->topic));
  entry->handler = handler;
  return true;
}

// Reassemble bounded MQTT chunks and dispatch complete subscribed messages.
static void handle_incoming_data(esp_mqtt_event_handle_t event) {
  if (event->current_data_offset == 0) {
    incoming_handler = NULL;
    incoming_length = 0;
    if (event->total_data_len > MAX_MESSAGE_LENGTH ||
        event->total_data_len < 0) {
      ESP_LOGW(TAG, "Dropping oversized MQTT message");
      return;
    }

    for (size_t i = 0; i < topic_handler_count; i++) {
      size_t length = strlen(topic_handlers[i].topic);
      if (event->topic_len >= 0 && (size_t)event->topic_len == length &&
          memcmp(event->topic, topic_handlers[i].topic, length) == 0) {
        incoming_handler = topic_handlers[i].handler;
        incoming_length = event->total_data_len;
        break;
      }
    }
  }

  if (!incoming_handler || event->current_data_offset < 0 ||
      event->data_len < 0 || event->current_data_offset > incoming_length ||
      event->data_len > incoming_length - event->current_data_offset) {
    return;
  }

  memcpy(incoming_payload + event->current_data_offset, event->data,
         event->data_len);
  if (event->current_data_offset + event->data_len == incoming_length) {
    mqtt_message_handler_t handler = incoming_handler;
    incoming_handler = NULL;
    handler(incoming_payload, (size_t)incoming_length);
    memset(incoming_payload, 0, (size_t)incoming_length);
  }
}

// Track AWS IoT status, subscribe to topics, and dispatch incoming data.
static void mqtt_event_handler(void* arg, esp_event_base_t base,
                               int32_t event_id, void* data) {
  (void)arg;
  (void)base;
  if (event_id == MQTT_EVENT_CONNECTED) {
    xEventGroupClearBits(mqtt_events, MQTT_CONNECTED);
    subscription_ack_count = 0;
    gpio_set_level(MQTT_STATUS_LED_GPIO, 1);
    ESP_LOGI(TAG, "Connected to AWS IoT");
    for (size_t i = 0; i < topic_handler_count; i++) {
      if (esp_mqtt_client_subscribe(client, topic_handlers[i].topic, 1) < 0) {
        ESP_LOGW(TAG, "Subscription failed: %s", topic_handlers[i].topic);
      }
    }
    if (topic_handler_count == 0) {
      xEventGroupSetBits(mqtt_events, MQTT_CONNECTED);
      controller_update_mqtt_connection(true);
    }
    return;
  }

  if (event_id == MQTT_EVENT_DISCONNECTED) {
    incoming_handler = NULL;
    xEventGroupClearBits(mqtt_events, MQTT_CONNECTED);
    controller_update_mqtt_connection(false);
    controller_show_network_status("AWS offline");
    gpio_set_level(MQTT_STATUS_LED_GPIO, 0);
    ESP_LOGW(TAG, "MQTT disconnected; reconnecting automatically");
    return;
  }

  if (event_id == MQTT_EVENT_DATA) {
    handle_incoming_data((esp_mqtt_event_handle_t)data);
    return;
  }

  if (event_id == MQTT_EVENT_SUBSCRIBED) {
    ESP_LOGI(TAG, "MQTT subscription acknowledged");
    if (subscription_ack_count < topic_handler_count) {
      subscription_ack_count++;
    }
    if (subscription_ack_count == topic_handler_count) {
      xEventGroupSetBits(mqtt_events, MQTT_CONNECTED);
      controller_update_mqtt_connection(true);
      ESP_LOGI(TAG, "MQTT ready; all subscriptions active");
    }
  }
}

// Start the MQTT client once Wi-Fi and clock sync are ready.
static void start_mqtt_task(void* arg) {
  (void)arg;

  wifi_clock_wait_for_sync();
  controller_show_network_status("Connecting AWS");
  ESP_ERROR_CHECK(esp_mqtt_client_start(client));
  vTaskDelete(NULL);
}

// Prepare Wi-Fi, MQTT credentials, and the background network startup task.
void mqtt_start(void) {
  ESP_ERROR_CHECK(gpio_reset_pin(MQTT_STATUS_LED_GPIO));
  ESP_ERROR_CHECK(gpio_set_direction(MQTT_STATUS_LED_GPIO, GPIO_MODE_OUTPUT));
  ESP_ERROR_CHECK(gpio_set_level(MQTT_STATUS_LED_GPIO, 0));

  wifi_clock_start();

  static char broker_uri[256];
  int length = snprintf(broker_uri, sizeof(broker_uri), "mqtts://%s:8883",
                        IOT_ENDPOINT);
  configASSERT(length > 0 && (size_t)length < sizeof(broker_uri));

  esp_mqtt_client_config_t config = {
      .broker.address.uri = broker_uri,
      .broker.verification.certificate = ROOT_CA,
      .credentials.client_id = THING_NAME,
      .credentials.authentication.certificate = DEVICE_CERT,
      .credentials.authentication.key = PRIVATE_KEY,
  };
  client = esp_mqtt_client_init(&config);
  configASSERT(client);

  mqtt_events = xEventGroupCreate();
  configASSERT(mqtt_events);
  ESP_ERROR_CHECK(esp_mqtt_client_register_event(client, MQTT_EVENT_ANY,
                                                  mqtt_event_handler, NULL));
  ESP_ERROR_CHECK(xTaskCreate(start_mqtt_task, "network_start", 4096, NULL, 5,
                              NULL) == pdPASS
                      ? ESP_OK
                      : ESP_ERR_NO_MEM);
}

// Report whether the MQTT broker connection is currently established.
bool mqtt_is_connected(void) {
  return mqtt_events && (xEventGroupGetBits(mqtt_events) & MQTT_CONNECTED);
}

// Queue without blocking the calling task on network I/O.
bool mqtt_enqueue(const char* suffix, const char* payload, size_t length) {
  if (!client || !mqtt_is_connected() || !suffix || !payload || length == 0 ||
      length > INT_MAX) {
    return false;
  }
  char topic[MAX_TOPIC_LENGTH];
  if (!format_door_topic(topic, suffix)) {
    ESP_LOGW(TAG, "MQTT topic too long");
    return false;
  }
  return esp_mqtt_client_enqueue(client, topic, payload, (int)length, 1, 0,
                                 0) >= 0;
}
