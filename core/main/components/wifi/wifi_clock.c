#include "wifi_clock.h"

#include <string.h>

#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "controller/controller.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "secrets.h"

static const char* TAG = "wifi_clock";
static EventGroupHandle_t wifi_events;
static const EventBits_t WIFI_CONNECTED = BIT0;
enum { NETWORK_WAIT_MS = 10000 };

// Reconnect on disconnect and track whether the station has an IP address.
static void on_wifi_event(void* arg, esp_event_base_t base, int32_t event_id,
                          void* data) {
  (void)arg;
  if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
    xEventGroupSetBits(wifi_events, WIFI_CONNECTED);
    controller_update_wifi_connection(true);
    controller_show_network_status("WiFi connected");
    return;
  }
  if (base != WIFI_EVENT) {
    return;
  }

  switch (event_id) {
    case WIFI_EVENT_STA_START:
      xEventGroupClearBits(wifi_events, WIFI_CONNECTED);
      controller_update_wifi_connection(false);
      esp_wifi_connect();
      break;
    case WIFI_EVENT_STA_DISCONNECTED: {
      xEventGroupClearBits(wifi_events, WIFI_CONNECTED);
      const wifi_event_sta_disconnected_t* disconnected = data;
      ESP_LOGW(TAG, "WiFi disconnected (reason %d)", disconnected->reason);
      controller_show_network_status("WiFi offline");
      esp_wifi_connect();
      break;
    }
  }
}

// Set up the station and start asynchronous connection attempts.
void wifi_clock_start(void) {
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  esp_netif_create_default_wifi_sta();
  controller_show_network_status("Connecting WiFi");

  wifi_events = xEventGroupCreate();
  ESP_ERROR_CHECK(wifi_events ? ESP_OK : ESP_ERR_NO_MEM);
  wifi_init_config_t wifi_init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&wifi_init));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             on_wifi_event, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                             on_wifi_event, NULL));

  wifi_config_t wifi_config = {0};
  strlcpy((char*)wifi_config.sta.ssid, WIFI_SSID, sizeof(wifi_config.sta.ssid));
  strlcpy((char*)wifi_config.sta.password, WIFI_PASSWORD,
          sizeof(wifi_config.sta.password));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
  ESP_ERROR_CHECK(esp_wifi_start());
}

// A valid clock is needed for MQTT TLS and for Unix sync window timestamps.
void wifi_clock_wait_for_sync(void) {
  esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
  ESP_ERROR_CHECK(esp_netif_sntp_init(&config));

  while (true) {
    EventBits_t connected = xEventGroupWaitBits(
        wifi_events, WIFI_CONNECTED, pdFALSE, pdTRUE,
        pdMS_TO_TICKS(NETWORK_WAIT_MS));
    if (!(connected & WIFI_CONNECTED)) {
      controller_show_network_status("WiFi offline");
      continue;
    }
    if (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(NETWORK_WAIT_MS)) == ESP_OK) {
      return;
    }
    if (xEventGroupGetBits(wifi_events) & WIFI_CONNECTED) {
      ESP_LOGW(TAG, "Waiting for time sync");
      controller_show_network_status("Time sync offline");
    }
  }
}
