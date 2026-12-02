#include "controller/controller.h"
#include "display/OLED/OLED_display.h"
#include "display/led/rgb_led.h"
#include "ir/ir_remote.h"
#include "mqtt/mqtt_connect.h"
#include "rfid/rfid.h"
#include "servo/servo.h"

void app_main(void) {
  rgb_led_start();
  oled_display_start();
  servo_start();
  controller_start();
  ir_remote_start();
  rfid_start();
  mqtt_start();
}
