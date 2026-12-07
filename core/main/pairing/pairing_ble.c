#include "pairing_ble.h"

#include <stdbool.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "display/led/rgb_led.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"

static const char* TAG = "pairing_ble";
static const char* DEVICE_NAME = "SecureDoor";
enum { PAIRING_WINDOW_US = 120000000, BLINK_INTERVAL_US = 250000 };

static atomic_bool host_ready;
static atomic_bool pairing_active;
static atomic_uint_least16_t connection_handle;
static uint8_t own_addr_type;
// Only the debug button task reads or writes these timestamps.
static int64_t pairing_deadline_us;
static int64_t next_blink_us;
static bool led_on;

static int on_gap_event(struct ble_gap_event* event, void* arg);

static void start_advertising(void) {
  if (!atomic_load(&pairing_active) || !atomic_load(&host_ready) ||
      atomic_load(&connection_handle) != BLE_HS_CONN_HANDLE_NONE ||
      ble_gap_adv_active()) {
    return;
  }

  struct ble_hs_adv_fields fields = {0};
  fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  fields.name = (uint8_t*)DEVICE_NAME;
  fields.name_len = strlen(DEVICE_NAME);
  fields.name_is_complete = 1;
  int rc = ble_gap_adv_set_fields(&fields);
  if (rc != 0) {
    ESP_LOGE(TAG, "BLE advertising data failed: %d", rc);
    return;
  }

  struct ble_gap_adv_params params = {0};
  params.conn_mode = BLE_GAP_CONN_MODE_UND;
  params.disc_mode = BLE_GAP_DISC_MODE_GEN;
  rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &params,
                         on_gap_event, NULL);
  if (rc != 0) {
    ESP_LOGE(TAG, "BLE advertising failed: %d", rc);
    return;
  }
  ESP_LOGI(TAG, "Advertising as %s", DEVICE_NAME);
}

static int on_gap_event(struct ble_gap_event* event, void* arg) {
  (void)arg;
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (event->connect.status == 0) {
        atomic_store(&connection_handle, event->connect.conn_handle);
        ESP_LOGI(TAG, "Phone connected over BLE");
      } else {
        start_advertising();
      }
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      atomic_store(&connection_handle, BLE_HS_CONN_HANDLE_NONE);
      start_advertising();
      break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
      start_advertising();
      break;
    default:
      break;
  }
  return 0;
}

static void on_host_sync(void) {
  int rc = ble_hs_util_ensure_addr(0);
  if (rc != 0) {
    ESP_LOGE(TAG, "BLE identity address failed: %d", rc);
    return;
  }
  rc = ble_hs_id_infer_auto(0, &own_addr_type);
  if (rc != 0) {
    ESP_LOGE(TAG, "BLE address selection failed: %d", rc);
    return;
  }
  atomic_store(&host_ready, true);
  start_advertising();
}

static void host_task(void* arg) {
  (void)arg;
  nimble_port_run();
  nimble_port_freertos_deinit();
}

void pairing_ble_init(void) {
  atomic_store(&connection_handle, BLE_HS_CONN_HANDLE_NONE);
  ESP_ERROR_CHECK(nimble_port_init());
#if CONFIG_BT_NIMBLE_GAP_SERVICE
  ESP_ERROR_CHECK(ble_svc_gap_device_name_set(DEVICE_NAME));
#endif
  ble_hs_cfg.sync_cb = on_host_sync;
  nimble_port_freertos_init(host_task);
}

void pairing_ble_start(void) {
  pairing_deadline_us = esp_timer_get_time() + PAIRING_WINDOW_US;
  next_blink_us = 0;
  led_on = false;
  atomic_store(&pairing_active, true);
  start_advertising();
  ESP_LOGI(TAG, "Pairing mode enabled for two minutes");
}

void pairing_ble_tick(void) {
  if (!atomic_load(&pairing_active)) {
    return;
  }

  int64_t now = esp_timer_get_time();
  if (now >= pairing_deadline_us) {
    atomic_store(&pairing_active, false);
    if (ble_gap_adv_active()) {
      ble_gap_adv_stop();
    }
    uint16_t handle = atomic_load(&connection_handle);
    if (handle != BLE_HS_CONN_HANDLE_NONE) {
      ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);
    }
    rgb_led_set_color(RGB_LED_COLOR_OFF);
    ESP_LOGI(TAG, "Pairing mode expired");
    return;
  }

  if (now < next_blink_us) {
    return;
  }
  led_on = !led_on;
  rgb_led_set_color(led_on ? RGB_LED_COLOR_BLUE : RGB_LED_COLOR_OFF);
  next_blink_us = now + BLINK_INTERVAL_US;
}
