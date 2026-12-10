#pragma once

// --- Firmware Identity ---
#ifndef FW_VERSION
#define FW_VERSION "2026.12.10.001-dev"   // release builds pass -DFW_VERSION
#endif
#define FW_SKU     "nuvoxel-scan"      // Device type for OTA routing
#ifndef FW_CHANNEL
#define FW_CHANNEL "stable"
#endif

// ============================================================
// NuVoxel — FillaScan Configuration
// ESP32-S3 2.8" ILI9341 Touch Board + PN5180(Pico) + NAU7802
// + AS7341(I2C)
// ============================================================

// --- Pin Assignments ---

// ── ESP32-S3 2.8" ILI9341 Touch Board (lcdwiki 2.8inch ESP32-S3) ──
// Display is built-in; 4 expansion GPIOs on 1.25mm connector: IO2, IO3, IO14, IO21

// SPI bus (shared display + future peripherals)
#define SPI_SCK_PIN     12
#define SPI_MOSI_PIN    11
#define SPI_MISO_PIN    13

// Display SPI (directly connected on-board)
#define TFT_CS_PIN      10
#define TFT_DC_PIN      46
#define TFT_RST_PIN     -1   // No reset pin on this board
#define TFT_BLK_PIN     45

// Capacitive touch (FT6336G) + external sensors share I2C bus
// The board's I2C header and touch controller are both on GPIO 15/16.
#define TOUCH_SDA       16
#define TOUCH_SCL       15
#define TOUCH_INT       17
#define TOUCH_RST       18

// I2C bus — shared with touch (NFC in I2C mode, NAU7802, color)
#define I2C_SDA         16

// HX711 load cell on GPIO: not wired on the 2.8" touch board (-1 = none; the
// NAU7802 on I2C is used instead).
#ifndef HX711_SCK_PIN
#define HX711_SCK_PIN   -1
#endif
#ifndef HX711_DT_PIN
#define HX711_DT_PIN    -1
#endif
#define I2C_SCL         15

// NFC via Pico I2C coprocessor (PN5180 on Pico SPI)
// Uses shared I2C bus (SDA=16, SCL=15) + interrupt pin
#define NFC_PICO_INT_PIN    43   // Pico INT output (active LOW) — UART RXD pad

// Battery voltage ADC
#define BATTERY_ADC_PIN  9

// Button (BOOT key)
#define BUTTON_PIN       0

// UART (exposed on header)
#define UART_RX_PIN     43
#define UART_TX_PIN     44

// --- Weight Settings ---
#define WEIGHT_SAMPLES          10
#define WEIGHT_CALIBRATION      145.724f
#define WEIGHT_STABLE_THRESHOLD 1.0f
#define WEIGHT_STABLE_COUNT     5
#define WEIGHT_READ_INTERVAL_MS 250
#define WEIGHT_TARE_SAMPLES     64
#define WEIGHT_MIN_VALID        -100.0f
#define WEIGHT_MAX_VALID        10000.0f

// --- Object Detection Thresholds ---
#define OBJECT_PRESENT_THRESHOLD 5.0f
#define OBJECT_REMOVED_THRESHOLD 3.0f

// --- NFC Settings ---
#define NFC_POLL_INTERVAL_MS    250
#define NFC_TIMEOUT_MS          3000

// --- Scan State Machine ---
#define SCAN_STABILIZE_MS       2000
#define SCAN_DEBOUNCE_MS        500
#define API_POST_DEBOUNCE_MS    1000
#define API_POLL_INTERVAL_MS    3000

// --- WiFi ---
#define WIFI_CONNECT_TIMEOUT_MS 10000
#define WIFI_RETRY_INTERVAL_MS  30000

// --- Provisioning ---
#define BLE_DEVICE_NAME_PREFIX  "NuVoxel-Scan-"

// --- API ---
#define API_TIMEOUT_MS          10000
#define DEFAULT_API_URL         "https://nuvoxel.com"

// --- MQTT ---
#define DEFAULT_MQTT_URL        "wss://mqtt.nuvoxel.com/mqtt"
#define MQTT_TELEMETRY_INTERVAL_MS  (30 * 1000UL)   // 30 seconds

// --- Weight ADC (NAU7802 preferred, HX711 fallback) ---
#define NAU7802_ADDR            0x2A
#define NAU7802_AFE_CAL_INTERVAL_MS  (5 * 60 * 1000UL)  // Recalibrate AFE every 5 min

// --- Color Sensor I2C Addresses ---
#define AS7341_ADDR             0x39    // Also AS7343 — differentiated by ID register
#define AS7265X_ADDR            0x49
#define TCS34725_ADDR           0x29
#define OPT4048_ADDR            0x44
#define AS7331_ADDR             0x74    // UV spectral sensor

// --- AS7341/AS7343 Settings ---
#define COLOR_AS7341_ATIME      100
#define COLOR_AS7341_ASTEP      999
#define COLOR_AS7341_GAIN       10  // AS7341_GAIN_256X

// --- TCS34725 Settings ---
#define COLOR_TCS34725_ITIME    0xEB  // 50ms integration


// --- OTA Updates ---
// Updates: signed releases at github.com/nuvoxel/scan, read by nv_update.
#define OTA_RELEASE_BASE        "https://github.com/nuvoxel/scan/releases"
#define OTA_IMAGE_ID            "nuvoxel-scan-touch"
#define OTA_CHECK_INTERVAL_MS   (5 * 60 * 1000UL)  // device_config default (checks are on request)

// --- Environmental Reporting ---
#define ENV_REPORT_INTERVAL_MS  (5 * 60 * 1000UL)  // 5 minutes

// --- Device Config Defaults (overridden by server) ---
#define DEFAULT_ENV_REPORT_INTERVAL_MS  (5 * 60 * 1000UL)
#define DEFAULT_STATUS_INTERVAL_MS      2000

// --- Label Printer (Phomemo M120) ---
#define PRINTER_USB_VID         0x0493  // Nuvoton
#define PRINTER_USB_PID         0xB002
#define PRINTER_MAX_WIDTH_MM    50
#define PRINTER_MAX_HEIGHT_MM   200     // Continuous feed
#define PRINTER_DPI             203
#define PRINTER_DOTS_PER_LINE   384     // 48mm * 8 dots/mm

// --- Serial ---
#define SERIAL_BAUD             115200
