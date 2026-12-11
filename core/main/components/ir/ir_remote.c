#include "ir_remote.h"

#include <stdbool.h>
#include <stdint.h>

#include "config/ir_codes.h"
#include "config/pins.h"
#include "driver/gpio.h"
#include "driver/rmt_rx.h"
#include "esp_err.h"
#include "esp_log.h"
#include "controller/controller.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char* TAG = "IR_REMOTE";

enum {
  IR_RESOLUTION_HZ = 1000000,
  IR_SYMBOL_BUFFER_SIZE = 128,
  IR_NEC_LEADER_HIGH_US = 9000,
  IR_NEC_LEADER_LOW_US = 4500,
  IR_NEC_BIT_MARK_US = 560,
  IR_NEC_ZERO_SPACE_US = 560,
  IR_NEC_ONE_SPACE_US = 1690,
  IR_NEC_LEADER_TOLERANCE_US = 1200,
  IR_NEC_BIT_TOLERANCE_US = 300,
  IR_NEC_SPACE_TOLERANCE_US = 500,
  IR_NEC_DATA_BITS = 32,
  IR_NEC_FRAME_SYMBOLS = IR_NEC_DATA_BITS + 1,
};

typedef struct {
  size_t num_symbols;
} ir_rx_event_t;

static rmt_symbol_word_t s_ir_symbols[IR_SYMBOL_BUFFER_SIZE];

// Map digits without printing authentication input to serial logs.
static int digit_key(uint32_t code) {
  static const uint32_t digit_codes[] = {
      IR_CODE_0, IR_CODE_1, IR_CODE_2, IR_CODE_3, IR_CODE_4,
      IR_CODE_5, IR_CODE_6, IR_CODE_7, IR_CODE_8, IR_CODE_9,
  };

  for (size_t i = 0; i < sizeof(digit_codes) / sizeof(digit_codes[0]); i++) {
    if (code == digit_codes[i]) {
      return (int)i;
    }
  }

  return -1;
}

// Name non-digit keys for serial diagnostics.
static const char* ir_remote_key_name(uint32_t code) {
  switch (code) {
    case IR_CODE_STAR:
      return "STAR";
    case IR_CODE_HASH:
      return "HASH";
    case IR_CODE_UP:
      return "UP";
    case IR_CODE_LEFT:
      return "LEFT";
    case IR_CODE_DOWN:
      return "DOWN";
    case IR_CODE_RIGHT:
      return "RIGHT";
    case IR_CODE_OK:
      return "OK";
    default:
      return "UNKNOWN";
  }
}

// Match NEC pulse timings within hardware tolerance.
static bool approx_equal(uint32_t value, uint32_t target, uint32_t tolerance) {
  uint32_t min = target > tolerance ? target - tolerance : 0;
  uint32_t max = target + tolerance;
  return value >= min && value <= max;
}

// Move completed RMT captures from the interrupt callback into the task queue.
static bool ir_remote_rx_done_callback(rmt_channel_handle_t channel,
                                       const rmt_rx_done_event_data_t* edata,
                                       void* user_data) {
  (void)channel;

  BaseType_t high_task_wakeup = pdFALSE;
  QueueHandle_t queue = (QueueHandle_t)user_data;
  ir_rx_event_t event = {
      .num_symbols = edata->num_symbols,
  };
  xQueueSendFromISR(queue, &event, &high_task_wakeup);
  return high_task_wakeup == pdTRUE;
}

