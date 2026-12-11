#include "serial_console.h"

#include <stdio.h>

#include "controller/controller.h"
#include "esp_console.h"
#include "esp_err.h"

// Use the same controller event as the physical triple-click gesture.
static int reset_door_sync(int argc, char** argv) {
  (void)argc;
  (void)argv;
  controller_clear_sync_status();
  puts("Local sync reset queued. Backend ownership is unchanged.");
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
  ESP_ERROR_CHECK(esp_console_cmd_register(&reset));
  ESP_ERROR_CHECK(esp_console_cmd_register(&sync));
  ESP_ERROR_CHECK(esp_console_start_repl(repl));
}
