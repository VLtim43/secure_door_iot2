#include "controller.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "cJSON.h"
#include "components/mqtt/mqtt_connect.h"
#include "components/oled/OLED_display.h"
#include "components/rgb_led/rgb_led.h"
#include "components/servo/servo.h"
#include "components/wifi/wifi_clock.h"
#include "controller/rfid_access/rfid_access.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"

static const char* TAG = "controller";
static const char SYNC_ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
static const char TOTP_ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
enum {
  SYNC_CODE_LENGTH = 1,
  SYNC_WINDOW_SECONDS = 120,
  MICROS_PER_SECOND = 1000000,
  POLL_MS = 50,
  BLINK_US = 250000,
  CARD_FEEDBACK_US = 5000000,
  SYNC_RESULT_BLINK_MS = 150,
  TOTP_SECRET_LENGTH = 8,
  TOTP_DISPLAY_SECONDS = 120,
  MAX_MQTT_PAYLOAD_LENGTH = 2048,
  OFFLINE_CACHE_MAX_CARDS = 32,
  OFFLINE_CACHE_UID_LENGTH = 64,
  OFFLINE_CACHE_APPROVED_VERSION = 0x52464944,
};

typedef enum {
  DOOR_UNSYNCED,
  DOOR_SYNCING,
  DOOR_SYNCED,
} door_state_t;

typedef enum {
  EVENT_SYNC_TOGGLE,
  EVENT_DEBUG_OPEN,
  EVENT_WIFI_SIMULATE_OFFLINE,
  EVENT_CLEAR_SYNC,
  EVENT_CLEAR_CACHE,
  EVENT_CARD_PRESENTED,
  EVENT_CARD_REMOVED,
  EVENT_CARD_DECISION,
  EVENT_SERVO_STATE,
  EVENT_SHOW_QR,
  EVENT_SHOW_TEXT,
  EVENT_SYNC_STATUS,
  EVENT_TOTP_SETUP,
  EVENT_MQTT_CONNECTION,
  EVENT_WIFI_CONNECTION,
  EVENT_NETWORK_STATUS,
  EVENT_ACCESS_DIGIT,
  EVENT_ACCESS_ERASE,
  EVENT_ACCESS_SUBMIT,
  EVENT_ACCESS_CANCEL,
} event_type_t;

typedef struct {
  event_type_t type;
  union {
    struct {
      char* payload;
      size_t length;
    } mqtt_message;
    struct {
      servo_event_t event;
      int seconds;
    } servo;
    char uid[64];
    char status[32];
    bool connected;
    unsigned digit;
  } data;
} controller_event_t;

typedef struct {
  char code[SYNC_CODE_LENGTH + 1];
  int64_t deadline_us;
  int64_t issued_at_us;
  int64_t expires_at_s;
} sync_window_t;

typedef struct {
  uint32_t version;
  uint32_t count;
  char uids[OFFLINE_CACHE_MAX_CARDS][OFFLINE_CACHE_UID_LENGTH];
} offline_cache_t;

static QueueHandle_t events;
// Controller task alone owns this state and all OLED/RGB writes.
static door_state_t door_state;
static sync_window_t sync_window;
static char totp_secret[TOTP_SECRET_LENGTH + 1];
static char totp_code[7];
static unsigned totp_digits;
static bool totp_code_input;
static bool totp_code_waiting;
static int64_t totp_display_deadline_us;
static bool cyan_on;
static int64_t next_blink_us;
static bool totp_blink_on;
static int64_t next_totp_blink_us;
static int64_t card_feedback_deadline_us;
static char access_prompt[160];
static bool servo_busy;
static bool offline_cache_ready;
static offline_cache_t offline_cache;

static void blink_sync_result(rgb_led_color_t color);
static void handle_totp_submit(void);

// Queue input without blocking its button, MQTT, or Wi-Fi producer.
static bool queue_controller_event(const controller_event_t* event) {
  if (!events || xQueueSend(events, event, 0) != pdTRUE) {
    ESP_LOGW(TAG, "Controller event queue full");
    return false;
  }
  return true;
}

static void on_servo_event(servo_event_t event_type, int seconds) {
  controller_event_t event = {.type = EVENT_SERVO_STATE};
  event.data.servo.event = event_type;
  event.data.servo.seconds = seconds;
  queue_controller_event(&event);
}

// Forward IR input to the task that owns authentication and display state.
void controller_access_digit(unsigned digit) {
  controller_event_t event = {.type = EVENT_ACCESS_DIGIT};
  event.data.digit = digit;
  queue_controller_event(&event);
}

void controller_access_erase(void) {
  controller_event_t event = {.type = EVENT_ACCESS_ERASE};
  queue_controller_event(&event);
}

