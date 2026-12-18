/*
 * config.h  -  Saari user-settings yahan hain. Sirf yahi file edit karni hai.
 *
 * Pin map board "BATTERY WITH DW01A" (KiCad PCB) se nikala gaya hai:
 *   ESP32-WROOM-32U  IO23 -> I2C_SDA  (BQ27441, OLED J6, header J3)
 *   ESP32-WROOM-32U  IO22 -> I2C_SCL
 *   ESP32-WROOM-32U  IO27 -> GPOUT    (BQ27441 interrupt, R15 10k pull-up)
 *   BQ24075 CHG / PGOOD sirf LEDs (D4 red / D5 blue) pe hain, ESP32 pe nahi.
 */
#pragma once

// ============================ PINS ============================
#define PIN_I2C_SDA          23
#define PIN_I2C_SCL          22
#define PIN_GPOUT            27        // BQ27441 GPOUT (open-drain, active-low pulse)
#define I2C_FREQ_HZ          100000UL  // BQ27441 max 400 kHz; 100 kHz safest

// ====================== BATTERY PARAMETERS =====================
// !!! APNE CELL KE HISAAB SE BADLO !!!
#define BATTERY_DESIGN_CAPACITY_MAH   2000   // cell ki rated capacity (mAh)
#define BATTERY_NOMINAL_VOLTAGE_MV    3700   // Li-ion nominal (Design Energy = cap x 3.7 V)
#define BATTERY_MAX_VOLTAGE_MV        4200   // BQ24075 charge voltage
// Terminate Voltage = "0 %" kis voltage pe maana jaye.
// SPX3819 LDO ka dropout ~0.3 V hai, isliye 3.3 V rail ~3.55 V battery ke neeche
// girne lagti hai. 3300 mV pe 0 % rakhne se ESP32 brown-out se pehle 0 % dikhega.
#define BATTERY_TERMINATE_VOLTAGE_MV  3300
// BQ24075: ISET = 1.13k -> Ichg ~ 890/1130 = ~790 mA, termination ~10 % = ~79 mA.
// Gauge ka taper current charger termination se thoda zyada hona chahiye
// taaki gauge "FULL" (FC flag) detect kar sake.
#define CHARGER_TAPER_CURRENT_MA      100
// Agar charging me current NEGATIVE dikhe to sense resistor (R12) ulta laga hai: 1 karo.
#define SENSE_CURRENT_INVERT          0

// ========================= THRESHOLDS ==========================
#define SOC_LOW_PCT            20     // warning
#define SOC_CRITICAL_PCT       5      // critical
#define VOLT_HIGH_MV           4250   // over-voltage alert
#define TEMP_CHARGE_MIN_C      0.0f   // Li-ion charge window 0..45 C
#define TEMP_CHARGE_MAX_C      45.0f
#define TEMP_DISCHARGE_MIN_C   -20.0f // Li-ion discharge window -20..60 C
#define TEMP_DISCHARGE_MAX_C   60.0f
#define SOH_WARN_PCT           80     // isse kam = battery replace karo
#define CURRENT_IDLE_BAND_MA   10     // |I| < 10 mA = idle

// ===================== SOH LEARNING GUIDE =======================
#define LEARN_REST_AFTER_CHARGE_MIN  120   // full charge ke baad rest (minutes)
#define LEARN_DISCHARGE_TARGET_PCT   10    // itne % tak discharge karo

// ===================== OPTIONAL EXTERNAL NTC ====================
// Board pe abhi koi NTC cell ke saath nahi hai (BQ24075 TS pin pe fixed 10k, R26).
// BQ27441 apna internal die-temperature use karta hai.
// Agar aap 10k NTC cell pe chipka ke IO34 pe lagao (3V3 -> 10k -> IO34 -> NTC -> GND)
// to isse 1 karo: firmware NTC padh ke gauge ko temperature dega (TEMPS=1).
#define USE_EXTERNAL_NTC       0
#define PIN_NTC                34
#define NTC_SERIES_R_OHM       10000.0f
#define NTC_R25_OHM            10000.0f
#define NTC_BETA               3950.0f
#define NTC_VREF_MV            3300.0f

// ============================ OLED =============================
#define OLED_ENABLE            1
#define OLED_I2C_ADDR          0x3C   // SSD1306 128x64 on connector J6
#define OLED_WIDTH             128
#define OLED_HEIGHT            64
#define OLED_PAGE_INTERVAL_MS  4000   // page auto-rotate time
#define OLED_REFRESH_MS        250
#define OLED_ALERT_EVERY_MS    8000   // critical alert ho to har 8 s me...
#define OLED_ALERT_SHOW_MS     2000   // ...2 s ke liye full-screen alert

// ============================ WIFI =============================
#define WIFI_ENABLE            1
// STA_SSID khaali chhodo to ESP32 khud ka hotspot (AP) banayega.
#define WIFI_STA_SSID          ""
#define WIFI_STA_PASS          ""
#define WIFI_AP_SSID           "BatteryMonitor"
#define WIFI_AP_PASS           "battery123"   // kam se kam 8 characters
#define WIFI_CONNECT_TIMEOUT_MS 12000

// ====================== TIMING / LOGGING ========================
#define SAMPLE_PERIOD_MS       1000   // gauge kitni der me padhna hai
#define SERIAL_BAUD            115200
#define SERIAL_PRINT_PERIOD_MS 2000
#define SERIAL_JSON_DEFAULT    0      // 1 = serial pe JSON lines (logging/Python ke liye)
#define NVS_SAVE_STEP_MAH      10.0f  // cycle counter flash me kitne mAh pe save ho
