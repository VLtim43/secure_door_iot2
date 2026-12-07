#include "door_claim.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "controller/controller.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"

static const char* TAG = "door_claim";
static const char ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
enum {
  CLAIM_CODE_LENGTH = 8,
  CLAIM_WINDOW_US = 120000000,
};

// Only the debug button task accesses this temporary code and its timers.
static char claim_code[CLAIM_CODE_LENGTH + 1];
static int64_t deadline_us;

// Generate a temporary door-claim code and send it to the controller display.
void door_claim_start(void) {
  // Each character uses five random bits from the ESP32 hardware RNG.
  for (int i = 0; i < CLAIM_CODE_LENGTH; i++) {
    uint32_t random;
    esp_fill_random(&random, sizeof(random));
    claim_code[i] = ALPHABET[random & 31];
  }
  claim_code[CLAIM_CODE_LENGTH] = '\0';
  deadline_us = esp_timer_get_time() + CLAIM_WINDOW_US;
  controller_door_claim_code(claim_code);
  ESP_LOGI(TAG, "Door claim code available for two minutes");
}

// Report whether the physical door-claim window is currently open.
bool door_claim_is_active(void) {
  return deadline_us != 0;
}

// Clear local code state and ask the controller to hide the code.
static void stop_claim(void) {
  deadline_us = 0;
  memset(claim_code, 0, sizeof(claim_code));
  controller_door_claim_code(NULL);
}

// End an active claim window on a second double-click.
void door_claim_cancel(void) {
  if (!door_claim_is_active()) {
    return;
  }

  stop_claim();
  ESP_LOGI(TAG, "Door claim window closed");
}

// End and erase a claim code after its two-minute window.
void door_claim_tick(void) {
  if (!door_claim_is_active()) {
    return;
  }

  if (esp_timer_get_time() >= deadline_us) {
    stop_claim();
    ESP_LOGI(TAG, "Door claim window expired");
  }
}