void controller_access_submit(void) {
  controller_event_t event = {.type = EVENT_ACCESS_SUBMIT};
  queue_controller_event(&event);
}

void controller_access_cancel(void) {
  controller_event_t event = {.type = EVENT_ACCESS_CANCEL};
  queue_controller_event(&event);
}

// Send button request to the task that owns the sync window.
void controller_request_sync_toggle(void) {
  controller_event_t event = {.type = EVENT_SYNC_TOGGLE};
  queue_controller_event(&event);
}

// Open from the physical debug button without requesting backend approval.
void controller_request_debug_open(void) {
  controller_event_t event = {.type = EVENT_DEBUG_OPEN};
  queue_controller_event(&event);
}

// Queue a temporary Wi-Fi disconnect for offline access testing.
void controller_request_wifi_simulation(void) {
  controller_event_t event = {.type = EVENT_WIFI_SIMULATE_OFFLINE};
  queue_controller_event(&event);
}

void controller_clear_sync_status(void) {
  controller_event_t event = {.type = EVENT_CLEAR_SYNC};
  queue_controller_event(&event);
}

void controller_clear_offline_cache(void) {
  controller_event_t event = {.type = EVENT_CLEAR_CACHE};
  queue_controller_event(&event);
}

void controller_card_presented(const char* uid) {
  if (!uid) {
    return;
  }
  controller_event_t event = {.type = EVENT_CARD_PRESENTED};
  if (strlcpy(event.data.uid, uid, sizeof(event.data.uid)) >=
      sizeof(event.data.uid)) {
    ESP_LOGW(TAG, "RFID UID too long");
    return;
  }
  queue_controller_event(&event);
}

void controller_card_removed(void) {
  controller_event_t event = {.type = EVENT_CARD_REMOVED};
  queue_controller_event(&event);
}

// Show the active TOTP setup secret as QR.
void controller_show_totp_qr(void) {
  controller_event_t event = {.type = EVENT_SHOW_QR};
  queue_controller_event(&event);
}

// Show the active TOTP setup secret for manual entry.
void controller_show_totp_text(void) {
  controller_event_t event = {.type = EVENT_SHOW_TEXT};
  queue_controller_event(&event);
}

// Update the OLED connection icon from the controller task.
void controller_update_mqtt_connection(bool connected) {
  controller_event_t event = {.type = EVENT_MQTT_CONNECTION};
  event.data.connected = connected;
  queue_controller_event(&event);
}

void controller_update_wifi_connection(bool connected) {
  controller_event_t event = {.type = EVENT_WIFI_CONNECTION};
  event.data.connected = connected;
  queue_controller_event(&event);
}

// Show Wi-Fi/MQTT status only when no sync code is on screen.
void controller_show_network_status(const char* message) {
  if (!message) {
    return;
  }
  controller_event_t event = {.type = EVENT_NETWORK_STATUS};
  if (strlcpy(event.data.status, message, sizeof(event.data.status)) >=
      sizeof(event.data.status)) {
    return;
  }
  queue_controller_event(&event);
}

// Copy MQTT data to heap so small button and IR tasks never allocate 2 KB events.
static void queue_mqtt_event(event_type_t type, const char* payload, size_t length) {
  if (!payload || length == 0 || length > MAX_MQTT_PAYLOAD_LENGTH) {
    ESP_LOGW(TAG, "Invalid MQTT payload length");
    return;
  }
  controller_event_t event = {.type = type};
  event.data.mqtt_message.payload = malloc(length);
  if (!event.data.mqtt_message.payload) {
    ESP_LOGW(TAG, "Could not allocate MQTT event");
    return;
  }
  memcpy(event.data.mqtt_message.payload, payload, length);
  event.data.mqtt_message.length = length;
  if (!queue_controller_event(&event)) {
    free(event.data.mqtt_message.payload);
  }
}

static void on_mqtt_sync_status(const char* payload, size_t length) {
  queue_mqtt_event(EVENT_SYNC_STATUS, payload, length);
}

static void on_mqtt_totp_setup(const char* payload, size_t length) {
  queue_mqtt_event(EVENT_TOTP_SETUP, payload, length);
}

static void on_mqtt_card_decision(const char* payload, size_t length) {
  queue_mqtt_event(EVENT_CARD_DECISION, payload, length);
}

// Check the saved sync status in NVS at startup.
static bool check_saved_sync_status(void) {
  nvs_handle_t storage;
  if (nvs_open("door", NVS_READONLY, &storage) != ESP_OK) {
    return false;
  }
  uint8_t saved = 0;
  bool synced = nvs_get_u8(storage, "synced", &saved) == ESP_OK && saved == 1;
  nvs_close(storage);
  return synced;
}

