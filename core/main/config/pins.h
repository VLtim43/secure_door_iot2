#define RGB_LED_RED_GPIO 26
#define RGB_LED_GREEN_GPIO 25
#define RGB_LED_BLUE_GPIO 33

// MQTT connection status LED
#define MQTT_STATUS_LED_GPIO 2

// MFRC522 SPI wiring
#define RFID_SDA_GPIO 5
#define RFID_SCLK_GPIO 18
#define RFID_MOSI_GPIO 21
#define RFID_MISO_GPIO 19
// IRQ: not used
// GND: connect to GND
#define RFID_RST_GPIO -1
// VCC: connect to 3.3V

// IR receiver output
#define IR_RECEIVER_GPIO 13

// OLED
#define OLED_I2C_SDA_GPIO 23
#define OLED_I2C_SCL_GPIO 22

// Servo control signal; power servo from external 5V supply with shared GND.
#define SERVO_SIGNAL_GPIO 14

// Debug button between GPIO and GND; one click toggles sync, two open the door,
// three clear local sync status.
#define BUTTON_GPIO 32
