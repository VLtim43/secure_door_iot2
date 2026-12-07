idf_component_register(SRCS "main.c" "controller/controller.c" "controller/rfid_controller/rfid_controller.c" "controller/totp_controller/totp_controller.c" "debug_button/debug_button.c" "door_claim/door_claim.c" "servo/servo.c" "mqtt/mqtt_connect.c" "display/led/rgb_led.c" "display/OLED/OLED_display.c" "rfid/rfid.c" "ir/ir_remote.c"
                        INCLUDE_DIRS "."
                        REQUIRES esp_driver_gpio esp_driver_rmt esp_driver_i2c esp_driver_ledc esp_wifi esp_event esp_netif esp_timer nvs_flash mqtt rc522 esp_ssd1306 qrcodegen)
