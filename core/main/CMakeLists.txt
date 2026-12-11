idf_component_register(
  SRCS
    "main.c"
    "controller/controller.c"
    "controller/rfid_access/rfid_access.c"
    "components/debug_button/debug_button.c"
    "components/ir/ir_remote.c"
    "components/mqtt/mqtt_connect.c"
    "components/oled/OLED_display.c"
    "components/rgb_led/rgb_led.c"
    "components/rfid/rfid.c"
    "components/servo/servo.c"
    "components/serial_console/serial_console.c"
    "components/wifi/wifi_clock.c"
  INCLUDE_DIRS "."
  REQUIRES console esp_driver_gpio esp_driver_rmt esp_driver_i2c esp_driver_ledc esp_wifi esp_event esp_netif esp_timer nvs_flash mqtt rc522 esp_ssd1306 qrcodegen
)
