#include "OLED_display.h"

#include "config/pins.h"
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "esp_log.h"
#include "qrcodegen.h"
#include "ssd1306.h"

static const char* TAG = "OLED";
static ssd1306_handle_t s_display_handle;
static bool s_wifi_connected;
static bool s_mqtt_connected;
static bool s_paired;
static bool s_cache_ready;
static bool s_qrcode_visible;

enum {
  OLED_CACHE_ICON_X = 96,
  OLED_PAIRING_ICON_X = 104,
  OLED_AWS_ICON_X = 112,
  OLED_WIFI_ICON_X = 120,
};

// SSD1306 page bytes: one byte per vertical column of the 8x8 Wi-Fi icon.
static const uint8_t WIFI_ICON_8X8[] = {0x04, 0x12, 0x09, 0x65,
                                        0x65, 0x09, 0x12, 0x04};
static const uint8_t BLANK_ICON_8X8[8] = {0};
static const uint8_t AWS_ICON_8X8[] = {0x7e, 0x09, 0x09, 0x09,
                                        0x7e, 0x00, 0x00, 0x00};
static const uint8_t PAIRING_ICON_8X8[] = {0x7f, 0x09, 0x09, 0x09,
                                            0x06, 0x00, 0x00, 0x00};
static const uint8_t CACHE_ICON_8X8[] = {0x3e, 0x41, 0x41, 0x41,
                                          0x41, 0x41, 0x22, 0x00};

// Draw pairing status beside the Wi-Fi and AWS icons without using a text row.
static void oled_display_draw_header(void) {
  const uint8_t* wifi_icon = s_wifi_connected ? WIFI_ICON_8X8 : BLANK_ICON_8X8;
  const uint8_t* aws_icon = s_mqtt_connected ? AWS_ICON_8X8 : BLANK_ICON_8X8;
  const uint8_t* pairing_icon = s_paired ? PAIRING_ICON_8X8 : BLANK_ICON_8X8;
  const uint8_t* cache_icon = s_cache_ready ? CACHE_ICON_8X8 : BLANK_ICON_8X8;
  ESP_ERROR_CHECK(ssd1306_display_image(s_display_handle, 0,
                                        OLED_CACHE_ICON_X, cache_icon, 8));
  ESP_ERROR_CHECK(ssd1306_display_image(s_display_handle, 0,
                                        OLED_PAIRING_ICON_X, pairing_icon, 8));
  ESP_ERROR_CHECK(ssd1306_display_image(s_display_handle, 0,
                                        OLED_WIFI_ICON_X, wifi_icon, 8));
  ESP_ERROR_CHECK(ssd1306_display_image(s_display_handle, 0,
                                        OLED_AWS_ICON_X, aws_icon, 8));
}

void oled_display_set_wifi_connected(bool connected) {
  s_wifi_connected = connected;
  if (s_display_handle && !s_qrcode_visible) {
    oled_display_draw_header();
  }
}

void oled_display_set_mqtt_connected(bool connected) {
  s_mqtt_connected = connected;
  if (s_display_handle && !s_qrcode_visible) {
    oled_display_draw_header();
  }
}

// Cache the controller's pairing state for the next screen redraw.
void oled_display_set_paired(bool paired) {
  s_paired = paired;
  if (s_display_handle && !s_qrcode_visible) {
    oled_display_draw_header();
  }
}

void oled_display_set_cache_ready(bool ready) {
  s_cache_ready = ready;
  if (s_display_handle && !s_qrcode_visible) {
    oled_display_draw_header();
  }
}

// Render up to seven rows of normal text below the status header.
void oled_display_show_text(const char* text) {
  if (s_display_handle == NULL || text == NULL) {
    return;
  }

  ESP_ERROR_CHECK(ssd1306_clear_display(s_display_handle, false));
  for (unsigned page = 1; page < 8 && *text != '\0'; page++) {
    char line[17];
    unsigned length = 0;
    while (length < sizeof(line) - 1 && *text != '\0' && *text != '\n') {
      line[length++] = *text++;
    }
    line[length] = '\0';
    if (*text == '\n') {
      text++;
    }
    if (length) {
      ESP_ERROR_CHECK(
          ssd1306_display_text(s_display_handle, page, line, false));
    }
  }
  oled_display_draw_header();
  s_qrcode_visible = false;
}