// Save an accepted sync to NVS so it survives a restart.
static bool save_sync_status_to_nvs(void) {
  nvs_handle_t storage;
  esp_err_t err = nvs_open("door", NVS_READWRITE, &storage);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "NVS open failed: %s", esp_err_to_name(err));
    return false;
  }
  err = nvs_set_u8(storage, "synced", 1);
  if (err == ESP_OK) {
    err = nvs_commit(storage);
  }
  nvs_close(storage);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "NVS sync save failed: %s", esp_err_to_name(err));
  }
  return err == ESP_OK;
}

// Erase only the local sync flag; the backend owner is managed separately.
static bool clear_saved_sync_status(void) {
  nvs_handle_t storage;
  esp_err_t err = nvs_open("door", NVS_READWRITE, &storage);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "NVS open failed: %s", esp_err_to_name(err));
    return false;
  }
  err = nvs_erase_key(storage, "synced");
  if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) {
    err = nvs_commit(storage);
  }
  nvs_close(storage);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "NVS sync clear failed: %s", esp_err_to_name(err));
  }
  return err == ESP_OK;
}

static bool load_offline_cache(void) {
  nvs_handle_t storage;
  if (nvs_open("door", NVS_READONLY, &storage) != ESP_OK) {
    return false;
  }
  size_t length = sizeof(offline_cache);
  esp_err_t err = nvs_get_blob(storage, "rfid_cache", &offline_cache, &length);
  nvs_close(storage);
  return err == ESP_OK && length == sizeof(offline_cache) &&
          offline_cache.version == OFFLINE_CACHE_APPROVED_VERSION &&
          offline_cache.count > 0 &&
          offline_cache.count <= OFFLINE_CACHE_MAX_CARDS;
}

static bool clear_offline_cache(void) {
  memset(&offline_cache, 0, sizeof(offline_cache));
  offline_cache_ready = false;
  oled_display_set_cache_ready(false);
  nvs_handle_t storage;
  if (nvs_open("door", NVS_READWRITE, &storage) != ESP_OK) {
    ESP_LOGW(TAG, "RFID cache clear failed: NVS open");
    return false;
  }
  esp_err_t err = nvs_erase_key(storage, "rfid_cache");
  if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) {
    err = nvs_commit(storage);
  }
  nvs_close(storage);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "RFID cache clear failed: %s", esp_err_to_name(err));
  }
  return err == ESP_OK;
}

// Persist only UIDs granted by the backend for a single-step RFID attempt.
static void save_approved_card(const char* uid) {
  if (!uid || !*uid || strlen(uid) >= OFFLINE_CACHE_UID_LENGTH) {
    return;
  }
  offline_cache_t next = offline_cache_ready ? offline_cache : (offline_cache_t){0};
  for (uint32_t i = 0; i < next.count; i++) {
    if (strcmp(next.uids[i], uid) == 0) {
      return;
    }
  }
  if (next.count >= OFFLINE_CACHE_MAX_CARDS) {
    ESP_LOGW(TAG, "RFID cache full");
    return;
  }
  next.version = OFFLINE_CACHE_APPROVED_VERSION;
  strlcpy(next.uids[next.count++], uid, OFFLINE_CACHE_UID_LENGTH);
  nvs_handle_t storage;
  esp_err_t err = nvs_open("door", NVS_READWRITE, &storage);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "RFID cache open failed: %s", esp_err_to_name(err));
    return;
  }
  err = nvs_set_blob(storage, "rfid_cache", &next, sizeof(next));
  if (err == ESP_OK) {
    err = nvs_commit(storage);
  }
  nvs_close(storage);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "RFID cache save failed: %s", esp_err_to_name(err));
    return;
  }
  offline_cache = next;
  offline_cache_ready = true;
  oled_display_set_cache_ready(true);
  ESP_LOGI(TAG, "RFID card approved and cached (%" PRIu32 " cards)", next.count);
}

// Restore normal screen and LED after temporary feedback.
static void show_default_screen(void) {
  card_feedback_deadline_us = 0;
  rgb_led_set_color(RGB_LED_COLOR_OFF);
  oled_display_show_text(door_state == DOOR_SYNCED ? "Ready" : "Pair device");
}

// Refresh the prompt only when digits, step, or remaining seconds change.
static void show_access_prompt(void) {
  if (!rfid_access_is_pending()) {
    access_prompt[0] = '\0';
    return;
  }
  char text[sizeof(access_prompt)];
  rfid_access_prompt(text, sizeof(text));
  if (strcmp(text, access_prompt) != 0) {
    strlcpy(access_prompt, text, sizeof(access_prompt));
    oled_display_show_text(text);
  }
}