// Decode the NEC frame in the legacy MSB-first format used by ir_codes.h.
static bool ir_remote_parse_nec(const rmt_symbol_word_t* symbols,
                                size_t num_symbols, uint32_t* raw_code) {
  if (num_symbols < IR_NEC_FRAME_SYMBOLS) {
    return false;
  }

  if (!approx_equal(symbols[0].duration0, IR_NEC_LEADER_HIGH_US,
                    IR_NEC_LEADER_TOLERANCE_US) ||
      !approx_equal(symbols[0].duration1, IR_NEC_LEADER_LOW_US,
                    IR_NEC_LEADER_TOLERANCE_US)) {
    return false;
  }

  // Shift the first received bit into the most-significant position.
  uint32_t code = 0;
  for (size_t i = 0; i < IR_NEC_DATA_BITS; i++) {
    const rmt_symbol_word_t* symbol = &symbols[i + 1];
    if (!approx_equal(symbol->duration0, IR_NEC_BIT_MARK_US,
                      IR_NEC_BIT_TOLERANCE_US)) {
      return false;
    }

    code <<= 1;
    if (approx_equal(symbol->duration1, IR_NEC_ZERO_SPACE_US,
                     IR_NEC_SPACE_TOLERANCE_US)) {
      continue;
    }

    if (approx_equal(symbol->duration1, IR_NEC_ONE_SPACE_US,
                     IR_NEC_SPACE_TOLERANCE_US)) {
      code |= 1U;
      continue;
    }

    return false;
  }

  *raw_code = code;
  return true;
}

// Collect remote pulses and forward recognized keys to the controller.
static void ir_remote_task(void* arg) {
  (void)arg;

  rmt_channel_handle_t rx_channel = NULL;
  rmt_rx_channel_config_t rx_config = {
      .clk_src = RMT_CLK_SRC_DEFAULT,
      .resolution_hz = IR_RESOLUTION_HZ,
      .mem_block_symbols = 64,
      .gpio_num = IR_RECEIVER_GPIO,
      .flags =
          {
              .invert_in = false,
              .with_dma = false,
          },
  };
  rmt_rx_event_callbacks_t callbacks = {
      .on_recv_done = ir_remote_rx_done_callback,
  };
  rmt_receive_config_t receive_config = {
      .signal_range_min_ns = 1000,
      .signal_range_max_ns = 12000000,
  };

  QueueHandle_t rx_queue = xQueueCreate(4, sizeof(ir_rx_event_t));
  configASSERT(rx_queue);
  ESP_ERROR_CHECK(rmt_new_rx_channel(&rx_config, &rx_channel));
  ESP_ERROR_CHECK(gpio_set_pull_mode(IR_RECEIVER_GPIO, GPIO_PULLUP_ONLY));
  ESP_ERROR_CHECK(
      rmt_rx_register_event_callbacks(rx_channel, &callbacks, rx_queue));
  ESP_ERROR_CHECK(rmt_enable(rx_channel));
  ESP_LOGI(TAG, "IR receiver ready on GPIO%d", IR_RECEIVER_GPIO);

  while (true) {
    ir_rx_event_t event;
    uint32_t raw_code = 0;

    ESP_ERROR_CHECK(rmt_receive(rx_channel, s_ir_symbols, sizeof(s_ir_symbols),
                                &receive_config));
    if (xQueueReceive(rx_queue, &event, portMAX_DELAY) != pdTRUE) {
      continue;
    }

    ESP_LOGI(TAG, "IR capture: %u symbols", (unsigned)event.num_symbols);
    if (!ir_remote_parse_nec(s_ir_symbols, event.num_symbols, &raw_code)) {
      if (event.num_symbols >= IR_NEC_FRAME_SYMBOLS) {
        ESP_LOGW(TAG, "NEC decode failed: first mark=%u space=%u us",
                 (unsigned)s_ir_symbols[0].duration0,
                 (unsigned)s_ir_symbols[0].duration1);
      }
      continue;
    }

    int digit = digit_key(raw_code);
    if (digit >= 0) {
      controller_access_digit((unsigned)digit);
      continue;
    }

    ESP_LOGI(TAG, "key=%s raw=0x%08lX", ir_remote_key_name(raw_code),
             (unsigned long)raw_code);
    if (raw_code == IR_CODE_LEFT) {
      controller_show_totp_text();
    } else if (raw_code == IR_CODE_RIGHT) {
      controller_show_totp_qr();
    } else if (raw_code == IR_CODE_OK) {
      controller_access_submit();
    } else if (raw_code == IR_CODE_STAR) {
      controller_access_erase();
    } else if (raw_code == IR_CODE_HASH) {
      controller_access_cancel();
    }
  }
}

// Start the task that manages the IR receiver's RMT channel.
void ir_remote_start(void) {
  BaseType_t task_created =
      xTaskCreate(ir_remote_task, "ir_remote", 4096, NULL, 5, NULL);
  ESP_ERROR_CHECK(task_created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
