#include "mqtt_connect.h"

#include <stdio.h>
#include <string.h>

#include "controller/controller.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "secrets.h"

static const char* TAG = "mqtt_connect";
static const gpio_num_t STATUS_LED_GPIO = GPIO_NUM_2;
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

static EventGroupHandle_t wifi_events;
static EventGroupHandle_t mqtt_events;
static esp_mqtt_client_handle_t client;
static const EventBits_t WIFI_CONNECTED = BIT0;
static const EventBits_t MQTT_CONNECTED = BIT0;

// Register a door-specific MQTT suffix before the client starts.
bool mqtt_register_topic_handler(const char* suffix,
                                 mqtt_message_handler_t handler) {
  if (client || !suffix || !*suffix || *suffix == '/' ||
      suffix[strlen(suffix) - 1] == '/' || strpbrk(suffix, "+#") || !handler ||
      topic_handler_count >= MAX_TOPIC_HANDLERS) {
    return false;
  }

  char topic[MAX_TOPIC_LENGTH];
  int length = snprintf(topic, sizeof(topic), "doors/%s/%s", THING_NAME, suffix);
  if (length < 0 || (size_t)length >= sizeof(topic)) {
    return false;
  }

  for (size_t i = 0; i < topic_handler_count; i++) {
    if (strcmp(topic_handlers[i].topic, topic) == 0) {
      return false;
    }
  }

  topic_handler_t* entry = &topic_handlers[topic_handler_count++];
  memcpy(entry->topic, topic, (size_t)length + 1);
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

// Retry Wi-Fi on disconnect and forward connectivity changes to the OLED.
static void wifi_event_handler(void* arg, esp_event_base_t base,
                               int32_t event_id, void* data) {
  if (base == WIFI_EVENT && (event_id == WIFI_EVENT_STA_START ||
                              event_id == WIFI_EVENT_STA_DISCONNECTED)) {
    xEventGroupClearBits(wifi_events, WIFI_CONNECTED);
    if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
      const wifi_event_sta_disconnected_t* disconnected = data;
      ESP_LOGW(TAG, "WiFi disconnected (reason %d)", disconnected->reason);
      controller_network_status("WiFi offline");
    }
    esp_wifi_connect();
    return;
  }

  if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
    xEventGroupSetBits(wifi_events, WIFI_CONNECTED);
    controller_network_status("WiFi connected");
  }
}

// Track AWS IoT status, subscribe to topics, and dispatch incoming data.
static void mqtt_event_handler(void* arg, esp_event_base_t base,
                               int32_t event_id, void* data) {
  if (event_id == MQTT_EVENT_CONNECTED) {
    xEventGroupSetBits(mqtt_events, MQTT_CONNECTED);
    controller_mqtt_connected(true);
    gpio_set_level(STATUS_LED_GPIO, 1);
    ESP_LOGI(TAG, "Connected to AWS IoT");
    for (size_t i = 0; i < topic_handler_count; i++) {
      if (esp_mqtt_client_subscribe(client, topic_handlers[i].topic, 1) < 0) {
        ESP_LOGW(TAG, "Subscription failed: %s", topic_handlers[i].topic);
      }
    }
    return;
  }

  if (event_id == MQTT_EVENT_DISCONNECTED) {
    incoming_handler = NULL;
    xEventGroupClearBits(mqtt_events, MQTT_CONNECTED);
    controller_mqtt_connected(false);
    controller_network_status("AWS offline");
    gpio_set_level(STATUS_LED_GPIO, 0);
    ESP_LOGW(TAG, "MQTT disconnected; reconnecting automatically");
    return;
  }

  if (event_id == MQTT_EVENT_DATA) {
    handle_incoming_data((esp_mqtt_event_handle_t)data);
    return;
  }

  if (event_id == MQTT_EVENT_SUBSCRIBED) {
    ESP_LOGI(TAG, "MQTT subscription acknowledged");
  }
}

