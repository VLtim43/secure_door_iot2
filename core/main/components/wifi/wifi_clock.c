#include "wifi_clock.h"

#include <string.h>

#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "controller/controller.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "nvs.h"
#include "secrets.h"

static const char* TAG = "wifi_clock";
static EventGroupHandle_t wifi_events;
static esp_timer_handle_t offline_timer;
static int64_t offline_until_us;
static const EventBits_t WIFI_CONNECTED = BIT0;
enum {
  NETWORK_WAIT_MS = 10000,
  OFFLINE_SIMULATION_SECONDS = 30,
};

typedef struct {
  uint8_t ssid[32];
  uint8_t password[64];
} wifi_credentials_t;

// Save both credentials together so boot never reads a half-updated pair.
esp_err_t wifi_clock_save_credentials(const char* ssid, const char* password) {
  wifi_credentials_t credentials = {0};
  size_t ssid_length = strlen(ssid);
  size_t password_length = strlen(password);
  if (ssid_length == 0 || ssid_length > sizeof(credentials.ssid) ||
      (password_length > 0 && password_length < 8) ||
      password_length > sizeof(credentials.password) ||
      (password_length == sizeof(credentials.password) &&
       strspn(password, "0123456789abcdefABCDEF") != password_length)) {
    return ESP_ERR_INVALID_ARG;
  }

  memcpy(credentials.ssid, ssid, ssid_length);
  memcpy(credentials.password, password, password_length);
  nvs_handle_t storage;
  esp_err_t err = nvs_open("wifi_setup", NVS_READWRITE, &storage);
  if (err != ESP_OK) {
    return err;
  }
  err = nvs_set_blob(storage, "credentials", &credentials, sizeof(credentials));
  if (err == ESP_OK) {
    err = nvs_commit(storage);
  }
  nvs_close(storage);
  return err;
}

// Prefer the USB-provisioned network; keep compiled defaults for existing devices.
static void load_wifi_credentials(wifi_sta_config_t* station) {
  wifi_credentials_t credentials;
  nvs_handle_t storage;
  if (nvs_open("wifi_setup", NVS_READONLY, &storage) == ESP_OK) {
    size_t length = sizeof(credentials);
    esp_err_t err = nvs_get_blob(storage, "credentials", &credentials, &length);
    nvs_close(storage);
    if (err == ESP_OK && length == sizeof(credentials) && credentials.ssid[0]) {
      memcpy(station->ssid, credentials.ssid, sizeof(station->ssid));
      memcpy(station->password, credentials.password, sizeof(station->password));
      return;
    }
  }
  strlcpy((char*)station->ssid, WIFI_SSID, sizeof(station->ssid));
  strlcpy((char*)station->password, WIFI_PASSWORD, sizeof(station->password));
}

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
      if (esp_timer_get_time() >= offline_until_us) {
        esp_wifi_connect();
      }
      break;
    case WIFI_EVENT_STA_DISCONNECTED: {
      xEventGroupClearBits(wifi_events, WIFI_CONNECTED);
      controller_update_wifi_connection(false);
      const wifi_event_sta_disconnected_t* disconnected = data;
      ESP_LOGW(TAG, "WiFi disconnected (reason %d)", disconnected->reason);
      controller_show_network_status("WiFi offline");
      if (esp_timer_get_time() >= offline_until_us) {
        esp_wifi_connect();
      }
      break;
    }
  }
}

bool wifi_clock_is_connected(void) {
  return wifi_events && (xEventGroupGetBits(wifi_events) & WIFI_CONNECTED);
}

static void finish_offline_simulation(void* arg) {
  (void)arg;
  offline_until_us = 0;
  esp_wifi_connect();
  controller_show_network_status("WiFi reconnecting");
}

// Drop Wi-Fi without changing credentials, then reconnect after 30 seconds.
void wifi_clock_simulate_offline(void) {
  if (!offline_timer) {
    return;
  }
  offline_until_us = esp_timer_get_time() +
                     (int64_t)OFFLINE_SIMULATION_SECONDS * 1000000;
  esp_timer_stop(offline_timer);
  ESP_ERROR_CHECK(esp_timer_start_once(
      offline_timer, (uint64_t)OFFLINE_SIMULATION_SECONDS * 1000000));
  ESP_ERROR_CHECK(esp_wifi_disconnect());
  controller_show_network_status("WiFi test off");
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
  const esp_timer_create_args_t timer_args = {
      .callback = finish_offline_simulation,
      .name = "wifi_offline",
  };
  ESP_ERROR_CHECK(esp_timer_create(&timer_args, &offline_timer));

  wifi_config_t wifi_config = {0};
  load_wifi_credentials(&wifi_config.sta);
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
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
      controller_show_network_status("Time sync off");
    }
  }
}
