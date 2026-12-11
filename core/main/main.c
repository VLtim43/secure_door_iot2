#include "components/debug_button/debug_button.h"
#include "components/ir/ir_remote.h"
#include "components/mqtt/mqtt_connect.h"
#include "components/oled/OLED_display.h"
#include "components/rgb_led/rgb_led.h"
#include "components/rfid/rfid.h"
#include "components/servo/servo.h"
#include "components/serial_console/serial_console.h"
#include "esp_err.h"
#include "controller/controller.h"
#include "nvs_flash.h"

// Prepare NVS for Wi-Fi and the saved door sync status.
static void init_nvs(void) {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
      err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);
}

// Start hardware, event handlers, and input tasks before MQTT connects.
void app_main(void) {
  init_nvs();

  rgb_led_start();
  oled_display_start();
  servo_start();
  controller_start();
  serial_console_start();
  debug_button_start();
  ir_remote_start();
  rfid_start();
  mqtt_start();
}
