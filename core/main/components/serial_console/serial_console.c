#include "serial_console.h"

#include <stdio.h>

#include "components/wifi/wifi_clock.h"
#include "controller/controller.h"
#include "esp_console.h"
#include "esp_err.h"
#include "esp_system.h"

// Store station credentials and reboot so Wi-Fi, time sync, and MQTT reconnect.
static int set_wifi(int argc, char** argv) {
  if (argc < 2 || argc > 3) {
    puts("Usage: wifi_set \"SSID\" [\"password\"]");
    return ESP_ERR_INVALID_ARG;
  }
  esp_err_t err = wifi_clock_save_credentials(argv[1], argc == 3 ? argv[2] : "");
  if (err == ESP_ERR_INVALID_ARG) {
    puts("Use a 1-32 byte SSID and an 8-63 byte password or a 64-digit hex key.");
    return err;
  }
  if (err != ESP_OK) {
    printf("Could not save Wi-Fi credentials: %s\n", esp_err_to_name(err));
    return err;
  }
  puts("Wi-Fi credentials saved. Restarting.");
  fflush(stdout);
  esp_restart();
  return 0;
}

// Use the same controller event as the physical triple-click gesture.
static int reset_door_sync(int argc, char** argv) {
  (void)argc;
  (void)argv;
  controller_clear_sync_status();
  puts("Local sync reset queued. Backend ownership is unchanged.");
  return 0;
}

// Clear only the local approved-card cache; keep pairing and cloud records.
static int clear_cache(int argc, char** argv) {
  (void)argc;
  (void)argv;
  controller_clear_offline_cache();
  puts("RFID cache clear queued. Pairing and cloud records are unchanged.");
  return 0;
}

// Use the same controller event as the physical single-click gesture.
static int toggle_sync(int argc, char** argv) {
  (void)argc;
  (void)argv;
  controller_request_sync_toggle();
  puts("Pairing toggle queued.");
  return 0;
}

// Disconnect Wi-Fi temporarily so offline RFID behavior can be tested.
static int wifi_offline(int argc, char** argv) {
  (void)argc;
  (void)argv;
  wifi_clock_simulate_offline();
  puts("Wi-Fi disabled for 30 seconds.");
  return 0;
}

// ESP-IDF supplies line editing, help, and command dispatch over the console UART.
void serial_console_start(void) {
  esp_console_repl_t* repl = NULL;
  esp_console_repl_config_t config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
  config.prompt = "door> ";
  esp_console_dev_uart_config_t uart = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_console_new_repl_uart(&uart, &config, &repl));

  const esp_console_cmd_t reset = {
      .command = "reset_door_sync",
      .help = "Clear local pairing (same as triple-click); keep cloud owner",
      .func = reset_door_sync,
  };
  const esp_console_cmd_t sync = {
      .command = "sync",
      .help = "Start/cancel pairing (same as single-click)",
      .func = toggle_sync,
  };
  const esp_console_cmd_t cache = {
      .command = "clear_cache",
      .help = "Clear local RFID cache only",
      .func = clear_cache,
  };
  const esp_console_cmd_t wifi = {
      .command = "wifi_set",
      .help = "Save Wi-Fi credentials and restart",
      .hint = " \"SSID\" [\"password\"]",
      .func = set_wifi,
  };
  const esp_console_cmd_t offline = {
      .command = "wifi_offline",
      .help = "Disconnect Wi-Fi for 30 seconds",
      .func = wifi_offline,
  };
  ESP_ERROR_CHECK(esp_console_cmd_register(&reset));
  ESP_ERROR_CHECK(esp_console_cmd_register(&sync));
  ESP_ERROR_CHECK(esp_console_cmd_register(&cache));
  ESP_ERROR_CHECK(esp_console_cmd_register(&wifi));
  ESP_ERROR_CHECK(esp_console_cmd_register(&offline));
  ESP_ERROR_CHECK(esp_console_start_repl(repl));
}
