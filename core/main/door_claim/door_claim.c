#include "door_claim.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "controller/controller.h"
#include "display/led/rgb_led.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"

static const char* TAG = "door_claim";
static const char ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
enum {
  CLAIM_CODE_LENGTH = 8,
  CLAIM_WINDOW_US = 120000000,
  BLINK_INTERVAL_US = 250000,
};

// Only the debug button task accesses this temporary code and its timers.
static char claim_code[CLAIM_CODE_LENGTH + 1];
static int64_t deadline_us;
static int64_t next_blink_us;
static bool led_on;

void door_claim_start(void) {
  // Each character uses five random bits from the ESP32 hardware RNG.
  for (int i = 0; i < CLAIM_CODE_LENGTH; i++) {
    uint32_t random;
    esp_fill_random(&random, sizeof(random));
    claim_code[i] = ALPHABET[random & 31];
  }
  claim_code[CLAIM_CODE_LENGTH] = '\0';
  deadline_us = esp_timer_get_time() + CLAIM_WINDOW_US;
  next_blink_us = 0;
  led_on = false;
  controller_door_claim_code(claim_code);
  ESP_LOGI(TAG, "Door claim code available for two minutes");
}

bool door_claim_is_active(void) {
  return deadline_us != 0;
}

static void stop_claim(void) {
  deadline_us = 0;
  memset(claim_code, 0, sizeof(claim_code));
  rgb_led_set_color(RGB_LED_COLOR_OFF);
  controller_door_claim_code(NULL);
}

void door_claim_cancel(void) {
  if (!door_claim_is_active()) {
    return;
  }

  stop_claim();
  ESP_LOGI(TAG, "Door claim window closed");
}

void door_claim_tick(void) {
  if (!door_claim_is_active()) {
    return;
  }

  int64_t now = esp_timer_get_time();
  if (now >= deadline_us) {
    stop_claim();
    ESP_LOGI(TAG, "Door claim window expired");
    return;
  }

  if (now < next_blink_us) {
    return;
  }
  led_on = !led_on;
  rgb_led_set_color(led_on ? RGB_LED_COLOR_CYAN : RGB_LED_COLOR_OFF);
  next_blink_us = now + BLINK_INTERVAL_US;
}