// Clear the setup secret and its display timer.
static void clear_totp_display(void) {
  totp_display_deadline_us = 0;
  totp_code_input = false;
  totp_code_waiting = false;
  totp_digits = 0;
  memset(totp_code, 0, sizeof(totp_code));
  totp_blink_on = false;
  next_totp_blink_us = 0;
  rgb_led_set_color(RGB_LED_COLOR_OFF);
  memset(totp_secret, 0, sizeof(totp_secret));
}

// Show the first six-digit code prompt on the door keypad.
static void show_totp_code_prompt(const char* title) {
  char masked[7];
  for (unsigned i = 0; i < 6; i++) {
    masked[i] = i < totp_digits ? '*' : '_';
  }
  masked[6] = '\0';
  char text[80];
  snprintf(text, sizeof(text), "%s\n%s\n6th digit sends\n*:clear #:cancel",
           title, masked);
  oled_display_show_text(text);
}

// Send the first TOTP code entered on the IR remote for backend validation.
static bool publish_totp_code(void) {
  cJSON* message = cJSON_CreateObject();
  if (!message || !cJSON_AddStringToObject(message, "code", totp_code)) {
    cJSON_Delete(message);
    return false;
  }
  char payload[96];
  bool ok = cJSON_PrintPreallocated(message, payload, sizeof(payload), false);
  if (ok) {
    ok = mqtt_enqueue("totp-confirm", payload, strlen(payload));
  }
  cJSON_Delete(message);
  return ok;
}

static void handle_totp_digit(unsigned digit) {
  if (!totp_code_input || totp_code_waiting || digit > 9 ||
      totp_digits >= 6) {
    return;
  }
  totp_code[totp_digits++] = '0' + digit;
  totp_code[totp_digits] = '\0';
  if (totp_digits == 6) {
    handle_totp_submit();
  } else {
    show_totp_code_prompt("Type TOTP code");
  }
}

static void handle_totp_erase(void) {
  if (totp_code_input && !totp_code_waiting) {
    totp_digits = 0;
    memset(totp_code, 0, sizeof(totp_code));
    show_totp_code_prompt("Type TOTP code");
  }
}

static void handle_totp_submit(void) {
  if (!totp_code_input || totp_code_waiting || totp_digits != 6) {
    return;
  }
  if (!publish_totp_code()) {
    oled_display_show_text("TOTP offline");
    return;
  }
  totp_code_waiting = true;
  oled_display_show_text("Checking TOTP");
}

// Show the setup QR until confirmation or its deadline.
static void handle_totp_setup(const char* payload, size_t length) {
  if (door_state != DOOR_SYNCED || rfid_access_is_pending() ||
      card_feedback_deadline_us || servo_busy) {
    return;
  }
  cJSON* message = cJSON_ParseWithLength(payload, length);
  if (!message) {
    return;
  }
  const char* status = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(message, "status"));
  if (status && (strcmp(status, "confirmed") == 0 ||
                 strcmp(status, "revoked") == 0)) {
    bool confirmed = strcmp(status, "confirmed") == 0;
    cJSON_Delete(message);
    if (totp_display_deadline_us) {
      clear_totp_display();
      show_default_screen();
      blink_sync_result(confirmed ? RGB_LED_COLOR_GREEN : RGB_LED_COLOR_RED);
    }
    return;
  }
  if (status && strcmp(status, "code_required") == 0) {
    cJSON_Delete(message);
    if (totp_display_deadline_us) {
      totp_code_input = true;
      totp_code_waiting = false;
      totp_digits = 0;
      memset(totp_code, 0, sizeof(totp_code));
      show_totp_code_prompt("Type TOTP code");
    }
    return;
  }
  if (status && strcmp(status, "invalid") == 0) {
    cJSON_Delete(message);
    if (totp_display_deadline_us) {
      totp_code_waiting = false;
      totp_digits = 0;
      memset(totp_code, 0, sizeof(totp_code));
      show_totp_code_prompt("Try again");
    }
    return;
  }
  const char* secret = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(message, "secret"));
  const cJSON* expires_at = cJSON_GetObjectItemCaseSensitive(message, "expires_at");
  double remaining = cJSON_IsNumber(expires_at)
                         ? expires_at->valuedouble - (double)time(NULL)
                         : 0;
  if (secret && strlen(secret) == TOTP_SECRET_LENGTH &&
      strspn(secret, TOTP_ALPHABET) == TOTP_SECRET_LENGTH &&
      remaining > 0 && remaining <= TOTP_DISPLAY_SECONDS + 5) {
    if (remaining > TOTP_DISPLAY_SECONDS) {
      remaining = TOTP_DISPLAY_SECONDS;
    }
    memcpy(totp_secret, secret, sizeof(totp_secret));
    totp_display_deadline_us =
      esp_timer_get_time() + (int64_t)(remaining * MICROS_PER_SECOND);
    totp_code_input = false;
    totp_code_waiting = false;
    totp_digits = 0;
    oled_display_qrcode(totp_secret);
  }
  cJSON_Delete(message);
}

