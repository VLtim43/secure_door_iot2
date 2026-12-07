#include "debug_button.h"

#include <stdbool.h>
#include <stdint.h>

#include "config/pins.h"
#include "controller/controller.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "door_claim/door_claim.h"

enum {
  DOUBLE_CLICK_WINDOW_US = 500000,
  HOLD_THRESHOLD_US = 700000,
};

// Debounce GPIO32 and distinguish door-open clicks from door-claim double-clicks.
static void debug_button_task(void* arg) {
  (void)arg;
  bool last_sample = false;
  bool stable_pressed = false;
  bool ignore_release = false;
  int stable_samples = 0;
  int64_t press_started_us = 0;
  int64_t single_click_deadline_us = 0;

  while (true) {
    // Debug button is active-low.
    bool pressed = gpio_get_level(BUTTON_GPIO) == 0;
    int64_t now = esp_timer_get_time();

    if (pressed != last_sample) {
      stable_samples = 0;
    }

    last_sample = pressed;
    if (stable_samples < 2) {
      stable_samples++;
    }
    if (stable_samples >= 2 && pressed != stable_pressed) {
      stable_pressed = pressed;
      if (pressed) {
        press_started_us = now;
        ignore_release = single_click_deadline_us != 0;
        // A second press cancels the pending single-click door-open request.
        single_click_deadline_us = 0;
      } else if (ignore_release &&
                 now - press_started_us < HOLD_THRESHOLD_US) {
        if (door_claim_is_active()) {
          door_claim_cancel();
        } else {
          door_claim_start();
        }
      } else if (!ignore_release &&
                 now - press_started_us < HOLD_THRESHOLD_US) {
        single_click_deadline_us = now + DOUBLE_CLICK_WINDOW_US;
        // A longer hold has no action.
      }
    }
    if (single_click_deadline_us && now >= single_click_deadline_us &&
        !pressed) {
      single_click_deadline_us = 0;
      controller_access_granted();
    }
    door_claim_tick();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// Configure the active-low debug input and launch its polling task.
void debug_button_start(void) {
  gpio_config_t button_config = {
      .pin_bit_mask = 1ULL << BUTTON_GPIO,
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_ENABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  ESP_ERROR_CHECK(gpio_config(&button_config));
  configASSERT(xTaskCreate(debug_button_task, "debug_button", 2048, NULL, 5,
                           NULL) == pdPASS);
}
