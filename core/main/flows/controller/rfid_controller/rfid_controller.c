#include "rfid_controller.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "components/mqtt/mqtt_connect.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"

static const char* TAG = "rfid_controller";
enum { REPLY_TIMEOUT_US = 15000000 };

static struct {
  bool active;
  char uid[64];
  char request_id[17];
  int64_t deadline_us;
} pending;

// Send the pending UID and correlation ID using the RFID request format.
static bool queue_card_request(void) {
  char payload[160];
  int length = snprintf(payload, sizeof(payload),
                        "{\"uid\":\"%s\",\"request_id\":\"%s\"}",
                        pending.uid, pending.request_id);
  if (length < 0 || (size_t)length >= sizeof(payload)) {
    ESP_LOGW(TAG, "Card payload too long");
    return false;
  }
  return mqtt_enqueue("card-read", payload, (size_t)length);
}

// Report whether a card is awaiting its matching backend decision.
bool rfid_controller_pending(void) {
  return pending.active;
}

// Start one RFID lookup with a unique request ID and timeout.
rfid_result_t rfid_controller_read(const char* uid) {
  if (pending.active || !uid) {
    return RFID_RESULT_NONE;
  }

  snprintf(pending.request_id, sizeof(pending.request_id), "%08" PRIx32
           "%08" PRIx32, esp_random(), esp_random());
  if (strlcpy(pending.uid, uid, sizeof(pending.uid)) >= sizeof(pending.uid)) {
    return RFID_RESULT_NONE;
  }
  pending.active = true;
  pending.deadline_us = esp_timer_get_time() + REPLY_TIMEOUT_US;
  if (!queue_card_request()) {
    pending.active = false;
    memset(pending.uid, 0, sizeof(pending.uid));
    ESP_LOGW(TAG, "Card request not sent (MQTT offline or outbox full)");
    return RFID_RESULT_OFFLINE;
  }
  return RFID_RESULT_CHECKING;
}

// Fail a pending RFID lookup when its backend reply takes too long.
rfid_result_t rfid_controller_tick(void) {
  if (!pending.active || esp_timer_get_time() < pending.deadline_us) {
    return RFID_RESULT_NONE;
  }

  pending.active = false;
  memset(pending.uid, 0, sizeof(pending.uid));
  ESP_LOGW(TAG, "Card decision timed out");
  return RFID_RESULT_TIMEOUT;
}

// Accept only a decision matching the current UID and request ID.
rfid_result_t rfid_controller_decision(const char* payload, size_t length) {
  cJSON* message = cJSON_ParseWithLength(payload, length);
  if (!message) {
    ESP_LOGW(TAG, "Invalid decision JSON");
    return RFID_RESULT_NONE;
  }

  const char* uid = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(message, "uid"));
  const char* request_id = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(message, "request_id"));
  const char* decision = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(message, "decision"));
  if (!pending.active || !uid || !request_id || !decision ||
      strcmp(uid, pending.uid) != 0 ||
      strcmp(request_id, pending.request_id) != 0) {
    ESP_LOGW(TAG, "Ignoring unmatched card decision");
    cJSON_Delete(message);
    return RFID_RESULT_NONE;
  }

  rfid_result_t result = RFID_RESULT_NONE;
  if (strcmp(decision, "yes") == 0) {
    result = RFID_RESULT_GRANTED;
  } else if (strcmp(decision, "no") == 0) {
    result = RFID_RESULT_DENIED;
  }
  if (result != RFID_RESULT_NONE) {
    pending.active = false;
    memset(pending.uid, 0, sizeof(pending.uid));
  }
  cJSON_Delete(message);
  return result;
}