// Queue a sync start/cancel message with the same code and window timestamps.
static bool publish_sync_window(const char* action) {
  char payload[160];
  int length =
      snprintf(payload, sizeof(payload),
               "{\"action\":\"%s\",\"code\":\"%s\",\"issued_at\":%" PRId64
               ",\"expires_at\":%" PRId64 "}",
               action, sync_window.code, sync_window.issued_at_us,
               sync_window.expires_at_s);
  return length > 0 && (size_t)length < sizeof(payload) &&
         mqtt_enqueue("sync", payload, (size_t)length);
}

// Clear the code, deadline, and cyan LED when the window ends.
static void clear_sync_window(void) {
  sync_window = (sync_window_t){0};
  cyan_on = false;
  next_blink_us = 0;
  rgb_led_set_color(RGB_LED_COLOR_OFF);
}

// Blink one result color without changing the controller's state.
static void blink_sync_result(rgb_led_color_t color) {
  rgb_led_set_color(color);
  vTaskDelay(pdMS_TO_TICKS(SYNC_RESULT_BLINK_MS));
  rgb_led_set_color(RGB_LED_COLOR_OFF);
}

// Create a code, queue it to MQTT, then display it for two minutes.
static void start_sync_window(void) {
  if (!mqtt_is_connected()) {
    oled_display_show_text("Sync unavailable");
    blink_sync_result(RGB_LED_COLOR_RED);
    return;
  }

  sync_window_t new_window = {0};
  uint8_t random_bytes[SYNC_CODE_LENGTH];
  esp_fill_random(random_bytes, sizeof(random_bytes));
  for (int i = 0; i < SYNC_CODE_LENGTH; i++) {
    new_window.code[i] = SYNC_ALPHABET[random_bytes[i] & 31];
  }

  struct timeval now;
  if (gettimeofday(&now, NULL) != 0) {
    oled_display_show_text("Sync unavailable");
    blink_sync_result(RGB_LED_COLOR_RED);
    return;
  }
  new_window.issued_at_us =
      (int64_t)now.tv_sec * MICROS_PER_SECOND + now.tv_usec;
  new_window.expires_at_s = (int64_t)now.tv_sec + SYNC_WINDOW_SECONDS;
  sync_window = new_window;
  if (!publish_sync_window("start")) {
    clear_sync_window();
    oled_display_show_text("Sync unavailable");
    blink_sync_result(RGB_LED_COLOR_RED);
    return;
  }

  sync_window.deadline_us =
      esp_timer_get_time() + (int64_t)SYNC_WINDOW_SECONDS * MICROS_PER_SECOND;
  door_state = DOOR_SYNCING;
  oled_display_show_sync_code(sync_window.code);
  ESP_LOGI(TAG, "Sync started");
}

// Cancel or expire the window and return to the unsynced screen.
// Cancel active sync and show whether user cancelled or timeout ended it.
static void cancel_sync_window(bool user_cancelled) {
  if (!publish_sync_window("cancel")) {
    ESP_LOGW(TAG, "Could not queue cancel; backend window will expire");
  }
  clear_sync_window();
  door_state = DOOR_UNSYNCED;
  oled_display_show_text(user_cancelled ? "Sync canceled" : "Sync expired");
  blink_sync_result(RGB_LED_COLOR_RED);
}

// Persist a matching backend acceptance before entering the synced state.
static void complete_sync(void) {
  if (!clear_offline_cache()) {
    oled_display_show_text("Cache clear failed");
    blink_sync_result(RGB_LED_COLOR_RED);
    return;
  }
  if (!save_sync_status_to_nvs()) {
    oled_display_show_text("Sync save failed");
    blink_sync_result(RGB_LED_COLOR_RED);
    return;
  }
  clear_sync_window();
  door_state = DOOR_SYNCED;
  oled_display_set_paired(true);
  oled_display_show_text("Device synced");
  blink_sync_result(RGB_LED_COLOR_GREEN);
}

