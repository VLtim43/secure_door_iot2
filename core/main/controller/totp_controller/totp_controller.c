#include "totp_controller.h"

#include <stdint.h>
#include <string.h>

#include "cJSON.h"
#include "esp_timer.h"

enum { PAIRING_WINDOW_US = 120000000 };

static char display_code[TOTP_CODE_MAX_LENGTH + 1];
static char pending_code[TOTP_CODE_MAX_LENGTH + 1];
static int64_t display_until_us;
static int64_t pending_until_us;

// Limit displayed TOTP pairing secrets to supported uppercase QR text.
static bool valid_code(const char* code) {
  if (!code) {
    return false;
  }
  size_t length = strlen(code);
  if (length == 0 || length > TOTP_CODE_MAX_LENGTH) {
    return false;
  }
  for (const char* c = code; *c; c++) {
    if ((*c < 'A' || *c > 'Z') && (*c < '0' || *c > '9')) {
      return false;
    }
  }
  return true;
}

// Extract a valid TOTP pairing secret from a backend MQTT message.
bool totp_controller_parse_key(const char* payload, size_t length,
                               char code[TOTP_CODE_MAX_LENGTH + 1]) {
  cJSON* message = cJSON_ParseWithLength(payload, length);
  if (!message) {
    return false;
  }
  const cJSON* key = cJSON_GetObjectItemCaseSensitive(message, "code");
  bool valid = cJSON_IsString(key) && valid_code(key->valuestring);
  if (valid) {
    strlcpy(code, key->valuestring, TOTP_CODE_MAX_LENGTH + 1);
  }
  cJSON_Delete(message);
  return valid;
}

// Extract the code only from a backend "synced" status message.
bool totp_controller_parse_status(const char* payload, size_t length,
                                  char code[TOTP_CODE_MAX_LENGTH + 1]) {
  cJSON* message = cJSON_ParseWithLength(payload, length);
  if (!message) {
    return false;
  }
  const cJSON* status = cJSON_GetObjectItemCaseSensitive(message, "status");
  const cJSON* key = cJSON_GetObjectItemCaseSensitive(message, "code");
  bool valid = cJSON_IsString(status) && status->valuestring &&
               strcmp(status->valuestring, "synced") == 0 &&
               cJSON_IsString(key) && valid_code(key->valuestring);
  if (valid) {
    strlcpy(code, key->valuestring, TOTP_CODE_MAX_LENGTH + 1);
  }
  cJSON_Delete(message);
  return valid;
}

// Start the short display window and longer confirmation window for a code.
bool totp_controller_begin(const char* code, int display_seconds) {
  if (!valid_code(code)) {
    return false;
  }
  strlcpy(display_code, code, sizeof(display_code));
  strlcpy(pending_code, code, sizeof(pending_code));
  int64_t now = esp_timer_get_time();
  display_until_us = now + (int64_t)display_seconds * 1000000;
  pending_until_us = now + PAIRING_WINDOW_US;
  return true;
}

// Expose the code only while its QR/text display window remains open.
const char* totp_controller_display_code(void) {
  if (!display_until_us || esp_timer_get_time() >= display_until_us) {
    return NULL;
  }
  return display_code;
}

// Remove displayed text without invalidating a pending confirmation.
void totp_controller_clear_display(void) {
  display_until_us = 0;
  memset(display_code, 0, sizeof(display_code));
}

// Confirm only the code currently awaiting backend confirmation.
bool totp_controller_confirm(const char* code) {
  if (!pending_until_us || esp_timer_get_time() >= pending_until_us ||
      !code || strcmp(code, pending_code) != 0) {
    return false;
  }
  pending_until_us = 0;
  memset(pending_code, 0, sizeof(pending_code));
  return true;
}

// Expire old display and confirmation state; signal a display timeout.
bool totp_controller_tick(void) {
  int64_t now = esp_timer_get_time();
  bool display_expired = display_until_us && now >= display_until_us;
  if (display_expired) {
    display_until_us = 0;
    memset(display_code, 0, sizeof(display_code));
  }
  if (pending_until_us && now >= pending_until_us) {
    pending_until_us = 0;
    memset(pending_code, 0, sizeof(pending_code));
  }
  return display_expired;
}

// Report whether either display or confirmation state still has a deadline.
bool totp_controller_has_timer(void) {
  return display_until_us || pending_until_us;
}
