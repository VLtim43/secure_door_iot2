#include "mqtt_connect.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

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
#include "nvs_flash.h"
#include "secrets.h"

static const char* TAG = "mqtt_connect";
static const char* TIMESTAMP_TOPIC = "/test";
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

static void wifi_event_handler(void* arg, esp_event_base_t base,
                               int32_t event_id, void* data) {
  if (base == WIFI_EVENT && (event_id == WIFI_EVENT_STA_START ||
                             event_id == WIFI_EVENT_STA_DISCONNECTED)) {
    xEventGroupClearBits(wifi_events, WIFI_CONNECTED);
    esp_wifi_connect();
    return;
  }

  if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
    xEventGroupSetBits(wifi_events, WIFI_CONNECTED);
  }
}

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

static void init_nvs(void) {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
      err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);
}

static void connect_wifi(void) {
  init_nvs();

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
  xEventGroupWaitBits(wifi_events, WIFI_CONNECTED, pdFALSE, pdTRUE,
                      portMAX_DELAY);
}

static void sync_time(void) {
  esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
  ESP_ERROR_CHECK(esp_netif_sntp_init(&config));

  while (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(30000)) != ESP_OK) {
    ESP_LOGW(TAG, "Waiting for time sync");
  }
}

static void publish_timestamp(esp_mqtt_client_handle_t client) {
  char payload[32];
  snprintf(payload, sizeof(payload), "%lld", (long long)time(NULL));
  if (esp_mqtt_client_publish(client, TIMESTAMP_TOPIC, payload, 0, 0, 0) < 0) {
    ESP_LOGW(TAG, "Timestamp publish failed");
    return;
  }

  ESP_LOGI(TAG, "Published to %s: %s", TIMESTAMP_TOPIC, payload);
}

static void publish_task(void* arg) {
  esp_mqtt_client_handle_t client = arg;

  while (1) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    if (!mqtt_is_connected()) {
      continue;
    }

    publish_timestamp(client);
  }
}

void mqtt_start(void) {
  ESP_ERROR_CHECK(gpio_reset_pin(STATUS_LED_GPIO));
  ESP_ERROR_CHECK(gpio_set_direction(STATUS_LED_GPIO, GPIO_MODE_OUTPUT));
  ESP_ERROR_CHECK(gpio_set_level(STATUS_LED_GPIO, 0));

  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  esp_netif_create_default_wifi_sta();
  connect_wifi();
  sync_time();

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
  ESP_ERROR_CHECK(esp_mqtt_client_start(client));
  ESP_ERROR_CHECK(xTaskCreate(publish_task, "mqtt_publish", 4096, client, 5,
                             NULL) == pdPASS
                      ? ESP_OK
                      : ESP_ERR_NO_MEM);
}

bool mqtt_is_connected(void) {
  return mqtt_events && (xEventGroupGetBits(mqtt_events) & MQTT_CONNECTED);
}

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