// Show the current access result on the OLED and LED.
static void show_card_access_result(rfid_access_result_t result) {
  if (result != RFID_ACCESS_NONE && totp_display_deadline_us) {
    clear_totp_display();
  }
  switch (result) {
    case RFID_ACCESS_CHECKING:
    case RFID_ACCESS_INPUT:
      card_feedback_deadline_us = 0;
      show_access_prompt();
      rgb_led_set_color(RGB_LED_COLOR_BLUE);
      break;
    case RFID_ACCESS_GRANTED:
      card_feedback_deadline_us =
          esp_timer_get_time() + CARD_FEEDBACK_US;
      oled_display_show_text("Access granted");
      rgb_led_set_color(RGB_LED_COLOR_GREEN);
      break;
    case RFID_ACCESS_DENIED:
      card_feedback_deadline_us =
          esp_timer_get_time() + CARD_FEEDBACK_US;
      oled_display_show_text("Access denied");
      rgb_led_set_color(RGB_LED_COLOR_RED);
      break;
    case RFID_ACCESS_OFFLINE:
      card_feedback_deadline_us =
          esp_timer_get_time() + CARD_FEEDBACK_US;
      oled_display_show_text("Network offline");
      rgb_led_set_color(RGB_LED_COLOR_RED);
      break;
    case RFID_ACCESS_TIMEOUT:
      card_feedback_deadline_us =
          esp_timer_get_time() + CARD_FEEDBACK_US;
      oled_display_show_text("Access timeout");
      rgb_led_set_color(RGB_LED_COLOR_RED);
      break;
    case RFID_ACCESS_NONE:
      break;
  }
}

static bool offline_card_allowed(const char* uid) {
  if (!offline_cache_ready || !uid) {
    return false;
  }
  for (uint32_t i = 0; i < offline_cache.count; i++) {
    if (strcmp(uid, offline_cache.uids[i]) == 0) {
      return true;
    }
  }
  return false;
}

// Open for a cached RFID card only while Wi-Fi is unavailable.
static void handle_offline_card(const char* uid) {
  if (!offline_card_allowed(uid) || !servo_request_open()) {
    show_card_access_result(RFID_ACCESS_DENIED);
    return;
  }
  servo_busy = true;
  card_feedback_deadline_us = esp_timer_get_time() + CARD_FEEDBACK_US;
  oled_display_show_text("Offline access");
  rgb_led_set_color(RGB_LED_COLOR_GREEN);
}

// Report opening only after the servo accepts a new open command.
static void open_for_access_attempt(const char* request_id) {
  if (!servo_request_open()) {
    ESP_LOGW(TAG, "Servo did not start opening");
    return;
  }
  servo_busy = true;

  char payload[96];
  int length = snprintf(payload, sizeof(payload),
                        "{\"request_id\":\"%s\",\"opening_commanded_at\":%" PRId64 "}",
                        request_id, (int64_t)time(NULL));
  if (length <= 0 || (size_t)length >= sizeof(payload) ||
      !mqtt_enqueue("servo-opening", payload, (size_t)length)) {
    ESP_LOGW(TAG, "Could not queue servo opening report");
  }
}

// Expire temporary card result feedback after five seconds.
static void check_card_feedback_timeout(void) {
  if (card_feedback_deadline_us &&
      esp_timer_get_time() >= card_feedback_deadline_us) {
    show_default_screen();
  }
}

// Clear local sync state after the user manually removes backend ownership.
static void forget_sync_status(void) {
  rfid_access_cancel();
  access_prompt[0] = '\0';
  card_feedback_deadline_us = 0;
  if (door_state == DOOR_SYNCING) {
    cancel_sync_window(true);
  }
  if (!clear_saved_sync_status()) {
    oled_display_show_text("Sync reset failed");
    blink_sync_result(RGB_LED_COLOR_RED);
    return;
  }
  door_state = DOOR_UNSYNCED;
  clear_offline_cache();
  oled_display_set_paired(false);
  clear_totp_display();
  oled_display_show_text("Sync cleared");
  blink_sync_result(RGB_LED_COLOR_MAGENTA);
  ESP_LOGI(TAG, "Local sync status cleared");
}

// Accept only a timely MQTT status that matches the displayed code.
static void handle_mqtt_sync_status(const char* payload, size_t length) {
  if (door_state == DOOR_SYNCED) {
    cJSON* message = cJSON_ParseWithLength(payload, length);
    const char* status = message ? cJSON_GetStringValue(
        cJSON_GetObjectItemCaseSensitive(message, "status")) : NULL;
    bool reset = status && strcmp(status, "reset") == 0;
    cJSON_Delete(message);
    if (reset) {
      forget_sync_status();
    }
    return;
  }
  if (door_state != DOOR_SYNCING) {
    return;
  }
  if (esp_timer_get_time() >= sync_window.deadline_us) {
    cancel_sync_window(false);
    return;
  }
  cJSON* message = cJSON_ParseWithLength(payload, length);
  if (!message) {
    return;
  }
  const char* status = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(message, "status"));
  const char* code = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(message, "code"));
  if (status && code && strcmp(status, "accepted") == 0 &&
      strcmp(code, sync_window.code) == 0) {
    complete_sync();
  }
  cJSON_Delete(message);
}

