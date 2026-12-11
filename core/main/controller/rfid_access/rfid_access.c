#include "rfid_access.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "components/mqtt/mqtt_connect.h"
#include "esp_random.h"
#include "esp_timer.h"

enum {
  CARD_UID_MAX_LENGTH = 64,
  RESPONSE_TIMEOUT_US = 15000000,
  STEP_SECONDS = 30,
  ATTEMPT_SECONDS = 120,
  MAX_STEPS = 8,
  CODE_LENGTH = 6,
};

// Only the controller task reads or changes this attempt, including digit input.
static struct {
  bool pending;
  bool waiting;
  char uid[CARD_UID_MAX_LENGTH];
  char request_id[RFID_ACCESS_REQUEST_ID_SIZE];
  char method[16];
  char code[CODE_LENGTH + 1];
  unsigned digits;
  int step;
  int total;
  int64_t deadline_us;
  int64_t attempt_deadline_us;
} request;

bool rfid_access_is_pending(void) { return request.pending; }

static void clear_request(void) { memset(&request, 0, sizeof(request)); }

// Keep the same request ID for card lookup, all submitted methods, and cancellation.
static bool publish_request(const char* action) {
  cJSON* message = cJSON_CreateObject();
  if (!message) return false;
  bool ok = cJSON_AddStringToObject(message, "request_id", request.request_id) != NULL;
  if (action) {
    ok = ok && cJSON_AddStringToObject(message, "action", action) &&
         cJSON_AddNumberToObject(message, "step", request.step) &&
         cJSON_AddStringToObject(message, "method", request.method);
    if (strcmp(action, "submit") == 0) {
      ok = ok && cJSON_AddStringToObject(message, "code", request.code);
    }
  } else {
    ok = ok && cJSON_AddStringToObject(message, "uid", request.uid);
  }
  char payload[256];
  ok = ok && cJSON_PrintPreallocated(message, payload, sizeof(payload), false);
  if (ok) {
    ok = mqtt_enqueue(action ? "access-response" : "card-read", payload,
                      strlen(payload));
  }
  memset(payload, 0, sizeof(payload));
  cJSON_Delete(message);
  return ok;
}

// Cancelling locally always fails closed, even if a cancellation cannot be sent.
void rfid_access_cancel(void) {
  if (request.pending) publish_request("cancel");
  clear_request();
}

rfid_access_result_t rfid_access_request(const char* uid) {
  if (request.pending || !uid || !*uid ||
      strlcpy(request.uid, uid, sizeof(request.uid)) >= sizeof(request.uid)) {
    return RFID_ACCESS_NONE;
  }
  snprintf(request.request_id, sizeof(request.request_id), "%08" PRIx32
           "%08" PRIx32, esp_random(), esp_random());
  request.step = 1;
  request.waiting = true;
  request.pending = true;
  request.deadline_us = esp_timer_get_time() + RESPONSE_TIMEOUT_US;
  request.attempt_deadline_us = esp_timer_get_time() +
                                (int64_t)ATTEMPT_SECONDS * 1000000;
  if (!publish_request(NULL)) {
    clear_request();
    return RFID_ACCESS_OFFLINE;
  }
  return RFID_ACCESS_CHECKING;
}

// A disconnect, expired step, or overall deadline ends this attempt.
rfid_access_result_t rfid_access_check_timeout(void) {
  if (!request.pending) return RFID_ACCESS_NONE;
  if (!mqtt_is_connected()) {
    rfid_access_cancel();
    return RFID_ACCESS_OFFLINE;
  }
  int64_t now = esp_timer_get_time();
  if (now < request.deadline_us && now < request.attempt_deadline_us) {
    return RFID_ACCESS_NONE;
  }
  rfid_access_cancel();
  return RFID_ACCESS_TIMEOUT;
}