// Draw setup codes on a full-width, double-size line.
static void show_setup_code(const char* title, const char* code,
                            const char* hint, const char* footer) {
  if (s_display_handle == NULL || code == NULL) {
    return;
  }

  ESP_ERROR_CHECK(ssd1306_clear_display(s_display_handle, false));
  ESP_ERROR_CHECK(ssd1306_display_text(s_display_handle, 1, title, false));
  ESP_ERROR_CHECK(ssd1306_display_text_x2(s_display_handle, 3, code, false));
  ESP_ERROR_CHECK(ssd1306_display_text(s_display_handle, 6, hint, false));
  if (footer != NULL) {
    ESP_ERROR_CHECK(ssd1306_display_text(s_display_handle, 7, footer, false));
  }
  oled_display_draw_header();
  s_qrcode_visible = false;
}

void oled_display_show_sync_code(const char* code) {
  show_setup_code("Door setup", code, "1 click: cancel", "2 min");
}

void oled_display_show_totp_secret(const char* secret) {
  show_setup_code("TOTP setup", secret, "Right: QR", NULL);
}

// Generate and show a QR code in place of the normal text screen.
void oled_display_qrcode(const char* text) {
  if (s_display_handle == NULL || text == NULL) {
    return;
  }

  uint8_t temp[qrcodegen_BUFFER_LEN_FOR_VERSION(1)];
  uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(1)];

  if (!qrcodegen_encodeText(text, temp, qr, qrcodegen_Ecc_MEDIUM, 1, 1,
                            qrcodegen_Mask_AUTO, false)) {
    ESP_LOGE(TAG, "Text does not fit Version 1 QR");
    return;
  }

  const int size = qrcodegen_getSize(qr);  // 21
  const int scale = 3;
  const int border = 0;  // required quiet zone, in modules
  const int x0 = (128 - (size + 2 * border) * scale) / 2;
  const int y0 = (64 - (size + 2 * border) * scale) / 2;
  ESP_ERROR_CHECK(ssd1306_clear_display(s_display_handle, false));

  for (int y = 0; y < size; y++) {
    for (int x = 0; x < size; x++) {
      if (!qrcodegen_getModule(qr, x, y)) {
        continue;
      }

      for (int dy = 0; dy < scale; dy++) {
        for (int dx = 0; dx < scale; dx++) {
          ESP_ERROR_CHECK(ssd1306_set_pixel(
              s_display_handle, x0 + (x + border) * scale + dx,
              y0 + (y + border) * scale + dy, false));
        }
      }
    }
  }

  ESP_ERROR_CHECK(ssd1306_display_pages(s_display_handle));
  s_qrcode_visible = true;
}

// Set up the I2C OLED and show the initial startup message.
void oled_display_start(void) {
  i2c_master_bus_config_t bus_config = {
      .i2c_port = I2C_NUM_0,
      .sda_io_num = OLED_I2C_SDA_GPIO,
      .scl_io_num = OLED_I2C_SCL_GPIO,
      .clk_source = I2C_CLK_SRC_DEFAULT,
      .glitch_ignore_cnt = 7,
      .flags.enable_internal_pullup = true,
  };

  i2c_master_bus_handle_t bus_handle = NULL;
  ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, &bus_handle));
  ssd1306_config_t display_config = I2C_SSD1306_128x64_CONFIG_DEFAULT;
  ESP_ERROR_CHECK(ssd1306_init(bus_handle, &display_config, &s_display_handle));
  ESP_LOGI(TAG, "ready on SDA=%d SCL=%d", OLED_I2C_SDA_GPIO, OLED_I2C_SCL_GPIO);
  oled_display_show_text("Initializing");
}