// Configure station Wi-Fi; connection retries come from the event callback.
static void start_wifi(void) {
  wifi_events = xEventGroupCreate();
  configASSERT(wifi_events);

  wifi_init_config_t wifi_init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&wifi_init));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             wifi_event_handler, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                             wifi_event_handler, NULL));

  wifi_config_t wifi_config = {0};
  strlcpy((char*)wifi_config.sta.ssid, WIFI_SSID, sizeof(wifi_config.sta.ssid));
  strlcpy((char*)wifi_config.sta.password, WIFI_PASSWORD,
          sizeof(wifi_config.sta.password));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
  ESP_ERROR_CHECK(esp_wifi_start());
}

// Wait for Wi-Fi and clock sync without blocking the rest of the firmware.
static void network_task(void* arg) {
  (void)arg;
  esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
  ESP_ERROR_CHECK(esp_netif_sntp_init(&config));

  while (true) {
    EventBits_t connected = xEventGroupWaitBits(
        wifi_events, WIFI_CONNECTED, pdFALSE, pdTRUE, pdMS_TO_TICKS(10000));
    if (!(connected & WIFI_CONNECTED)) {
      controller_network_status("WiFi offline");
      continue;
    }
    if (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000)) == ESP_OK) {
      break;
    }
    if (xEventGroupGetBits(wifi_events) & WIFI_CONNECTED) {
      ESP_LOGW(TAG, "Waiting for time sync");
      controller_network_status("Time sync offline");
    }
  }

  controller_network_status("Connecting AWS...");
  ESP_ERROR_CHECK(esp_mqtt_client_start(client));
  vTaskDelete(NULL);
}

// Prepare Wi-Fi, MQTT credentials, and the background network startup task.
void mqtt_start(void) {
  ESP_ERROR_CHECK(gpio_reset_pin(STATUS_LED_GPIO));
  ESP_ERROR_CHECK(gpio_set_direction(STATUS_LED_GPIO, GPIO_MODE_OUTPUT));
  ESP_ERROR_CHECK(gpio_set_level(STATUS_LED_GPIO, 0));

  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  esp_netif_create_default_wifi_sta();
  controller_network_status("Connecting WiFi...");
  start_wifi();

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
  ESP_ERROR_CHECK(xTaskCreate(network_task, "network_start", 4096, NULL, 5,
                              NULL) == pdPASS
                      ? ESP_OK
                      : ESP_ERR_NO_MEM);
}

// Report whether the MQTT broker connection is currently established.
bool mqtt_is_connected(void) {
  return mqtt_events && (xEventGroupGetBits(mqtt_events) & MQTT_CONNECTED);
}

// Enqueue an RFID request with its correlation ID to the door's MQTT topic.
int mqtt_publish_card_uid(const char* uid, const char* request_id) {
  if (!client || !mqtt_is_connected() || !uid || !request_id) {
    return -1;
  }

  char topic[96];
  char payload[160];
  int topic_len = snprintf(topic, sizeof(topic), "doors/%s/card-read", THING_NAME);
  int payload_len = snprintf(payload, sizeof(payload),
                             "{\"uid\":\"%s\",\"request_id\":\"%s\"}", uid,
                             request_id);
  if (topic_len < 0 || (size_t)topic_len >= sizeof(topic) ||
      payload_len < 0 || (size_t)payload_len >= sizeof(payload)) {
    ESP_LOGW(TAG, "Card topic or payload too long");
    return -1;
  }

  // Queue a QoS 1 event without blocking the RFID scanner on network I/O.
  return esp_mqtt_client_enqueue(client, topic, payload, payload_len, 1, 0, 0);
}

// Send the displayed code and its window timestamps on the door sync topic.
int mqtt_publish_door_sync(const char* action, const char* code,
                           long long issued_at, long long expires_at) {
  if (!client || !mqtt_is_connected() || !action || !code) {
    return -1;
  }
  char topic[96];
  char payload[160];
  int topic_len = snprintf(topic, sizeof(topic), "doors/%s/sync", THING_NAME);
  int payload_len = snprintf(
      payload, sizeof(payload),
      "{\"action\":\"%s\",\"code\":\"%s\",\"issued_at\":%lld,"
      "\"expires_at\":%lld}",
      action, code, issued_at, expires_at);
  if (topic_len < 0 || (size_t)topic_len >= sizeof(topic) ||
      payload_len < 0 || (size_t)payload_len >= sizeof(payload)) {
    return -1;
  }
  return esp_mqtt_client_enqueue(client, topic, payload, payload_len, 1, 0, 0);
}