// Accept each next step once; duplicate prompts cannot restart its timer or input.
rfid_access_result_t rfid_access_handle_decision(
    const char* payload, size_t length,
    char granted_id[RFID_ACCESS_REQUEST_ID_SIZE],
    char approved_uid[RFID_ACCESS_UID_SIZE]) {
  approved_uid[0] = '\0';
  rfid_access_result_t timeout = rfid_access_check_timeout();
  if (timeout != RFID_ACCESS_NONE || !request.pending) return timeout;
  cJSON* message = cJSON_ParseWithLength(payload, length);
  if (!message) return RFID_ACCESS_NONE;
  const char* uid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "uid"));
  const char* id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "request_id"));
  const char* decision = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "decision"));
  const cJSON* step = cJSON_GetObjectItemCaseSensitive(message, "step");
  const cJSON* total = cJSON_GetObjectItemCaseSensitive(message, "total");
  const cJSON* expires = cJSON_GetObjectItemCaseSensitive(message, "expires_at");
  rfid_access_result_t result = RFID_ACCESS_NONE;
  if (!uid || !id || !decision || strcmp(uid, request.uid) != 0 ||
      strcmp(id, request.request_id) != 0 || !cJSON_IsNumber(step) ||
      !cJSON_IsNumber(total) || step->valuedouble != step->valueint ||
      total->valuedouble != total->valueint || step->valueint < 1 ||
      total->valueint < step->valueint || total->valueint > MAX_STEPS) {
    goto done;
  }
  if (strcmp(decision, "deny") == 0) {
    result = RFID_ACCESS_DENIED;
    clear_request();
    goto done;
  }
  double remaining = cJSON_IsNumber(expires) ? expires->valuedouble - (double)time(NULL) : 0;
  if (remaining <= 0 || remaining > STEP_SECONDS) {
    result = RFID_ACCESS_TIMEOUT;
    rfid_access_cancel();
    goto done;
  }
  if (strcmp(decision, "grant") == 0 && request.waiting &&
      step->valueint == request.step && step->valueint == total->valueint &&
      (!request.total || request.total == total->valueint)) {
    result = RFID_ACCESS_GRANTED;
    memcpy(granted_id, request.request_id, sizeof(request.request_id));
    if (request.step == 1 && total->valueint == 1) {
      strlcpy(approved_uid, request.uid, RFID_ACCESS_UID_SIZE);
    }
    clear_request();
  } else if (strcmp(decision, "next") == 0 && request.waiting &&
             step->valueint == request.step + 1 &&
             (!request.total || request.total == total->valueint)) {
    const char* method = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "method"));
    // Adding another input method only needs a handler here; sequence stays generic.
    if (!method || strcmp(method, "totp") != 0) {
      rfid_access_cancel();
      result = RFID_ACCESS_DENIED;
      goto done;
    }
    request.step = step->valueint;
    request.total = total->valueint;
    strlcpy(request.method, method, sizeof(request.method));
    memset(request.code, 0, sizeof(request.code));
    request.digits = 0;
    request.waiting = false;
    request.deadline_us = esp_timer_get_time() + (int64_t)(remaining * 1000000);
    if (request.deadline_us > request.attempt_deadline_us) {
      request.deadline_us = request.attempt_deadline_us;
    }
    result = RFID_ACCESS_INPUT;
  }
done:
  cJSON_Delete(message);
  return result;
}

// Collect bounded input only while the backend-requested method is active.
rfid_access_result_t rfid_access_digit(unsigned digit) {
  if (!request.pending || request.waiting || digit > 9 ||
      request.digits >= CODE_LENGTH) {
    return RFID_ACCESS_NONE;
  }
  request.code[request.digits++] = '0' + digit;
  request.code[request.digits] = '\0';
  if (request.digits == CODE_LENGTH) {
    return rfid_access_submit();
  }
  return RFID_ACCESS_NONE;
}

void rfid_access_erase(void) {
  if (request.pending && !request.waiting) {
    request.digits = 0;
    memset(request.code, 0, sizeof(request.code));
  }
}

// Submit once, then wait for a final decision or the next numbered step.
rfid_access_result_t rfid_access_submit(void) {
  rfid_access_result_t timeout = rfid_access_check_timeout();
  if (timeout != RFID_ACCESS_NONE) return timeout;
  if (!request.pending || request.waiting || request.digits != CODE_LENGTH) return RFID_ACCESS_NONE;
  if (!publish_request("submit")) {
    rfid_access_cancel();
    return RFID_ACCESS_OFFLINE;
  }
  memset(request.code, 0, sizeof(request.code));
  request.digits = 0;
  request.waiting = true;
  int64_t response_deadline = esp_timer_get_time() + RESPONSE_TIMEOUT_US;
  if (response_deadline < request.deadline_us) request.deadline_us = response_deadline;
  return RFID_ACCESS_CHECKING;
}

// Render only masked digits; authentication codes never go to serial logs.
void rfid_access_prompt(char* output, size_t size) {
  if (!request.pending) { if (size) output[0] = '\0'; return; }
  if (request.waiting) {
    if (request.step == 1) snprintf(output, size, "Method 1\nChecking RFID");
    else snprintf(output, size, "Method %d/%d\nChecking %s", request.step, request.total, request.method);
    return;
  }
  char masked[CODE_LENGTH + 1];
  for (unsigned i = 0; i < CODE_LENGTH; ++i) masked[i] = i < request.digits ? '*' : '_';
  masked[CODE_LENGTH] = '\0';
  int seconds = (int)((request.deadline_us - esp_timer_get_time() + 999999) / 1000000);
  if (seconds < 0) seconds = 0;
  snprintf(output, size, "Method %d/%d\nEnter %s\n%s\n%d s\n6th digit sends\n*: clear #:cancel",
           request.step, request.total, request.method, masked, seconds);
}
