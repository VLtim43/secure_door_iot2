#include "rfid_controller.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mqtt/mqtt_connect.h"

static const char* TAG = "rfid_controller";
enum { REPLY_TIMEOUT_US = 15000000 };

static struct {
  bool active;
  char uid[64];
  char request_id[17];
  int64_t deadline_us;
} pending;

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
  if (mqtt_publish_card_uid(pending.uid, pending.request_id) < 0) {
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

  const cJSON* uid = cJSON_GetObjectItemCaseSensitive(message, "uid");
  const cJSON* request_id =
      cJSON_GetObjectItemCaseSensitive(message, "request_id");
  const cJSON* decision = cJSON_GetObjectItemCaseSensitive(message, "decision");
  if (!pending.active || !cJSON_IsString(uid) || !cJSON_IsString(request_id) ||
      !cJSON_IsString(decision) || !uid->valuestring ||
      !request_id->valuestring || !decision->valuestring ||
      strcmp(uid->valuestring, pending.uid) != 0 ||
      strcmp(request_id->valuestring, pending.request_id) != 0) {
    ESP_LOGW(TAG, "Ignoring unmatched card decision");
    cJSON_Delete(message);
    return RFID_RESULT_NONE;
  }

  rfid_result_t result = RFID_RESULT_NONE;
  if (strcmp(decision->valuestring, "yes") == 0) {
    result = RFID_RESULT_GRANTED;
  } else if (strcmp(decision->valuestring, "no") == 0) {
    result = RFID_RESULT_DENIED;
  }
  if (result != RFID_RESULT_NONE) {
    pending.active = false;
    memset(pending.uid, 0, sizeof(pending.uid));
  }
  cJSON_Delete(message);
  return result;
}
