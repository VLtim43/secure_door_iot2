#include "door_sync.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/time.h>

#include "components/mqtt/mqtt_connect.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "flows/controller/controller.h"

static const char* TAG = "door_sync";
static const char ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
enum {
  SYNC_WINDOW_SECONDS = 120,
  MICROS_PER_SECOND = 1000000,
};

typedef struct {
  char code[DOOR_SYNC_CODE_LENGTH + 1];
  int64_t deadline_us;
  int64_t issued_at_us;
  int64_t expires_at_s;
} sync_window_t;

// The button task owns the window. Local expiry uses the monotonic clock.
static sync_window_t window;

// AWS expects the issue time in Unix microseconds and expiry in Unix seconds.
static bool queue_sync_message(const char* action, const sync_window_t* sync) {
  char payload[160];
  int length =
      snprintf(payload, sizeof(payload),
               "{\"action\":\"%s\",\"code\":\"%s\",\"issued_at\":%" PRId64
               ",\"expires_at\":%" PRId64 "}",
               action, sync->code, sync->issued_at_us, sync->expires_at_s);
  if (length < 0 || (size_t)length >= sizeof(payload)) {
    return false;
  }
  return mqtt_enqueue("sync", payload, (size_t)length);
}

// Publish one code to AWS IoT, then show that same code for two minutes.
static void start_sync(void) {
  if (!mqtt_is_connected()) {
    controller_show_status("Sync unavailable");
    return;
  }

  sync_window_t next_window = {0};
  // Each character uses five random bits from the ESP32 hardware RNG.
  uint8_t random_bytes[DOOR_SYNC_CODE_LENGTH];
  esp_fill_random(random_bytes, sizeof(random_bytes));
  for (int i = 0; i < DOOR_SYNC_CODE_LENGTH; i++) {
    next_window.code[i] = ALPHABET[random_bytes[i] & 31];
  }
  struct timeval now;
  if (gettimeofday(&now, NULL) != 0) {
    controller_show_status("Sync unavailable");
    ESP_LOGW(TAG, "Could not read clock for sync announcement");
    return;
  }
  next_window.issued_at_us =
      (int64_t)now.tv_sec * MICROS_PER_SECOND + now.tv_usec;
  next_window.expires_at_s = (int64_t)now.tv_sec + SYNC_WINDOW_SECONDS;

  if (!queue_sync_message("start", &next_window)) {
    controller_show_status("Sync unavailable");
    ESP_LOGW(TAG, "Could not queue sync announcement");
    return;
  }

  next_window.deadline_us =
      esp_timer_get_time() + (int64_t)SYNC_WINDOW_SECONDS * MICROS_PER_SECOND;
  window = next_window;
  controller_door_sync_code(window.code);
  ESP_LOGI(TAG, "Door sync code available for two minutes");
}

// Close an active window on request or when its deadline passes.
void stop_sync(bool cancel_now) {
  if (!window.deadline_us ||
      (!cancel_now && esp_timer_get_time() < window.deadline_us)) {
    return;
  }

  if (!queue_sync_message("cancel", &window)) {
    ESP_LOGW(TAG, "Sync cancellation not queued; backend expiry still applies");
  }
  window = (sync_window_t){0};
  controller_door_sync_code(NULL);
  ESP_LOGI(TAG, "Door sync window %s", cancel_now ? "closed" : "expired");
}

// Let another double-click cancel the active window.
void door_sync_toggle(void) {
  if (!window.deadline_us) {
    start_sync();
    return;
  }

  stop_sync(true);
}
