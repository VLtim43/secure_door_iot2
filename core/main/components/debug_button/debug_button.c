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

// 1. Debounce the button and distinguish a click, double-click, or hold.
// 2. Send a debug-open or sync-toggle request to the controller.
// 3. Ignore holds.

enum {
  DOUBLE_CLICK_WINDOW_US = 500000,
  HOLD_THRESHOLD_US = 700000,
  BUTTON_POLL_MS = 20,
  DEBOUNCE_SAMPLES = 2,
};

typedef struct {
  int64_t press_started_us;
  int64_t single_click_deadline_us;
  bool second_press;
} button_gesture_t;

// A second press suppresses the first click; a long release triggers nothing.
static void handle_button_edge(button_gesture_t* gesture, bool pressed,
                               int64_t now) {
  if (pressed) {
    gesture->press_started_us = now;
    gesture->second_press = gesture->single_click_deadline_us != 0;
    gesture->single_click_deadline_us = 0;
    return;
  }
  if (now - gesture->press_started_us >= HOLD_THRESHOLD_US) {
    return;
  }
  if (gesture->second_press) {
    controller_request_sync_toggle();
    return;
  }
  gesture->single_click_deadline_us = now + DOUBLE_CLICK_WINDOW_US;
}

// Debounce GPIO32 and distinguish door-open clicks from door sync double-clicks.
static void debug_button_task(void* arg) {
  (void)arg;
  bool last_sample = false;
  bool stable_pressed = false;
  int stable_samples = 0;
  button_gesture_t gesture = {0};

  while (true) {
    // Debug button is active-low.
    bool pressed = gpio_get_level(BUTTON_GPIO) == 0;
    int64_t now = esp_timer_get_time();

    if (pressed != last_sample) {
      stable_samples = 0;
    }

    last_sample = pressed;
    if (stable_samples < DEBOUNCE_SAMPLES) {
      stable_samples++;
    }
    if (stable_samples >= DEBOUNCE_SAMPLES && pressed != stable_pressed) {
      stable_pressed = pressed;
      handle_button_edge(&gesture, pressed, now);
    }
    if (gesture.single_click_deadline_us &&
        now >= gesture.single_click_deadline_us && !pressed) {
      gesture.single_click_deadline_us = 0;
      controller_request_debug_open();
    }
    vTaskDelay(pdMS_TO_TICKS(BUTTON_POLL_MS));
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
  BaseType_t task_created =
      xTaskCreate(debug_button_task, "debug_button", 2048, NULL, 5, NULL);
  ESP_ERROR_CHECK(task_created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
