#include "door_sync.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "controller/controller.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mqtt/mqtt_connect.h"

static const char* TAG = "door_sync";
static const char ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
enum {
  SYNC_CODE_LENGTH = 8,
  SYNC_WINDOW_US = 120000000,
};

// Only the debug button task accesses this temporary code and its timers.
static char sync_code[SYNC_CODE_LENGTH + 1];
static int64_t deadline_us;
static long long issued_at;
static long long expires_at;

// Publish one code to AWS IoT, then show that same code for two minutes.
void door_sync_start(void) {
  if (!mqtt_is_connected()) {
    controller_network_status("Sync unavailable");
    return;
  }
  // Each character uses five random bits from the ESP32 hardware RNG.
  for (int i = 0; i < SYNC_CODE_LENGTH; i++) {
    uint32_t random;
    esp_fill_random(&random, sizeof(random));
    sync_code[i] = ALPHABET[random & 31];
  }
  sync_code[SYNC_CODE_LENGTH] = '\0';
  struct timeval now;
  gettimeofday(&now, NULL);
  issued_at = (long long)now.tv_sec * 1000000 + now.tv_usec;
  expires_at = (long long)now.tv_sec + SYNC_WINDOW_US / 1000000;
  if (mqtt_publish_door_sync("start", sync_code, issued_at, expires_at) < 0) {
    memset(sync_code, 0, sizeof(sync_code));
    issued_at = 0;
    expires_at = 0;
    controller_network_status("Sync unavailable");
    ESP_LOGW(TAG, "Could not queue sync announcement");
    return;
  }
  deadline_us = esp_timer_get_time() + SYNC_WINDOW_US;
  controller_door_sync_code(sync_code);
  ESP_LOGI(TAG, "Door sync code available for two minutes");
}

// Report whether the door sync window is currently open.
bool door_sync_is_active(void) {
  return deadline_us != 0;
}

// Clear local code state and ask the controller to hide the code.
static void stop_sync(void) {
  if (mqtt_publish_door_sync("cancel", sync_code, issued_at, expires_at) < 0) {
    ESP_LOGW(TAG, "Sync cancellation not queued; backend expiry still applies");
  }
  deadline_us = 0;
  memset(sync_code, 0, sizeof(sync_code));
  issued_at = 0;
  expires_at = 0;
  controller_door_sync_code(NULL);
}

// End an active sync window on a second double-click.
void door_sync_cancel(void) {
  if (!door_sync_is_active()) {
    return;
  }

  stop_sync();
  ESP_LOGI(TAG, "Door sync window closed");
}

// End and erase a sync code after its two-minute window.
void door_sync_tick(void) {
  if (!door_sync_is_active()) {
    return;
  }

  if (esp_timer_get_time() >= deadline_us) {
    stop_sync();
    ESP_LOGI(TAG, "Door sync window expired");
  }
}
