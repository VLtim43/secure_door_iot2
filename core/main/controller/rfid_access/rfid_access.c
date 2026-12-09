#include "rfid_access.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "components/mqtt/mqtt_connect.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"

static const char* TAG = "rfid_access";
enum {
  CARD_UID_MAX_LENGTH = 64,
  REQUEST_ID_LENGTH = 16,
  DECISION_TIMEOUT_US = 15000000,
};

typedef struct {
  bool pending;
  char uid[CARD_UID_MAX_LENGTH];
  char request_id[REQUEST_ID_LENGTH + 1];
  int64_t deadline_us;
} card_request_t;

static card_request_t request;

bool rfid_access_is_pending(void) {
  return request.pending;
}

static void clear_card_request(void) {
  request.pending = false;
  memset(request.uid, 0, sizeof(request.uid));
  memset(request.request_id, 0, sizeof(request.request_id));
  request.deadline_us = 0;
}

static bool publish_card_request(void) {
  char payload[160];
  int length = snprintf(payload, sizeof(payload),
                        "{\"uid\":\"%s\",\"request_id\":\"%s\"}", request.uid,
                        request.request_id);
  if (length <= 0 || (size_t)length >= sizeof(payload)) {
    return false;
  }
  return mqtt_enqueue("card-read", payload, (size_t)length);
}

rfid_access_result_t rfid_access_request(const char* uid) {
  if (request.pending || !uid ||
      strlcpy(request.uid, uid, sizeof(request.uid)) >= sizeof(request.uid)) {
    return RFID_ACCESS_NONE;
  }

  snprintf(request.request_id, sizeof(request.request_id), "%08" PRIx32
           "%08" PRIx32, esp_random(), esp_random());
  request.deadline_us = esp_timer_get_time() + DECISION_TIMEOUT_US;
  request.pending = true;

  if (!publish_card_request()) {
    clear_card_request();
    ESP_LOGW(TAG, "Card request could not be queued");
    return RFID_ACCESS_OFFLINE;
  }
  return RFID_ACCESS_CHECKING;
}

rfid_access_result_t rfid_access_check_timeout(void) {
  if (!request.pending || esp_timer_get_time() < request.deadline_us) {
    return RFID_ACCESS_NONE;
  }
  clear_card_request();
  ESP_LOGW(TAG, "Card decision timed out");
  return RFID_ACCESS_TIMEOUT;
}

rfid_access_result_t rfid_access_handle_decision(const char* payload,
                                                 size_t length) {
  cJSON* message = cJSON_ParseWithLength(payload, length);
  if (!message) {
    ESP_LOGW(TAG, "Invalid card decision JSON");
    return RFID_ACCESS_NONE;
  }

  const char* uid = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(message, "uid"));
  const char* request_id = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(message, "request_id"));
  const char* decision = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(message, "decision"));
  rfid_access_result_t result = RFID_ACCESS_NONE;

  if (request.pending && uid && request_id && decision &&
      strcmp(uid, request.uid) == 0 &&
      strcmp(request_id, request.request_id) == 0) {
    if (strcmp(decision, "yes") == 0) {
      result = RFID_ACCESS_GRANTED;
    } else if (strcmp(decision, "no") == 0) {
      result = RFID_ACCESS_DENIED;
    }
    if (result != RFID_ACCESS_NONE) {
      clear_card_request();
    }
  }

  cJSON_Delete(message);
  return result;
}
