#include "servo.h"

#include "config/pins.h"
#include "driver/ledc.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"

enum {
  SERVO_CLOSED_PULSE_US = 1000,
  SERVO_OPEN_PULSE_US = 1500,
  SERVO_PERIOD_US = 20000,
  SERVO_PWM_BITS = 13,
  SERVO_MOVE_MS = 500,
  SERVO_OPEN_MS = 5000,
};

typedef enum {
  SERVO_CLOSED,
  SERVO_OPENING,
  SERVO_OPEN,
  SERVO_CLOSING,
} servo_state_t;

static SemaphoreHandle_t state_lock;
static TimerHandle_t state_timer;
static servo_state_t state = SERVO_CLOSED;
static int seconds_remaining;
static servo_event_callback_t event_callback;

static void notify(servo_event_t event, int seconds) {
  if (event_callback) {
    event_callback(event, seconds);
  }
}

static void set_pulse(int pulse_us) {
  uint32_t duty = ((1U << SERVO_PWM_BITS) * pulse_us) / SERVO_PERIOD_US;
  ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty));
  ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0));
}

static void start_timer(TickType_t ticks) {
  configASSERT(xTimerChangePeriod(state_timer, ticks, 0) == pdPASS);
}

static void on_timer(TimerHandle_t timer) {
  (void)timer;
  xSemaphoreTake(state_lock, portMAX_DELAY);

  switch (state) {
    case SERVO_OPENING:
      state = SERVO_OPEN;
      seconds_remaining = SERVO_OPEN_MS / 1000;
      notify(SERVO_EVENT_COUNTDOWN, seconds_remaining);
      start_timer(pdMS_TO_TICKS(1000));
      break;
    case SERVO_OPEN:
      seconds_remaining--;
      if (seconds_remaining > 0) {
        notify(SERVO_EVENT_COUNTDOWN, seconds_remaining);
        start_timer(pdMS_TO_TICKS(1000));
        break;
      }
      state = SERVO_CLOSING;
      set_pulse(SERVO_CLOSED_PULSE_US);
      notify(SERVO_EVENT_CLOSING, 0);
      start_timer(pdMS_TO_TICKS(SERVO_MOVE_MS));
      break;
    case SERVO_CLOSING:
      state = SERVO_CLOSED;
      notify(SERVO_EVENT_CLOSED, 0);
      break;
    case SERVO_CLOSED:
      break;
  }

  xSemaphoreGive(state_lock);
}

void servo_request_open(void) {
  if (!state_lock) {
    return;
  }

  xSemaphoreTake(state_lock, portMAX_DELAY);
  if (state == SERVO_CLOSED) {
    state = SERVO_OPENING;
    set_pulse(SERVO_OPEN_PULSE_US);
    notify(SERVO_EVENT_OPENING, 0);
    start_timer(pdMS_TO_TICKS(SERVO_MOVE_MS));
  }
  xSemaphoreGive(state_lock);
}

void servo_set_event_callback(servo_event_callback_t callback) {
  event_callback = callback;
}

void servo_start(void) {
  ledc_timer_config_t timer_config = {
      .speed_mode = LEDC_LOW_SPEED_MODE,
      .duty_resolution = LEDC_TIMER_13_BIT,
      .timer_num = LEDC_TIMER_0,
      .freq_hz = 50,
      .clk_cfg = LEDC_AUTO_CLK,
  };
  ESP_ERROR_CHECK(ledc_timer_config(&timer_config));

  ledc_channel_config_t channel_config = {
      .gpio_num = SERVO_SIGNAL_GPIO,
      .speed_mode = LEDC_LOW_SPEED_MODE,
      .channel = LEDC_CHANNEL_0,
      .timer_sel = LEDC_TIMER_0,
      .duty = 0,
      .hpoint = 0,
  };
  ESP_ERROR_CHECK(ledc_channel_config(&channel_config));
  set_pulse(SERVO_CLOSED_PULSE_US);

  state_lock = xSemaphoreCreateMutex();
  configASSERT(state_lock);
  state_timer = xTimerCreate("servo", pdMS_TO_TICKS(SERVO_MOVE_MS), pdFALSE,
                             NULL, on_timer);
  configASSERT(state_timer);
}