// Route inputs according to the current sync state.
static void handle_controller_event(const controller_event_t* event) {
  switch (event->type) {
    case EVENT_SYNC_TOGGLE:
      if (door_state == DOOR_UNSYNCED) {
        start_sync_window();
      } else if (door_state == DOOR_SYNCING) {
        cancel_sync_window(true);
      } else {
        ESP_LOGI(TAG, "Sync button ignored: already synced");
      }
      break;
    case EVENT_DEBUG_OPEN:
      if (servo_request_open()) {
        servo_busy = true;
        rfid_access_cancel();
      }
      break;
    case EVENT_WIFI_SIMULATE_OFFLINE:
      wifi_clock_simulate_offline();
      break;
    case EVENT_CARD_PRESENTED:
      if (door_state == DOOR_SYNCED && !servo_busy && !card_feedback_deadline_us) {
        if (!wifi_clock_is_connected()) {
          handle_offline_card(event->data.uid);
        } else if (!mqtt_is_connected()) {
          show_card_access_result(RFID_ACCESS_OFFLINE);
        } else {
          show_card_access_result(rfid_access_request(event->data.uid));
        }
      }
      break;
    case EVENT_CARD_REMOVED:
      if (door_state == DOOR_SYNCED && !totp_display_deadline_us &&
          !rfid_access_is_pending() && !card_feedback_deadline_us) {
        show_default_screen();
      }
      break;
    case EVENT_CLEAR_SYNC:
      forget_sync_status();
      break;
    case EVENT_CLEAR_CACHE:
      if (clear_offline_cache()) {
        oled_display_show_text("RFID cache cleared");
      } else {
        oled_display_show_text("Cache clear failed");
      }
      break;
    case EVENT_SHOW_QR:
      if (totp_display_deadline_us) {
        oled_display_qrcode(totp_secret);
      }
      break;
    case EVENT_SHOW_TEXT:
      if (totp_display_deadline_us) {
        oled_display_show_totp_secret(totp_secret);
      }
      break;
    case EVENT_TOTP_SETUP:
      handle_totp_setup(event->data.mqtt_message.payload,
                        event->data.mqtt_message.length);
      break;
    case EVENT_SYNC_STATUS:
      handle_mqtt_sync_status(event->data.mqtt_message.payload,
                              event->data.mqtt_message.length);
      break;
    case EVENT_CARD_DECISION:
      if (door_state == DOOR_SYNCED) {
        char granted_id[RFID_ACCESS_REQUEST_ID_SIZE];
        char approved_uid[RFID_ACCESS_UID_SIZE];
        rfid_access_result_t result = rfid_access_handle_decision(
            event->data.mqtt_message.payload, event->data.mqtt_message.length,
            granted_id, approved_uid);
        show_card_access_result(result);
        if (result == RFID_ACCESS_GRANTED) {
          open_for_access_attempt(granted_id);
          save_approved_card(approved_uid);
        }
      }
      break;
    case EVENT_ACCESS_DIGIT:
      if (totp_code_input) {
        handle_totp_digit(event->data.digit);
      } else {
        show_card_access_result(rfid_access_digit(event->data.digit));
      }
      break;
    case EVENT_ACCESS_ERASE:
      if (totp_code_input) {
        handle_totp_erase();
      } else {
        rfid_access_erase();
      }
      break;
    case EVENT_ACCESS_SUBMIT:
      if (totp_code_input) {
        handle_totp_submit();
      } else {
        show_card_access_result(rfid_access_submit());
      }
      break;
    case EVENT_ACCESS_CANCEL:
      if (totp_code_input) {
        totp_code_input = false;
        totp_code_waiting = false;
        totp_digits = 0;
        oled_display_qrcode(totp_secret);
      } else if (rfid_access_is_pending()) {
        rfid_access_cancel();
        show_card_access_result(RFID_ACCESS_DENIED);
      }
      break;
    case EVENT_SERVO_STATE:
      servo_busy = event->data.servo.event != SERVO_EVENT_CLOSED;
      if (door_state == DOOR_SYNCING || totp_display_deadline_us) {
        break;
      }
      if (event->data.servo.event == SERVO_EVENT_OPENING ||
          event->data.servo.event == SERVO_EVENT_COUNTDOWN) {
        rgb_led_set_color(RGB_LED_COLOR_YELLOW);
      } else if (event->data.servo.event == SERVO_EVENT_CLOSING) {
        oled_display_show_text("Closing");
      } else if (event->data.servo.event == SERVO_EVENT_CLOSED) {
        rgb_led_set_color(RGB_LED_COLOR_OFF);
        show_default_screen();
      }
      if (event->data.servo.event == SERVO_EVENT_OPENING) {
        oled_display_show_text("Opening door");
      }
      break;
    case EVENT_MQTT_CONNECTION:
      oled_display_set_mqtt_connected(event->data.connected);
      if (!event->data.connected && rfid_access_is_pending()) {
        rfid_access_cancel();
        show_card_access_result(RFID_ACCESS_OFFLINE);
      }
      if (event->data.connected && door_state != DOOR_SYNCING &&
          !card_feedback_deadline_us && !totp_display_deadline_us &&
          !rfid_access_is_pending() && !servo_busy) {
        oled_display_show_text("AWS connected");
      }
      break;
    case EVENT_WIFI_CONNECTION:
      oled_display_set_wifi_connected(event->data.connected);
      if (!event->data.connected && rfid_access_is_pending()) {
        rfid_access_cancel();
        show_card_access_result(RFID_ACCESS_OFFLINE);
      }
      break;
    case EVENT_NETWORK_STATUS:
      if (door_state != DOOR_SYNCING && !card_feedback_deadline_us &&
          !totp_display_deadline_us && !rfid_access_is_pending() && !servo_busy) {
        oled_display_show_text(event->data.status);
      }
      break;
  }
}

// End the window locally when its monotonic two-minute deadline passes.
static void check_sync_timeout(void) {
  if (door_state == DOOR_SYNCING &&
      esp_timer_get_time() >= sync_window.deadline_us) {
    cancel_sync_window(false);
  }
}

// Blink cyan while the code remains active.
static void blink_sync_led(void) {
  int64_t now = esp_timer_get_time();
  if (door_state != DOOR_SYNCING || now < next_blink_us) {
    return;
  }
  cyan_on = !cyan_on;
  rgb_led_set_color(cyan_on ? RGB_LED_COLOR_CYAN : RGB_LED_COLOR_OFF);
  next_blink_us = now + BLINK_US;
}

// Blink yellow while the phone has not finished TOTP enrollment.
static void blink_totp_led(void) {
  int64_t now = esp_timer_get_time();
  if (!totp_display_deadline_us || now < next_totp_blink_us) {
    return;
  }
  totp_blink_on = !totp_blink_on;
  rgb_led_set_color(totp_blink_on ? RGB_LED_COLOR_YELLOW : RGB_LED_COLOR_OFF);
  next_totp_blink_us = now + BLINK_US;
}

// Process one input at a time, then check sync timeout and LED timing.
static void controller_task(void* arg) {
  (void)arg;
  controller_event_t event;
  while (true) {
    if (xQueueReceive(events, &event, pdMS_TO_TICKS(POLL_MS)) == pdTRUE) {
      handle_controller_event(&event);
      if (event.type == EVENT_SYNC_STATUS || event.type == EVENT_TOTP_SETUP ||
          event.type == EVENT_CARD_DECISION) {
        free(event.data.mqtt_message.payload);
      }
    }
    check_sync_timeout();
    blink_sync_led();
    blink_totp_led();
    show_card_access_result(rfid_access_check_timeout());
    show_access_prompt();
    check_card_feedback_timeout();
    if (totp_display_deadline_us &&
        esp_timer_get_time() >= totp_display_deadline_us) {
      clear_totp_display();
      show_default_screen();
    }
  }
}

// Restore saved sync state, register MQTT status, and start the event loop.
void controller_start(void) {
  door_state = check_saved_sync_status() ? DOOR_SYNCED : DOOR_UNSYNCED;
  offline_cache_ready = door_state == DOOR_SYNCED && load_offline_cache();
  oled_display_set_paired(door_state == DOOR_SYNCED);
  oled_display_set_cache_ready(offline_cache_ready && offline_cache.count > 0);
  servo_set_event_callback(on_servo_event);
  show_default_screen();

  events = xQueueCreate(12, sizeof(controller_event_t));
  ESP_ERROR_CHECK(events ? ESP_OK : ESP_ERR_NO_MEM);
  ESP_ERROR_CHECK(mqtt_register_topic_handler("sync-status", on_mqtt_sync_status) &&
                      mqtt_register_topic_handler("totp-setup", on_mqtt_totp_setup) &&
                      mqtt_register_topic_handler("decision", on_mqtt_card_decision)
                      ? ESP_OK
                      : ESP_FAIL);
  ESP_ERROR_CHECK(xTaskCreate(controller_task, "controller", 6144, NULL, 5,
                              NULL) == pdPASS
                      ? ESP_OK
                      : ESP_ERR_NO_MEM);
}
