/*
 * ===========================================================================
 *  BATTERY MONITOR - SINGLE FILE VERSION (copy-paste friendly)
 *  Board "BATTERY WITH DW01A": ESP32-WROOM-32U + BQ27441-G1 + SSD1306 OLED
 *
 *  Arduino IDE:
 *   1. Board: "ESP32 Dev Module"
 *   2. Library Manager: "Adafruit SSD1306" + "Adafruit GFX Library"
 *   3. Neeche CONFIG section me BATTERY_DESIGN_CAPACITY_MAH apne cell ka daalo
 *   4. Upload, Serial Monitor 115200
 * ===========================================================================
 */
#include <Arduino.h>
#include <Wire.h>
#include <Preferences.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <WiFi.h>
#include <WebServer.h>

// ==========================================================================
//  config.h
// ==========================================================================
/*
 * config.h  -  Saari user-settings yahan hain. Sirf yahi file edit karni hai.
 *
 * Pin map board "BATTERY WITH DW01A" (KiCad PCB) se nikala gaya hai:
 *   ESP32-WROOM-32U  IO23 -> I2C_SDA  (BQ27441, OLED J6, header J3)
 *   ESP32-WROOM-32U  IO22 -> I2C_SCL
 *   ESP32-WROOM-32U  IO27 -> GPOUT    (BQ27441 interrupt, R15 10k pull-up)
 *   BQ24075 CHG / PGOOD sirf LEDs (D4 red / D5 blue) pe hain, ESP32 pe nahi.
 */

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

// ==========================================================================
//  BQ27441.h
// ==========================================================================
/*
 * BQ27441.h  -  TI BQ27441-G1 fuel gauge driver (no external library needed)
 *
 * Reference: TI SLUUAC9 (bq27441-G1 Technical Reference Manual)
 * I2C address 0x55, Impedance Track algorithm.
 * Data memory RAM me hoti hai -> battery hatane / POR pe reset ho jati hai,
 * isliye har boot pe ITPOR flag check karke config dobara likhte hain.
 */

namespace bq27441 {
// ---------- Standard commands ----------
constexpr uint8_t CMD_CONTROL          = 0x00;
constexpr uint8_t CMD_TEMPERATURE      = 0x02;  // 0.1 K
constexpr uint8_t CMD_VOLTAGE          = 0x04;  // mV
constexpr uint8_t CMD_FLAGS            = 0x06;
constexpr uint8_t CMD_NOM_AVAIL_CAP    = 0x08;  // mAh
constexpr uint8_t CMD_FULL_AVAIL_CAP   = 0x0A;
constexpr uint8_t CMD_REM_CAP          = 0x0C;  // filtered
constexpr uint8_t CMD_FULL_CHG_CAP     = 0x0E;  // filtered
constexpr uint8_t CMD_AVG_CURRENT      = 0x10;  // mA, signed (+ = charging)
constexpr uint8_t CMD_STBY_CURRENT     = 0x12;
constexpr uint8_t CMD_MAX_LOAD_CURRENT = 0x14;
constexpr uint8_t CMD_AVG_POWER        = 0x18;  // mW, signed
constexpr uint8_t CMD_SOC              = 0x1C;  // %
constexpr uint8_t CMD_INT_TEMPERATURE  = 0x1E;  // 0.1 K
constexpr uint8_t CMD_SOH              = 0x20;  // LSB = SOH %, MSB = SOH status
constexpr uint8_t CMD_REM_CAP_UNFL     = 0x28;
constexpr uint8_t CMD_REM_CAP_FIL      = 0x2A;
constexpr uint8_t CMD_FULL_CAP_UNFL    = 0x2C;
constexpr uint8_t CMD_FULL_CAP_FIL     = 0x2E;
constexpr uint8_t CMD_SOC_UNFL         = 0x30;

// ---------- Extended commands ----------
constexpr uint8_t EXT_OPCONFIG     = 0x3A;
constexpr uint8_t EXT_DESIGN_CAP   = 0x3C;
constexpr uint8_t EXT_DATA_CLASS   = 0x3E;
constexpr uint8_t EXT_DATA_BLOCK   = 0x3F;
constexpr uint8_t EXT_BLOCK_DATA   = 0x40;  // 0x40..0x5F (32 bytes)
constexpr uint8_t EXT_BLOCK_CKSUM  = 0x60;
constexpr uint8_t EXT_BLOCK_CTRL   = 0x61;

// ---------- Control() sub-commands ----------
constexpr uint16_t CTL_STATUS          = 0x0000;
constexpr uint16_t CTL_DEVICE_TYPE     = 0x0001;
constexpr uint16_t CTL_FW_VERSION      = 0x0002;
constexpr uint16_t CTL_DM_CODE         = 0x0004;
constexpr uint16_t CTL_CHEM_ID         = 0x0008;
constexpr uint16_t CTL_BAT_INSERT      = 0x000C;
constexpr uint16_t CTL_BAT_REMOVE      = 0x000D;
constexpr uint16_t CTL_SET_CFGUPDATE   = 0x0013;
constexpr uint16_t CTL_SEALED          = 0x0020;
constexpr uint16_t CTL_RESET           = 0x0041;
constexpr uint16_t CTL_SOFT_RESET      = 0x0042;
constexpr uint16_t UNSEAL_KEY          = 0x8000;  // 2 baar likhna hota hai

// ---------- Flags() bits ----------
constexpr uint16_t FLAG_OT        = 1u << 15;
constexpr uint16_t FLAG_UT        = 1u << 14;
constexpr uint16_t FLAG_FC        = 1u << 9;
constexpr uint16_t FLAG_CHG       = 1u << 8;
constexpr uint16_t FLAG_OCVTAKEN  = 1u << 7;
constexpr uint16_t FLAG_ITPOR     = 1u << 5;
constexpr uint16_t FLAG_CFGUPMODE = 1u << 4;
constexpr uint16_t FLAG_BAT_DET   = 1u << 3;
constexpr uint16_t FLAG_SOC1      = 1u << 2;
constexpr uint16_t FLAG_SOCF      = 1u << 1;
constexpr uint16_t FLAG_DSG       = 1u << 0;

// ---------- CONTROL_STATUS bits ----------
constexpr uint16_t CS_SS       = 1u << 13;  // sealed
constexpr uint16_t CS_INITCOMP = 1u << 7;
constexpr uint16_t CS_HIBERNATE= 1u << 6;
constexpr uint16_t CS_SLEEP    = 1u << 4;
constexpr uint16_t CS_VOK      = 1u << 1;

// ---------- Data memory subclasses ----------
constexpr uint8_t CLASS_DISCHARGE = 49;
constexpr uint8_t CLASS_REGISTERS = 64;
constexpr uint8_t CLASS_STATE     = 82;

constexpr uint16_t OPCONFIG_TEMPS = 1u << 0;  // 1 = host temperature

constexpr uint16_t DEVICE_ID = 0x0421;
constexpr uint8_t  I2C_ADDR  = 0x55;
}  // namespace bq27441

struct GaugeConfig {
  uint16_t designCapacity_mAh;
  uint16_t designEnergy_mWh;
  uint16_t terminateVoltage_mV;
  uint16_t taperRate;          // = DesignCap / (0.1 * TaperCurrent)
  uint8_t  soc1Set_pct;        // SOC1 flag set   (low battery)
  uint8_t  soc1Clear_pct;
  uint8_t  socfSet_pct;        // SOCF flag set   (final / critical)
  uint8_t  socfClear_pct;
  bool     hostTemperature;    // true = host Temperature() likhega (external NTC)
};

struct GaugeData {
  uint16_t voltage_mV          = 0;
  int16_t  avgCurrent_mA       = 0;
  int16_t  standbyCurrent_mA   = 0;
  int16_t  maxLoadCurrent_mA   = 0;
  int16_t  avgPower_mW         = 0;
  uint8_t  soc_pct             = 0;
  uint8_t  socUnfiltered_pct   = 0;
  uint8_t  soh_pct             = 0;
  uint8_t  sohStatus           = 0;   // 0 invalid,1 instant,2 initial,3 ready
  uint16_t remainingCap_mAh    = 0;
  uint16_t fullChargeCap_mAh   = 0;
  uint16_t nominalAvailCap_mAh = 0;
  uint16_t fullAvailCap_mAh    = 0;
  uint16_t remCapUnfilt_mAh    = 0;
  uint16_t fullCapUnfilt_mAh   = 0;
  uint16_t designCap_mAh       = 0;
  float    temperature_C       = 0;
  float    internalTemp_C      = 0;
  uint16_t flags               = 0;
  uint16_t controlStatus       = 0;
};

class BQ27441 {
 public:
  bool begin(TwoWire &wire = Wire, uint8_t addr = bq27441::I2C_ADDR);

  // Identity / status
  bool     probe();                                 // device type == 0x0421 ?
  bool     deviceType(uint16_t &out)  { return control(bq27441::CTL_DEVICE_TYPE, &out); }
  bool     fwVersion(uint16_t &out)   { return control(bq27441::CTL_FW_VERSION, &out); }
  bool     dmCode(uint16_t &out)      { return control(bq27441::CTL_DM_CODE, &out); }
  bool     controlStatus(uint16_t &out){ return control(bq27441::CTL_STATUS, &out); }
  bool     flags(uint16_t &out)       { return readWord(bq27441::CMD_FLAGS, out); }
  bool     waitInitComplete(uint32_t timeout_ms);
  bool     isSealed(bool &sealed);

  // Configuration (Design Capacity, Terminate Voltage, Taper ...)
  bool     needsConfig(const GaugeConfig &cfg, bool &needed);
  bool     applyConfig(const GaugeConfig &cfg);

  // Runtime
  bool     read(GaugeData &d);
  bool     writeTemperature(float celsius);         // only when TEMPS = 1
  bool     softReset();
  bool     hardReset();

  // Low level
  bool     readWord(uint8_t cmd, uint16_t &val);
  bool     control(uint16_t sub, uint16_t *result = nullptr);
  uint32_t errorCount() const { return errors_; }

 private:
  TwoWire *w_    = nullptr;
  uint8_t  addr_ = bq27441::I2C_ADDR;
  uint32_t errors_ = 0;

  bool writeBytes(uint8_t cmd, const uint8_t *data, size_t len);
  bool readBytes(uint8_t cmd, uint8_t *data, size_t len);
  bool writeByte(uint8_t cmd, uint8_t v) { return writeBytes(cmd, &v, 1); }

  bool unseal();
  bool seal();
  bool enterCfgUpdate();
  bool exitCfgUpdate();
  bool waitFlag(uint16_t mask, bool wantSet, uint32_t timeout_ms);
  bool selectBlock(uint8_t classId, uint8_t blockIdx);
  bool readBlock(uint8_t classId, uint8_t blockIdx, uint8_t buf[32]);
  bool writeBlock(uint8_t classId, uint8_t blockIdx, const uint8_t buf[32]);
  static uint8_t checksum(const uint8_t buf[32]);
};

// ==========================================================================
//  BQ27441.cpp
// ==========================================================================
using namespace bq27441;

static inline uint16_t be16(const uint8_t *p) { return (uint16_t(p[0]) << 8) | p[1]; }
static inline void putBe16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v & 0xFF; }
static inline float kelvin10ToC(uint16_t k10) { return k10 / 10.0f - 273.15f; }

// ------------------------------------------------------------------ I2C core
bool BQ27441::begin(TwoWire &wire, uint8_t addr) {
  w_ = &wire;
  addr_ = addr;
  return probe();
}

bool BQ27441::writeBytes(uint8_t cmd, const uint8_t *data, size_t len) {
  w_->beginTransmission(addr_);
  w_->write(cmd);
  w_->write(data, len);
  if (w_->endTransmission(true) != 0) { errors_++; return false; }
  delayMicroseconds(100);  // gauge ko command process karne do (t_BUF)
  return true;
}

bool BQ27441::readBytes(uint8_t cmd, uint8_t *data, size_t len) {
  w_->beginTransmission(addr_);
  w_->write(cmd);
  if (w_->endTransmission(false) != 0) { errors_++; return false; }  // repeated start
  size_t got = w_->requestFrom(addr_, (uint8_t)len);
  if (got != len) { errors_++; while (w_->available()) w_->read(); return false; }
  for (size_t i = 0; i < len; i++) data[i] = w_->read();
  return true;
}

bool BQ27441::readWord(uint8_t cmd, uint16_t &val) {
  uint8_t b[2];
  if (!readBytes(cmd, b, 2)) return false;
  val = uint16_t(b[0]) | (uint16_t(b[1]) << 8);  // standard commands: little-endian
  return true;
}

bool BQ27441::control(uint16_t sub, uint16_t *result) {
  uint8_t b[2] = { uint8_t(sub & 0xFF), uint8_t(sub >> 8) };
  if (!writeBytes(CMD_CONTROL, b, 2)) return false;
  if (!result) return true;
  delay(2);
  return readWord(CMD_CONTROL, *result);
}

// ------------------------------------------------------------------ identity
bool BQ27441::probe() {
  uint16_t id = 0;
  return deviceType(id) && id == DEVICE_ID;
}

bool BQ27441::waitInitComplete(uint32_t timeout_ms) {
  uint32_t t0 = millis();
  do {
    uint16_t cs;
    if (controlStatus(cs) && (cs & CS_INITCOMP)) return true;
    delay(50);
  } while (millis() - t0 < timeout_ms);
  return false;
}

bool BQ27441::isSealed(bool &sealed) {
  uint16_t cs;
  if (!controlStatus(cs)) return false;
  sealed = (cs & CS_SS) != 0;
  return true;
}

bool BQ27441::unseal() {
  if (!control(UNSEAL_KEY) || !control(UNSEAL_KEY)) return false;
  delay(5);
  bool sealed = true;
  return isSealed(sealed) && !sealed;
}

bool BQ27441::seal() { return control(CTL_SEALED); }
bool BQ27441::softReset() { return control(CTL_SOFT_RESET); }
bool BQ27441::hardReset() {
  bool sealed = false;
  if (!isSealed(sealed)) return false;
  if (sealed && !unseal()) return false;
  bool ok = control(CTL_RESET);
  delay(500);
  // RESET ke baad gauge default (sealed) state me aata hai
  return ok;
}

// ------------------------------------------------------------------ config
bool BQ27441::waitFlag(uint16_t mask, bool wantSet, uint32_t timeout_ms) {
  uint32_t t0 = millis();
  do {
    uint16_t f;
    if (flags(f) && (((f & mask) != 0) == wantSet)) return true;
    delay(20);
  } while (millis() - t0 < timeout_ms);
  return false;
}

bool BQ27441::enterCfgUpdate() {
  if (!control(CTL_SET_CFGUPDATE)) return false;
  return waitFlag(FLAG_CFGUPMODE, true, 2000);
}

bool BQ27441::exitCfgUpdate() {
  if (!control(CTL_SOFT_RESET)) return false;
  return waitFlag(FLAG_CFGUPMODE, false, 2000);
}

bool BQ27441::selectBlock(uint8_t classId, uint8_t blockIdx) {
  if (!writeByte(EXT_BLOCK_CTRL, 0x00)) return false;  // enable block data memory access
  if (!writeByte(EXT_DATA_CLASS, classId)) return false;
  if (!writeByte(EXT_DATA_BLOCK, blockIdx)) return false;
  delay(5);
  return true;
}

uint8_t BQ27441::checksum(const uint8_t buf[32]) {
  uint8_t sum = 0;
  for (int i = 0; i < 32; i++) sum += buf[i];
  return uint8_t(0xFF - sum);
}

bool BQ27441::readBlock(uint8_t classId, uint8_t blockIdx, uint8_t buf[32]) {
  if (!selectBlock(classId, blockIdx)) return false;
  if (!readBytes(EXT_BLOCK_DATA, buf, 32)) return false;
  uint8_t ck;
  if (!readBytes(EXT_BLOCK_CKSUM, &ck, 1)) return false;
  return ck == checksum(buf);
}

bool BQ27441::writeBlock(uint8_t classId, uint8_t blockIdx, const uint8_t buf[32]) {
  if (!selectBlock(classId, blockIdx)) return false;
  if (!writeBytes(EXT_BLOCK_DATA, buf, 32)) return false;
  // checksum likhte hi gauge block ko commit karta hai
  if (!writeByte(EXT_BLOCK_CKSUM, checksum(buf))) return false;
  delay(10);
  // read-back verify
  uint8_t verify[32];
  if (!readBlock(classId, blockIdx, verify)) return false;
  return memcmp(buf, verify, 32) == 0;
}

bool BQ27441::needsConfig(const GaugeConfig &cfg, bool &needed) {
  uint16_t f, dc;
  if (!flags(f) || !readWord(EXT_DESIGN_CAP, dc)) return false;
  needed = (f & FLAG_ITPOR) || (dc != cfg.designCapacity_mAh);
  return true;
}

bool BQ27441::applyConfig(const GaugeConfig &cfg) {
  bool wasSealed = true;
  if (!isSealed(wasSealed)) return false;
  if (wasSealed && !unseal()) return false;

  bool ok = enterCfgUpdate();
  uint8_t blk[32];

  // ---- State subclass (82), block 0 ----
  //  off 10: Design Capacity (mAh)   off 12: Design Energy (mWh)
  //  off 16: Terminate Voltage (mV)  off 27: Taper Rate (0.1 h)
  if (ok) ok = readBlock(CLASS_STATE, 0, blk);
  if (ok) {
    putBe16(&blk[10], cfg.designCapacity_mAh);
    putBe16(&blk[12], cfg.designEnergy_mWh);
    putBe16(&blk[16], cfg.terminateVoltage_mV);
    putBe16(&blk[27], cfg.taperRate);
    ok = writeBlock(CLASS_STATE, 0, blk);
  }

  // ---- Discharge subclass (49): SOC1 / SOCF thresholds ----
  if (ok) ok = readBlock(CLASS_DISCHARGE, 0, blk);
  if (ok) {
    blk[0] = cfg.soc1Set_pct;
    blk[1] = cfg.soc1Clear_pct;
    blk[2] = cfg.socfSet_pct;
    blk[3] = cfg.socfClear_pct;
    ok = writeBlock(CLASS_DISCHARGE, 0, blk);
  }

  // ---- Registers subclass (64): OpConfig TEMPS bit ----
  if (ok) ok = readBlock(CLASS_REGISTERS, 0, blk);
  if (ok) {
    uint16_t op = be16(&blk[0]);
    uint16_t newOp = cfg.hostTemperature ? (op | OPCONFIG_TEMPS) : (op & ~OPCONFIG_TEMPS);
    if (newOp != op) {
      putBe16(&blk[0], newOp);
      ok = writeBlock(CLASS_REGISTERS, 0, blk);
    }
  }

  // config mode se hamesha bahar niklo, chahe error aaya ho
  bool exited = exitCfgUpdate();
  if (wasSealed) seal();
  return ok && exited;
}

// ------------------------------------------------------------------ runtime
bool BQ27441::read(GaugeData &d) {
  uint16_t v;
  bool ok = true;
  auto rd = [&](uint8_t cmd) -> uint16_t {
    uint16_t x = 0;
    if (!readWord(cmd, x)) ok = false;
    return x;
  };

  d.voltage_mV          = rd(CMD_VOLTAGE);
  d.avgCurrent_mA       = (int16_t)rd(CMD_AVG_CURRENT);
  d.standbyCurrent_mA   = (int16_t)rd(CMD_STBY_CURRENT);
  d.maxLoadCurrent_mA   = (int16_t)rd(CMD_MAX_LOAD_CURRENT);
  d.avgPower_mW         = (int16_t)rd(CMD_AVG_POWER);
  d.soc_pct             = (uint8_t)min<uint16_t>(rd(CMD_SOC), 100);
  d.socUnfiltered_pct   = (uint8_t)min<uint16_t>(rd(CMD_SOC_UNFL), 100);
  v                     = rd(CMD_SOH);
  d.soh_pct             = v & 0xFF;
  d.sohStatus           = v >> 8;
  d.remainingCap_mAh    = rd(CMD_REM_CAP);
  d.fullChargeCap_mAh   = rd(CMD_FULL_CHG_CAP);
  d.nominalAvailCap_mAh = rd(CMD_NOM_AVAIL_CAP);
  d.fullAvailCap_mAh    = rd(CMD_FULL_AVAIL_CAP);
  d.remCapUnfilt_mAh    = rd(CMD_REM_CAP_UNFL);
  d.fullCapUnfilt_mAh   = rd(CMD_FULL_CAP_UNFL);
  d.designCap_mAh       = rd(EXT_DESIGN_CAP);
  d.temperature_C       = kelvin10ToC(rd(CMD_TEMPERATURE));
  d.internalTemp_C      = kelvin10ToC(rd(CMD_INT_TEMPERATURE));
  d.flags               = rd(CMD_FLAGS);
  if (ok) ok = controlStatus(d.controlStatus);

  // sanity: 0 mV ya > 6 V matlab garbage read
  if (ok && (d.voltage_mV == 0 || d.voltage_mV > 6000)) ok = false;
  return ok;
}

bool BQ27441::writeTemperature(float celsius) {
  uint16_t k10 = (uint16_t)lroundf((celsius + 273.15f) * 10.0f);
  uint8_t b[2] = { uint8_t(k10 & 0xFF), uint8_t(k10 >> 8) };
  return writeBytes(CMD_TEMPERATURE, b, 2);
}

// ==========================================================================
//  BatteryStatus.h
// ==========================================================================
/*
 * BatteryStatus.h  -  App-level battery state (gauge data + derived values + alerts)
 */

enum class ChargeState : uint8_t { Unknown, Discharging, Idle, Charging, Full };

// SOH learning cycle guide (TI Impedance Track ko Qmax seekhne ke liye chahiye)
enum class LearnStep : uint8_t {
  NeedFullCharge = 0,   // 1. USB lagao, FULL tak charge
  RestAfterCharge,      // 2. USB laga rehne do, 2 ghante rest
  NeedDischarge,        // 3. USB nikalo, ~10 % tak use karo
  RestAfterDischarge,   // 4. device band karke 5 ghante rest
  Done                  //    gauge ne SOH "ready" bola
};

enum AlertBit : uint16_t {
  ALERT_GAUGE_COMM   = 1u << 0,   // I2C se gauge nahi mil raha
  ALERT_NO_BATTERY   = 1u << 1,   // BAT_DET flag clear
  ALERT_SOC_LOW      = 1u << 2,
  ALERT_SOC_CRITICAL = 1u << 3,
  ALERT_VOLT_LOW     = 1u << 4,   // < terminate voltage
  ALERT_VOLT_HIGH    = 1u << 5,   // > VOLT_HIGH_MV
  ALERT_TEMP_HIGH    = 1u << 6,
  ALERT_TEMP_LOW     = 1u << 7,
  ALERT_SOH_LOW      = 1u << 8,
  ALERT_GAUGE_NOT_INIT = 1u << 9, // INITCOMP abhi tak set nahi
};

struct BatteryStatus {
  GaugeData   g;
  bool        gaugeOnline     = false;
  ChargeState state           = ChargeState::Unknown;
  int32_t     tte_min         = -1;    // time to empty, -1 = N/A
  int32_t     ttf_min         = -1;    // time to full,  -1 = N/A
  float       remainingEnergy_Wh = 0;
  float       sohCalc_pct     = 0;     // FCC / DesignCap (fallback / cross-check)
  float       dischargedTotal_mAh = 0; // lifetime coulomb counter (NVS)
  float       cycles          = 0;     // equivalent full cycles
  uint16_t    alerts          = 0;
  LearnStep   learnStep       = LearnStep::NeedFullCharge;
  uint32_t    learnRest_min   = 0;     // current rest step me kitne minute ho gaye
  uint32_t    sampleCount     = 0;
  uint32_t    lastUpdate_ms   = 0;
};

const char *chargeStateStr(ChargeState s);
const char *sohStatusStr(uint8_t s);
const char *alertName(uint16_t bit);
const char *sohVerdict(uint8_t sohPct);          // EXCELLENT / GOOD / WEAK / REPLACE
const char *sohAdvice(uint8_t sohPct);           // short Hinglish advice
const char *tempVerdict(const BatteryStatus &s); // OK / HOT / COLD
const char *learnStepStr(LearnStep st);
bool        sohIsReliable(const BatteryStatus &s);

// Critical alerts -> OLED pe full-screen flash
constexpr uint16_t ALERT_CRITICAL_MASK = ALERT_SOC_CRITICAL | ALERT_TEMP_HIGH | ALERT_TEMP_LOW |
                                        ALERT_VOLT_HIGH | ALERT_NO_BATTERY | ALERT_GAUGE_COMM;
String      alertsToString(uint16_t alerts, const char *sep = ", ");
String      flagsToString(uint16_t flags);
String      formatMinutes(int32_t minutes);     // "2h05m" / "--"
String      statusToJson(const BatteryStatus &s);

// ==========================================================================
//  BatteryStatus.cpp
// ==========================================================================
const char *chargeStateStr(ChargeState s) {
  switch (s) {
    case ChargeState::Discharging: return "DISCHARGING";
    case ChargeState::Idle:        return "IDLE";
    case ChargeState::Charging:    return "CHARGING";
    case ChargeState::Full:        return "FULL";
    default:                       return "UNKNOWN";
  }
}

const char *sohStatusStr(uint8_t s) {
  switch (s) {
    case 1:  return "instant";
    case 2:  return "initial";
    case 3:  return "ready";
    default: return "learning";
  }
}

const char *alertName(uint16_t bit) {
  switch (bit) {
    case ALERT_GAUGE_COMM:     return "GAUGE_COMM_FAIL";
    case ALERT_NO_BATTERY:     return "NO_BATTERY";
    case ALERT_SOC_LOW:        return "SOC_LOW";
    case ALERT_SOC_CRITICAL:   return "SOC_CRITICAL";
    case ALERT_VOLT_LOW:       return "VOLT_LOW";
    case ALERT_VOLT_HIGH:      return "VOLT_HIGH";
    case ALERT_TEMP_HIGH:      return "TEMP_HIGH";
    case ALERT_TEMP_LOW:       return "TEMP_LOW";
    case ALERT_SOH_LOW:        return "SOH_LOW";
    case ALERT_GAUGE_NOT_INIT: return "GAUGE_INIT";
    default:                   return "?";
  }
}

const char *sohVerdict(uint8_t p) {
  if (p >= 90) return "EXCELLENT";
  if (p >= 80) return "GOOD";
  if (p >= 70) return "WEAK";
  return "REPLACE";
}

const char *sohAdvice(uint8_t p) {
  if (p >= 90) return "Battery nayi jaisi";
  if (p >= 80) return "Battery theek hai";
  if (p >= 70) return "Jaldi badalni padegi";
  return "Battery badlo!";
}

const char *tempVerdict(const BatteryStatus &s) {
  if (s.alerts & ALERT_TEMP_HIGH) return "HOT";
  if (s.alerts & ALERT_TEMP_LOW)  return "COLD";
  return "OK";
}

const char *learnStepStr(LearnStep st) {
  switch (st) {
    case LearnStep::NeedFullCharge:     return "1/4 Full charge karo";
    case LearnStep::RestAfterCharge:    return "2/4 Rest 2h (USB laga)";
    case LearnStep::NeedDischarge:      return "3/4 Discharge ~10%";
    case LearnStep::RestAfterDischarge: return "4/4 Band karo 5h rest";
    default:                            return "Done - SOH ready";
  }
}

// Gauge ka SOH tabhi bharosemand jab status initial(2)/ready(3) ho
bool sohIsReliable(const BatteryStatus &s) { return s.g.sohStatus >= 2 && s.g.soh_pct > 0; }

String alertsToString(uint16_t alerts, const char *sep) {
  if (!alerts) return "none";
  String out;
  for (uint8_t i = 0; i < 16; i++) {
    uint16_t bit = 1u << i;
    if (alerts & bit) {
      if (out.length()) out += sep;
      out += alertName(bit);
    }
  }
  return out;
}

String flagsToString(uint16_t f) {
  using namespace bq27441;
  String s;
  auto add = [&](uint16_t m, const char *n) { if (f & m) { if (s.length()) s += ' '; s += n; } };
  add(FLAG_OT, "OT");   add(FLAG_UT, "UT");     add(FLAG_FC, "FC");
  add(FLAG_CHG, "CHG"); add(FLAG_OCVTAKEN, "OCV"); add(FLAG_ITPOR, "ITPOR");
  add(FLAG_CFGUPMODE, "CFG"); add(FLAG_BAT_DET, "BAT_DET");
  add(FLAG_SOC1, "SOC1"); add(FLAG_SOCF, "SOCF"); add(FLAG_DSG, "DSG");
  return s.length() ? s : String("-");
}

String formatMinutes(int32_t m) {
  if (m < 0) return "--";
  if (m > 99 * 60) return ">99h";
  char b[12];
  snprintf(b, sizeof(b), "%ldh%02ldm", (long)(m / 60), (long)(m % 60));
  return b;
}

String statusToJson(const BatteryStatus &s) {
  const GaugeData &g = s.g;
  char buf[1024];
  snprintf(buf, sizeof(buf),
    "{\"online\":%s,\"state\":\"%s\",\"soc\":%u,\"soc_unfiltered\":%u,"
    "\"soh\":%u,\"soh_status\":\"%s\",\"soh_calc\":%.1f,\"soh_verdict\":\"%s\",\"learn_step\":\"%s\","
    "\"voltage_mv\":%u,\"current_ma\":%d,\"standby_current_ma\":%d,\"max_load_current_ma\":%d,"
    "\"power_mw\":%d,\"temp_c\":%.1f,\"internal_temp_c\":%.1f,"
    "\"remaining_mah\":%u,\"full_charge_mah\":%u,\"design_mah\":%u,"
    "\"nominal_avail_mah\":%u,\"full_avail_mah\":%u,"
    "\"energy_wh\":%.2f,\"tte_min\":%ld,\"ttf_min\":%ld,"
    "\"cycles\":%.2f,\"discharged_total_mah\":%.0f,"
    "\"flags\":\"0x%04X\",\"flags_text\":\"%s\",\"control_status\":\"0x%04X\","
    "\"alerts\":%u,\"alerts_text\":\"%s\",\"samples\":%lu,\"uptime_s\":%lu}",
    s.gaugeOnline ? "true" : "false", chargeStateStr(s.state), g.soc_pct, g.socUnfiltered_pct,
    g.soh_pct, sohStatusStr(g.sohStatus), s.sohCalc_pct,
    sohIsReliable(s) ? sohVerdict(g.soh_pct) : "LEARNING", learnStepStr(s.learnStep),
    g.voltage_mV, g.avgCurrent_mA, g.standbyCurrent_mA, g.maxLoadCurrent_mA,
    g.avgPower_mW, g.temperature_C, g.internalTemp_C,
    g.remainingCap_mAh, g.fullChargeCap_mAh, g.designCap_mAh,
    g.nominalAvailCap_mAh, g.fullAvailCap_mAh,
    s.remainingEnergy_Wh, (long)s.tte_min, (long)s.ttf_min,
    s.cycles, s.dischargedTotal_mAh,
    g.flags, flagsToString(g.flags).c_str(), g.controlStatus,
    s.alerts, alertsToString(s.alerts, ",").c_str(), (unsigned long)s.sampleCount,
    (unsigned long)(millis() / 1000));
  return String(buf);
}

// ==========================================================================
//  DisplayUI.h
// ==========================================================================
/*
 * DisplayUI.h  -  SSD1306 128x64 OLED (connector J6)
 *
 * 6 pages, auto-rotate (har page upar "n/6" likha hota hai):
 *   1/6 SOC      - battery me abhi kitna charge bacha (fuel meter)
 *   2/6 SOH      - battery ki sehat + verdict (EXCELLENT/GOOD/WEAK/REPLACE)
 *   3/6 TANK     - nayi capacity vs ab ki capacity vs bacha hua (3 bars)
 *   4/6 LIVE     - volt, current, power, temperature, cycles
 *   5/6 ADVICE   - abhi kya karna chahiye (charge karo / badlo / sab theek)
 *   6/6 LEARN    - SOH learning cycle ke 4 steps + network
 * Critical alert aaye to har 8 s me 2 s ke liye full-screen ulta (inverted) alert.
 */

class DisplayUI {
 public:
  bool begin(TwoWire &wire, uint8_t addr);
  void update(const BatteryStatus &s, const String &netInfo);
  void nextPage() { page_ = (page_ + 1) % kPages; pageT0_ = millis(); }
  bool ok() const { return ok_; }

 private:
  static constexpr uint8_t kPages = 6;
  bool     ok_       = false;
  uint8_t  page_     = 0;
  uint32_t pageT0_   = 0;
  uint32_t lastDraw_ = 0;

  void header(const char *title);
  void bar(int x, int y, int w, int h, float frac);
  void drawBattery(int x, int y, int w, int h, uint8_t pct, bool charging);

  void pageSoc(const BatteryStatus &s);
  void pageSoh(const BatteryStatus &s);
  void pageTank(const BatteryStatus &s);
  void pageLive(const BatteryStatus &s);
  void pageAdvice(const BatteryStatus &s);
  void pageLearn(const BatteryStatus &s, const String &netInfo);
  void pageAlert(const BatteryStatus &s);
  void pageNoGauge();
};

// ==========================================================================
//  DisplayUI.cpp
// ==========================================================================
// clkDuring 400 kHz (fast frame push), clkAfter = system I2C speed (gauge ke liye)
static Adafruit_SSD1306 oled(OLED_WIDTH, OLED_HEIGHT, &Wire, -1, 400000UL, I2C_FREQ_HZ);

// ================================================================ helpers
bool DisplayUI::begin(TwoWire &wire, uint8_t addr) {
  (void)wire;
  // periphBegin = false: Wire pehle se custom pins (SDA 23 / SCL 22) pe chalu hai
  ok_ = oled.begin(SSD1306_SWITCHCAPVCC, addr, true, false);
  if (!ok_) return false;
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(2);
  oled.setCursor(10, 8);
  oled.print(F("BATTERY"));
  oled.setCursor(10, 26);
  oled.print(F("MONITOR"));
  oled.setTextSize(1);
  oled.setCursor(10, 50);
  oled.print(F("SOC | SOH | TEMP"));
  oled.display();
  pageT0_ = millis();
  return true;
}

void DisplayUI::header(const char *title) {
  oled.fillRect(0, 0, OLED_WIDTH, 10, SSD1306_WHITE);
  oled.setTextSize(1);
  oled.setTextColor(SSD1306_BLACK);
  oled.setCursor(2, 1);
  oled.print(title);
  oled.setTextColor(SSD1306_WHITE);
}

void DisplayUI::bar(int x, int y, int w, int h, float frac) {
  frac = constrain(frac, 0.0f, 1.0f);
  oled.drawRect(x, y, w, h, SSD1306_WHITE);
  int fw = (int)((w - 4) * frac + 0.5f);
  if (fw > 0) oled.fillRect(x + 2, y + 2, fw, h - 4, SSD1306_WHITE);
}

void DisplayUI::drawBattery(int x, int y, int w, int h, uint8_t pct, bool charging) {
  oled.drawRect(x, y, w, h, SSD1306_WHITE);
  oled.fillRect(x + w, y + h / 4, 3, h / 2, SSD1306_WHITE);  // terminal nub
  int fillW = (int)((w - 4) * min<uint8_t>(pct, 100) / 100);
  oled.fillRect(x + 2, y + 2, fillW, h - 4, SSD1306_WHITE);
  if (charging) {  // lightning bolt (inverted over fill)
    int cx = x + w / 2, cy = y + h / 2;
    oled.fillTriangle(cx + 2, y + 2, cx - 5, cy + 1, cx, cy + 1, SSD1306_INVERSE);
    oled.fillTriangle(cx - 2, y + h - 3, cx + 5, cy - 1, cx, cy - 1, SSD1306_INVERSE);
  }
}

// ================================================================ pages
void DisplayUI::pageNoGauge() {
  header("! GAUGE ERROR");
  oled.setCursor(0, 14); oled.print(F("BQ27441 (0x55) jawab"));
  oled.setCursor(0, 24); oled.print(F("nahi de raha."));
  oled.setCursor(0, 38); oled.print(F("Check: battery lagi?"));
  oled.setCursor(0, 48); oled.print(F("SDA=IO23 SCL=IO22"));
}

// 1/6 SOC: battery me abhi kitna charge bacha
void DisplayUI::pageSoc(const BatteryStatus &s) {
  const GaugeData &g = s.g;
  header("1/6 SOC = CHARGE");

  drawBattery(0, 15, 40, 20, g.soc_pct, s.state == ChargeState::Charging);

  oled.setTextSize(3);
  oled.setCursor(50, 14);
  oled.printf("%u%%", g.soc_pct);

  oled.setTextSize(1);
  oled.setCursor(0, 40);
  oled.printf("Bacha: %u mAh", g.remainingCap_mAh);
  oled.setCursor(0, 48);
  if (s.state == ChargeState::Charging)         oled.printf("Full in : %s", formatMinutes(s.ttf_min).c_str());
  else if (s.state == ChargeState::Discharging) oled.printf("Khali in: %s", formatMinutes(s.tte_min).c_str());
  else                                          oled.printf("Rate: %+d mA", g.avgCurrent_mA);
  oled.setCursor(0, 56);
  oled.print(chargeStateStr(s.state));
  if (g.soc_pct <= SOC_LOW_PCT && s.state != ChargeState::Charging && (millis() / 500) % 2)
    oled.print(F("  CHARGE!"));
}

// 2/6 SOH: battery ki sehat
void DisplayUI::pageSoh(const BatteryStatus &s) {
  const GaugeData &g = s.g;
  header("2/6 SOH = SEHAT");

  if (sohIsReliable(s)) {
    oled.setTextSize(3);
    oled.setCursor(0, 14);
    oled.printf("%u%%", g.soh_pct);
    oled.setTextSize(1);
    oled.setCursor(74, 16);
    oled.print(sohVerdict(g.soh_pct));
    oled.setCursor(74, 27);
    oled.print(sohStatusStr(g.sohStatus));

    bar(0, 40, OLED_WIDTH, 9, g.soh_pct / 100.0f);
    int mark = (OLED_WIDTH - 4) * SOH_WARN_PCT / 100 + 2;     // 80 % replace line
    oled.drawFastVLine(mark, 38, 13, SSD1306_INVERSE);

    oled.setCursor(0, 55);
    oled.print(sohAdvice(g.soh_pct));
  } else {
    oled.setTextSize(2);
    oled.setCursor(0, 14);
    oled.print(F("SOH: --"));
    oled.setTextSize(1);
    oled.setCursor(0, 33);
    oled.print(F("Gauge seekh raha hai"));
    oled.setCursor(0, 43);
    oled.printf("Andaza: %.0f%% (FCC)", s.sohCalc_pct);
    oled.setCursor(0, 55);
    oled.print(learnStepStr(s.learnStep));
  }
}

// 3/6 TANK: nayi capacity vs ab vs bacha
void DisplayUI::pageTank(const BatteryStatus &s) {
  const GaugeData &g = s.g;
  header("3/6 CAPACITY (mAh)");
  float d = g.designCap_mAh ? (float)g.designCap_mAh : (float)BATTERY_DESIGN_CAPACITY_MAH;

  struct Row { const char *label; uint16_t v; };
  const Row rows[3] = {
    { "Nayi",  (uint16_t)d },
    { "Ab",    g.fullChargeCap_mAh },
    { "Bacha", g.remainingCap_mAh },
  };
  for (int i = 0; i < 3; i++) {
    int y = 14 + i * 13;
    oled.setCursor(0, y);
    oled.print(rows[i].label);
    bar(34, y, 58, 9, rows[i].v / d);
    oled.setCursor(97, y + 1);
    oled.print(rows[i].v);
  }
  oled.setCursor(0, 55);
  oled.printf("Tank size: %.0f%%", s.sohCalc_pct);
}

// 4/6 LIVE: raw measurements
void DisplayUI::pageLive(const BatteryStatus &s) {
  const GaugeData &g = s.g;
  header("4/6 LIVE DATA");
  oled.setCursor(0, 13); oled.printf("Volt : %.3f V", g.voltage_mV / 1000.0f);
  oled.setCursor(0, 23); oled.printf("Curr : %+d mA", g.avgCurrent_mA);
  oled.setCursor(0, 33); oled.printf("Power: %+d mW", g.avgPower_mW);
  oled.setCursor(0, 43); oled.printf("Temp : %.1f C  %s", g.temperature_C, tempVerdict(s));
  oled.setCursor(0, 53); oled.printf("Cycle: %.1f", s.cycles);
}

// 5/6 ADVICE: user ko kya karna hai
void DisplayUI::pageAdvice(const BatteryStatus &s) {
  header("5/6 KYA KARNA HAI");
  const char *msg[6];
  uint8_t n = 0;
  uint16_t a = s.alerts;
  bool chg = s.state == ChargeState::Charging;

  if (a & ALERT_NO_BATTERY)     msg[n++] = "Battery nahi lagi!";
  if (a & ALERT_SOC_CRITICAL)   msg[n++] = "!! TURANT CHARGE KARO";
  else if (a & ALERT_SOC_LOW)   msg[n++] = "Charge pe laga do";
  if (a & ALERT_TEMP_HIGH)      msg[n++] = chg ? "Garam! Charging roko" : "Garam! Load kam karo";
  if (a & ALERT_TEMP_LOW)       msg[n++] = "Thanda! Charge mat";
  if (a & ALERT_VOLT_HIGH)      msg[n++] = "Over-volt! Charger?";
  if (a & ALERT_VOLT_LOW)       msg[n++] = "Voltage bahut kam";
  if (a & ALERT_SOH_LOW)        msg[n++] = "SOH kam: Badlo!";
  if (a & ALERT_GAUGE_NOT_INIT) msg[n++] = "Gauge start ho raha";
  if (n < 5 && !sohIsReliable(s)) msg[n++] = "SOH seekh raha (pg 6)";
  if (n < 5 && s.state == ChargeState::Full) msg[n++] = "Full! USB hata sakte";

  bool problem = (a & ~ALERT_GAUGE_NOT_INIT) != 0;
  if (!problem) {
    oled.setTextSize(2);
    oled.setCursor(10, 14);
    oled.print(F("SAB THEEK"));
    oled.setTextSize(1);
    int y = 36;
    for (uint8_t i = 0; i < n && y <= 56; i++, y += 10) { oled.setCursor(0, y); oled.print(msg[i]); }
    if (n == 0) { oled.setCursor(0, 40); oled.print(F("Battery healthy :)")); }
    return;
  }
  for (uint8_t i = 0; i < n && i < 5; i++) {
    oled.setCursor(0, 13 + i * 10);
    oled.print(msg[i]);
  }
}

// 6/6 LEARN: SOH learning cycle guide
void DisplayUI::pageLearn(const BatteryStatus &s, const String &netInfo) {
  header("6/6 SOH LEARNING");
  static const char *names[4] = { "Full charge", "Rest 2h USB", "Discharge 10%", "Band 5h rest" };
  uint8_t cur = (uint8_t)s.learnStep;  // 0..3, 4 = Done
  for (uint8_t i = 0; i < 4; i++) {
    oled.setCursor(0, 13 + i * 10);
    const char *mark = (i < cur) ? "[x]" : (i == cur ? "[>]" : "[ ]");
    oled.printf("%s %s", mark, names[i]);
    if (i == cur && s.learnStep == LearnStep::RestAfterCharge)
      oled.printf(" %lum", (unsigned long)s.learnRest_min);
  }
  oled.setCursor(0, 55);
  if (s.learnStep == LearnStep::Done) oled.print(F("SOH READY!  "));
  oled.print(netInfo);
}

// Critical alert: full-screen inverted
void DisplayUI::pageAlert(const BatteryStatus &s) {
  oled.fillScreen(SSD1306_WHITE);
  oled.setTextColor(SSD1306_BLACK);
  oled.setTextSize(2);
  oled.setCursor(10, 4);
  oled.print(F("! ALERT !"));
  oled.setTextSize(1);
  uint16_t crit = s.alerts & ALERT_CRITICAL_MASK;
  int y = 26;
  for (uint8_t i = 0; i < 16 && y <= 46; i++) {
    uint16_t bit = 1u << i;
    if (crit & bit) { oled.setCursor(4, y); oled.print(alertName(bit)); y += 10; }
  }
  oled.setCursor(4, 56);
  oled.printf("SOC %u%%  %.1fC", s.g.soc_pct, s.g.temperature_C);
  oled.setTextColor(SSD1306_WHITE);
}

// ================================================================ main
void DisplayUI::update(const BatteryStatus &s, const String &netInfo) {
  if (!ok_) return;
  uint32_t now = millis();
  if (now - lastDraw_ < OLED_REFRESH_MS) return;
  lastDraw_ = now;
  if (now - pageT0_ >= OLED_PAGE_INTERVAL_MS) nextPage();

  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setTextColor(SSD1306_WHITE);

  bool showAlert = (s.alerts & ALERT_CRITICAL_MASK) && (now % OLED_ALERT_EVERY_MS) < OLED_ALERT_SHOW_MS;

  if (!s.gaugeOnline) {
    pageNoGauge();
  } else if (showAlert) {
    pageAlert(s);
  } else {
    switch (page_) {
      case 0: pageSoc(s); break;
      case 1: pageSoh(s); break;
      case 2: pageTank(s); break;
      case 3: pageLive(s); break;
      case 4: pageAdvice(s); break;
      default: pageLearn(s, netInfo); break;
    }
  }
  oled.display();
}

// ==========================================================================
//  WebDashboard.h
// ==========================================================================
/*
 * WebDashboard.h  -  WiFi + live web dashboard
 *   http://<ip>/       -> dashboard page (auto refresh 1 s)
 *   http://<ip>/api    -> JSON (sab values)
 * STA SSID config.h me diya ho to router se judta hai, warna khud ka AP banata hai.
 */

class WebDashboard {
 public:
  void   begin(const BatteryStatus *status);
  void   loop();
  String info() const { return info_; }   // OLED / serial ke liye "AP 192.168.4.1"
 private:
  const BatteryStatus *status_ = nullptr;
  String info_ = "WiFi off";
  bool   started_ = false;
};

// ==========================================================================
//  WebDashboard.cpp
// ==========================================================================
static WebServer server(80);
static const BatteryStatus *gStatus = nullptr;

static const char INDEX_HTML[] PROGMEM = R"HTML(<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Battery Monitor</title>
<style>
:root{--bg:#0f1419;--card:#1a2129;--fg:#e6edf3;--mut:#8b98a5;--ok:#3fb950;--warn:#d29922;--bad:#f85149;--acc:#58a6ff}
*{box-sizing:border-box}body{margin:0;font-family:system-ui,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--fg)}
header{padding:16px;display:flex;justify-content:space-between;align-items:center;border-bottom:1px solid #263039}
h1{font-size:18px;margin:0}#st{font-weight:600;padding:4px 10px;border-radius:12px;background:#263039}
main{padding:16px;display:grid;gap:12px;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));max-width:960px;margin:auto}
.c{background:var(--card);border-radius:10px;padding:14px}.l{color:var(--mut);font-size:12px;text-transform:uppercase;letter-spacing:.05em}
.v{font-size:26px;font-weight:700;margin-top:6px}.s{color:var(--mut);font-size:13px;margin-top:4px}
.big{grid-column:1/-1;display:flex;gap:24px;align-items:center}
.bar{flex:1;height:34px;background:#263039;border-radius:8px;overflow:hidden}#fill{height:100%;width:0;transition:width .6s,background .6s}
#socv{font-size:48px;font-weight:800;min-width:130px}
#al{grid-column:1/-1}.ok{color:var(--ok)}.warn{color:var(--warn)}.bad{color:var(--bad)}
code{color:var(--mut);font-size:12px}
</style></head><body>
<header><h1>&#128267; Battery Monitor</h1><span id="st">...</span></header>
<main>
<div class="c big"><div id="socv">--%</div><div class="bar"><div id="fill"></div></div></div>
<div class="c"><div class="l">State of Health</div><div class="v" id="soh">--</div><div class="s" id="sohs"></div></div>
<div class="c"><div class="l">Voltage</div><div class="v" id="v">--</div><div class="s">per cell</div></div>
<div class="c"><div class="l">Current</div><div class="v" id="i">--</div><div class="s" id="pw"></div></div>
<div class="c"><div class="l">Temperature</div><div class="v" id="t">--</div><div class="s" id="ti"></div></div>
<div class="c"><div class="l">Capacity</div><div class="v" id="cap">--</div><div class="s" id="capd"></div></div>
<div class="c"><div class="l">Energy left</div><div class="v" id="e">--</div><div class="s" id="tt"></div></div>
<div class="c"><div class="l">Cycles (est.)</div><div class="v" id="cy">--</div><div class="s" id="dis"></div></div>
<div class="c"><div class="l">Gauge flags</div><div class="v" style="font-size:15px" id="fl">--</div><div class="s" id="cs"></div></div>
<div class="c" id="al"><div class="l">Alerts</div><div class="v" style="font-size:18px" id="alt">--</div><code id="up"></code></div>
</main>
<script>
const $=id=>document.getElementById(id);
function hm(m){if(m<0)return'--';return Math.floor(m/60)+'h '+String(m%60).padStart(2,'0')+'m'}
async function tick(){
 try{
  const d=await (await fetch('/api')).json();
  $('st').textContent=d.online?d.state:'GAUGE OFFLINE';
  $('socv').textContent=d.soc+'%';
  const f=$('fill');f.style.width=d.soc+'%';
  f.style.background=d.soc<=5?'var(--bad)':d.soc<=20?'var(--warn)':'var(--ok)';
  $('soh').textContent=d.soh+'%';$('soh').className='v '+(d.soh<80?'bad':'ok');
  $('sohs').textContent=d.soh_status+' | calc '+d.soh_calc.toFixed(1)+'%';
  $('v').textContent=(d.voltage_mv/1000).toFixed(3)+' V';
  $('i').textContent=(d.current_ma>0?'+':'')+d.current_ma+' mA';
  $('pw').textContent=d.power_mw+' mW | max load '+d.max_load_current_ma+' mA';
  $('t').textContent=d.temp_c.toFixed(1)+' °C';$('ti').textContent='gauge die '+d.internal_temp_c.toFixed(1)+' °C';
  $('cap').textContent=d.remaining_mah+' mAh';$('capd').textContent='full '+d.full_charge_mah+' / design '+d.design_mah+' mAh';
  $('e').textContent=d.energy_wh.toFixed(2)+' Wh';
  $('tt').textContent=d.state=='CHARGING'?'full in '+hm(d.ttf_min):'empty in '+hm(d.tte_min);
  $('cy').textContent=d.cycles.toFixed(2);$('dis').textContent=d.discharged_total_mah+' mAh discharged total';
  $('fl').textContent=d.flags_text;$('cs').textContent='flags '+d.flags+' | ctrl '+d.control_status;
  $('alt').textContent=d.alerts?d.alerts_text.replace(/,/g,'  •  '):'All OK';
  $('alt').className='v '+(d.alerts?'bad':'ok');
  $('up').textContent='uptime '+d.uptime_s+' s | samples '+d.samples;
 }catch(e){$('st').textContent='disconnected'}
}
tick();setInterval(tick,1000);
</script></body></html>)HTML";

static void handleRoot() { server.send_P(200, "text/html", INDEX_HTML); }

static void handleApi() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", gStatus ? statusToJson(*gStatus) : String("{}"));
}

void WebDashboard::begin(const BatteryStatus *status) {
#if WIFI_ENABLE
  status_ = status;
  gStatus = status;
  bool sta = false;

  if (strlen(WIFI_STA_SSID) > 0) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_STA_SSID, WIFI_STA_PASS);
    Serial.printf("[WiFi] connecting to \"%s\"", WIFI_STA_SSID);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < WIFI_CONNECT_TIMEOUT_MS) {
      delay(300);
      Serial.print('.');
    }
    Serial.println();
    sta = WiFi.status() == WL_CONNECTED;
    if (sta) info_ = "IP " + WiFi.localIP().toString();
    else Serial.println(F("[WiFi] STA failed, starting AP"));
  }
  if (!sta) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(WIFI_AP_SSID, WIFI_AP_PASS);
    info_ = "AP " + WiFi.softAPIP().toString();
  }

  server.on("/", handleRoot);
  server.on("/api", handleApi);
  server.onNotFound([]() { server.send(404, "text/plain", "not found"); });
  server.begin();
  started_ = true;
  Serial.printf("[WiFi] dashboard: http://%s/\n",
                sta ? WiFi.localIP().toString().c_str() : WiFi.softAPIP().toString().c_str());
#else
  (void)status;
#endif
}

void WebDashboard::loop() {
  if (started_) server.handleClient();
}

// ==========================================================================
//  BatteryMonitor.ino
// ==========================================================================
/*
 * ===========================================================================
 *  BATTERY MONITOR FIRMWARE  -  board "BATTERY WITH DW01A"
 * ===========================================================================
 *  MCU      : ESP32-WROOM-32U
 *  Gauge    : TI BQ27441-G1 (I2C 0x55, 10 mOhm sense R12)  -> SOC, SOH, V, I,
 *             power, temperature, capacity
 *  Charger  : TI BQ24075 (Ichg ~790 mA, CHG/PGOOD only on LEDs)
 *  Protect  : DW01A + FS8205A
 *  Display  : SSD1306 128x64 OLED on J6 (I2C 0x3C)
 *
 *  Features
 *   - Gauge auto-config (Design Capacity / Energy / Terminate V / Taper)
 *     on every power-on-reset (ITPOR) - gauge RAM settings lost on battery removal
 *   - SOC %, SOH %, voltage, current, power, temperature, remaining / full
 *     capacity, time-to-empty, time-to-full, remaining energy (Wh)
 *   - Charging state: CHARGING / DISCHARGING / IDLE / FULL
 *   - Lifetime cycle counter (coulomb counted, saved in NVS flash)
 *   - Alerts: low/critical SOC, over/under voltage, over/under temperature,
 *     low SOH, gauge comm failure, no battery
 *   - GPOUT interrupt (IO27) -> instant update on every 1 % SOC change
 *   - I2C bus recovery if gauge stops responding
 *   - OLED 4-page UI, Serial monitor report + JSON, WiFi web dashboard + /api
 *
 *  Serial commands (115200, newline):
 *   h  help          s  status now      j  toggle JSON output
 *   c  force gauge re-config            i  gauge info (FW, DM code)
 *   x  reset cycle counter              n  next OLED page
 *   r  gauge soft reset                 l  restart SOH learning guide
 *
 *  OLED pages (auto-rotate 4 s):
 *   1 SOC (charge bacha)  2 SOH (sehat + verdict)  3 Capacity bars
 *   4 Live V/I/P/T        5 Advice (kya karna hai) 6 SOH learning steps
 *   + critical alert pe full-screen flash
 *
 *  Libraries: Adafruit SSD1306 + Adafruit GFX (Library Manager)
 *  Board    : "ESP32 Dev Module" (esp32 core 2.x or 3.x)
 * ===========================================================================
 */

// ---------------------------------------------------------------- globals
static BQ27441       gauge;
static BatteryStatus status;
static DisplayUI     ui;
static WebDashboard  web;
static Preferences   prefs;

static volatile bool gpoutEvent = false;
static bool     serialJson       = SERIAL_JSON_DEFAULT;
static uint32_t lastSample_ms    = 0;
static uint32_t lastPrint_ms     = 0;
static uint32_t lastIntegrate_ms = 0;
static float    lastSaved_mAh    = 0;
static uint8_t  commFails        = 0;

static const GaugeConfig kGaugeCfg = {
  .designCapacity_mAh  = BATTERY_DESIGN_CAPACITY_MAH,
  .designEnergy_mWh    = (uint16_t)((uint32_t)BATTERY_DESIGN_CAPACITY_MAH * BATTERY_NOMINAL_VOLTAGE_MV / 1000),
  .terminateVoltage_mV = BATTERY_TERMINATE_VOLTAGE_MV,
  .taperRate           = (uint16_t)((uint32_t)BATTERY_DESIGN_CAPACITY_MAH * 10 / CHARGER_TAPER_CURRENT_MA),
  .soc1Set_pct         = SOC_LOW_PCT,
  .soc1Clear_pct       = SOC_LOW_PCT + 5,
  .socfSet_pct         = SOC_CRITICAL_PCT,
  .socfClear_pct       = SOC_CRITICAL_PCT + 3,
  .hostTemperature     = (USE_EXTERNAL_NTC != 0),
};

// Explicit prototypes: Arduino IDE ke auto-prototypes custom types se pehle
// lag jaate hain aur "BatteryStatus was not declared" error dete hain.
static void updateAlerts(BatteryStatus &s);
static void setLearnStep(BatteryStatus &s, LearnStep st);
static void updateLearning(BatteryStatus &s, uint32_t now);

// ---------------------------------------------------------------- ISR
void IRAM_ATTR onGpout() { gpoutEvent = true; }

// ---------------------------------------------------------------- I2C helpers
static void i2cBusRecover() {
  // Agar koi slave SDA ko low pakad ke baitha hai to 9 clock pulses se chhudao
  Wire.end();
  pinMode(PIN_I2C_SDA, INPUT_PULLUP);
  pinMode(PIN_I2C_SCL, OUTPUT_OPEN_DRAIN);
  for (int i = 0; i < 9 && digitalRead(PIN_I2C_SDA) == LOW; i++) {
    digitalWrite(PIN_I2C_SCL, LOW);  delayMicroseconds(5);
    digitalWrite(PIN_I2C_SCL, HIGH); delayMicroseconds(5);
  }
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, I2C_FREQ_HZ);
  Wire.setTimeOut(50);
  Serial.println(F("[I2C] bus recovered / re-initialised"));
}

// ---------------------------------------------------------------- NTC
#if USE_EXTERNAL_NTC
static float readNtcCelsius() {
  uint32_t mv = 0;
  for (int i = 0; i < 8; i++) mv += analogReadMilliVolts(PIN_NTC);
  float v = mv / 8.0f;
  if (v <= 1 || v >= NTC_VREF_MV - 1) return NAN;      // open / short
  float r = NTC_SERIES_R_OHM * v / (NTC_VREF_MV - v);
  float invT = 1.0f / 298.15f + logf(r / NTC_R25_OHM) / NTC_BETA;
  return 1.0f / invT - 273.15f;
}
#endif

// ---------------------------------------------------------------- gauge setup
static bool gaugeSetup() {
  if (!gauge.begin(Wire)) {
    Serial.println(F("[GAUGE] BQ27441 not found at 0x55!"));
    return false;
  }
  uint16_t fw = 0, dm = 0;
  gauge.fwVersion(fw);
  gauge.dmCode(dm);
  Serial.printf("[GAUGE] BQ27441-G1 found  FW 0x%04X  DM 0x%04X\n", fw, dm);

  if (!gauge.waitInitComplete(3000))
    Serial.println(F("[GAUGE] warning: INITCOMP not set yet"));

  bool needed = false;
  if (!gauge.needsConfig(kGaugeCfg, needed)) {
    Serial.println(F("[GAUGE] could not read config state"));
    return true;
  }
  if (needed) {
    Serial.printf("[GAUGE] configuring: cap %u mAh, energy %u mWh, Vterm %u mV, taper %u\n",
                  kGaugeCfg.designCapacity_mAh, kGaugeCfg.designEnergy_mWh,
                  kGaugeCfg.terminateVoltage_mV, kGaugeCfg.taperRate);
    bool ok = gauge.applyConfig(kGaugeCfg);
    Serial.println(ok ? F("[GAUGE] config OK") : F("[GAUGE] config FAILED"));
  } else {
    Serial.println(F("[GAUGE] config already valid"));
  }
  return true;
}

// ---------------------------------------------------------------- core logic
static void updateAlerts(BatteryStatus &s) {
  const GaugeData &g = s.g;
  uint16_t prev = s.alerts;
  uint16_t a = 0;

  if (!(g.flags & bq27441::FLAG_BAT_DET))        a |= ALERT_NO_BATTERY;
  if (!(g.controlStatus & bq27441::CS_INITCOMP)) a |= ALERT_GAUGE_NOT_INIT;

  if (g.soc_pct <= SOC_CRITICAL_PCT)      a |= ALERT_SOC_CRITICAL;
  else if (g.soc_pct <= SOC_LOW_PCT)      a |= ALERT_SOC_LOW;

  if (g.voltage_mV < BATTERY_TERMINATE_VOLTAGE_MV) a |= ALERT_VOLT_LOW;
  if (g.voltage_mV > VOLT_HIGH_MV)                 a |= ALERT_VOLT_HIGH;

  bool charging = s.state == ChargeState::Charging;
  float tMax = charging ? TEMP_CHARGE_MAX_C : TEMP_DISCHARGE_MAX_C;
  float tMin = charging ? TEMP_CHARGE_MIN_C : TEMP_DISCHARGE_MIN_C;
  const float hyst = 2.0f;  // alert flicker rokne ke liye hysteresis
  float t = g.temperature_C;
  if (t > tMax || ((prev & ALERT_TEMP_HIGH) && t > tMax - hyst)) a |= ALERT_TEMP_HIGH;
  if (t < tMin || ((prev & ALERT_TEMP_LOW)  && t < tMin + hyst)) a |= ALERT_TEMP_LOW;
  if (g.flags & bq27441::FLAG_OT) a |= ALERT_TEMP_HIGH;
  if (g.flags & bq27441::FLAG_UT) a |= ALERT_TEMP_LOW;

  // SOH sirf tab judge karo jab gauge ne learning complete kar li ho
  if (g.sohStatus >= 2 && g.soh_pct > 0 && g.soh_pct < SOH_WARN_PCT) a |= ALERT_SOH_LOW;

  s.alerts = a;

  uint16_t newAlerts = a & ~prev;
  if (newAlerts) Serial.printf("[ALERT] %s\n", alertsToString(newAlerts).c_str());
  uint16_t cleared = prev & ~a & ~ALERT_GAUGE_COMM;
  if (cleared)   Serial.printf("[ALERT] cleared: %s\n", alertsToString(cleared).c_str());
}

// ---------------------------------------------------------------- SOH learning guide
// TI Impedance Track ko asli capacity (Qmax) seekhne ke liye chahiye:
//   full charge -> rest -> discharge -> rest. Ye tracker user ko OLED pe step batata hai.
// Step NVS me save hota hai, taaki step 4 (device band karke rest) ke baad bhi yaad rahe.
static void setLearnStep(BatteryStatus &s, LearnStep st) {
  if (s.learnStep == st) return;
  s.learnStep = st;
  s.learnRest_min = 0;
  prefs.putUChar("learn", (uint8_t)st);
  Serial.printf("[LEARN] %s\n", learnStepStr(st));
}

static void updateLearning(BatteryStatus &s, uint32_t now) {
  static uint32_t restStart_ms = 0;
  const GaugeData &g = s.g;

  if (g.sohStatus >= 3) { setLearnStep(s, LearnStep::Done); return; }
  if (s.learnStep == LearnStep::Done) setLearnStep(s, LearnStep::NeedFullCharge);  // gauge reset hua

  bool resting = (s.state == ChargeState::Idle || s.state == ChargeState::Full);

  switch (s.learnStep) {
    case LearnStep::NeedFullCharge:
      if (s.state == ChargeState::Full) { setLearnStep(s, LearnStep::RestAfterCharge); restStart_ms = now; }
      break;

    case LearnStep::RestAfterCharge:
      if (!resting) {
        restStart_ms = now;                                    // rest toota, timer dobara
        if (g.soc_pct < 95) setLearnStep(s, LearnStep::NeedFullCharge);
      } else if (now - restStart_ms >= LEARN_REST_AFTER_CHARGE_MIN * 60000UL) {
        setLearnStep(s, LearnStep::NeedDischarge);
      }
      s.learnRest_min = (now - restStart_ms) / 60000UL;
      break;

    case LearnStep::NeedDischarge:
      if (s.state == ChargeState::Charging) setLearnStep(s, LearnStep::NeedFullCharge);
      else if (g.soc_pct <= LEARN_DISCHARGE_TARGET_PCT ||
               g.voltage_mV <= BATTERY_TERMINATE_VOLTAGE_MV + 100)
        setLearnStep(s, LearnStep::RestAfterDischarge);
      break;

    case LearnStep::RestAfterDischarge:
      // Yahan ESP32 ko band karna hai (gauge battery se chalta rahega aur OCV le lega).
      // Dobara on karne pe gauge SOH status update karta hai -> upar Done check.
      // Agar bina SOH ready hue charging shuru hui to cycle dobara.
      if (s.state == ChargeState::Charging && g.sohStatus < 2) setLearnStep(s, LearnStep::NeedFullCharge);
      break;

    default: break;
  }
}

static void sampleBattery(uint32_t now) {
#if USE_EXTERNAL_NTC
  float tc = readNtcCelsius();
  if (!isnan(tc)) gauge.writeTemperature(tc);
#endif

  GaugeData g;
  if (!gauge.read(g)) {
    if (++commFails >= 3) {
      status.gaugeOnline = false;
      status.alerts |= ALERT_GAUGE_COMM;
      if (commFails == 3 || commFails % 10 == 0) {
        Serial.println(F("[GAUGE] read failed - recovering I2C"));
        i2cBusRecover();
        if (gauge.probe()) gaugeSetup();
      }
    }
    return;
  }
  if (!status.gaugeOnline && commFails >= 3) Serial.println(F("[GAUGE] back online"));
  commFails = 0;
  status.gaugeOnline = true;
  status.alerts &= ~ALERT_GAUGE_COMM;

#if SENSE_CURRENT_INVERT
  g.avgCurrent_mA     = -g.avgCurrent_mA;
  g.standbyCurrent_mA = -g.standbyCurrent_mA;
  g.maxLoadCurrent_mA = -g.maxLoadCurrent_mA;
  g.avgPower_mW       = -g.avgPower_mW;
#endif

  // Gauge ne POR detect kiya (battery dobara lagi) -> config dobara likho
  // (rate-limited: max ek baar per minute)
  static uint32_t lastCfgAttempt_ms = 0;
  if ((g.flags & bq27441::FLAG_ITPOR) &&
      (lastCfgAttempt_ms == 0 || now - lastCfgAttempt_ms > 60000UL)) {
    lastCfgAttempt_ms = now;
    Serial.println(F("[GAUGE] ITPOR detected - re-applying config"));
    gauge.applyConfig(kGaugeCfg);
  }

  status.g = g;
  status.sampleCount++;
  status.lastUpdate_ms = now;

  // ---------- charge state ----------
  int16_t I = g.avgCurrent_mA;
  if ((g.flags & bq27441::FLAG_FC) && I > -CURRENT_IDLE_BAND_MA) status.state = ChargeState::Full;
  else if (I >  CURRENT_IDLE_BAND_MA)                           status.state = ChargeState::Charging;
  else if (I < -CURRENT_IDLE_BAND_MA)                           status.state = ChargeState::Discharging;
  else                                                          status.state = ChargeState::Idle;

  // ---------- time to empty / full ----------
  status.tte_min = (status.state == ChargeState::Discharging)
                     ? (int32_t)((uint32_t)g.remainingCap_mAh * 60UL / (uint32_t)(-I)) : -1;
  if (status.state == ChargeState::Charging && g.fullChargeCap_mAh > g.remainingCap_mAh)
    status.ttf_min = (int32_t)((uint32_t)(g.fullChargeCap_mAh - g.remainingCap_mAh) * 60UL / (uint32_t)I);
  else
    status.ttf_min = (status.state == ChargeState::Full) ? 0 : -1;

  // ---------- energy & SOH cross-check ----------
  status.remainingEnergy_Wh = g.remainingCap_mAh * (BATTERY_NOMINAL_VOLTAGE_MV / 1000.0f) / 1000.0f;
  status.sohCalc_pct = g.designCap_mAh
                         ? min(100.0f, 100.0f * g.fullChargeCap_mAh / g.designCap_mAh) : 0;

  // ---------- lifetime coulomb counter / cycle estimate ----------
  if (lastIntegrate_ms != 0 && I < 0) {
    float dt_h = (now - lastIntegrate_ms) / 3600000.0f;
    status.dischargedTotal_mAh += (-I) * dt_h;
  }
  lastIntegrate_ms = now;
  status.cycles = status.dischargedTotal_mAh / BATTERY_DESIGN_CAPACITY_MAH;
  if (status.dischargedTotal_mAh - lastSaved_mAh >= NVS_SAVE_STEP_MAH) {
    prefs.putFloat("dsg_mah", status.dischargedTotal_mAh);
    lastSaved_mAh = status.dischargedTotal_mAh;
  }

  updateAlerts(status);
  updateLearning(status, now);
}

// ---------------------------------------------------------------- serial
static void printStatus() {
  if (serialJson) {
    Serial.println(statusToJson(status));
    return;
  }
  const GaugeData &g = status.g;
  uint32_t up = millis() / 1000;
  Serial.printf("\n======== BATTERY MONITOR ========  up %02lu:%02lu:%02lu\n",
                (unsigned long)(up / 3600), (unsigned long)(up / 60 % 60), (unsigned long)(up % 60));
  if (!status.gaugeOnline) {
    Serial.println(F("  GAUGE OFFLINE (BQ27441 not responding)"));
    return;
  }
  Serial.printf("  State     : %s\n", chargeStateStr(status.state));
  Serial.printf("  SOC       : %u %%   (unfiltered %u %%)\n", g.soc_pct, g.socUnfiltered_pct);
  if (sohIsReliable(status))
    Serial.printf("  SOH       : %u %%   %s - %s   [%s]\n", g.soh_pct, sohVerdict(g.soh_pct),
                  sohAdvice(g.soh_pct), sohStatusStr(g.sohStatus));
  else
    Serial.printf("  SOH       : learning...  (andaza FCC/Design = %.1f %%)\n", status.sohCalc_pct);
  Serial.printf("  Learning  : %s\n", learnStepStr(status.learnStep));
  Serial.printf("  Voltage   : %.3f V\n", g.voltage_mV / 1000.0f);
  Serial.printf("  Current   : %+d mA  (standby %d, max load %d)\n", g.avgCurrent_mA, g.standbyCurrent_mA, g.maxLoadCurrent_mA);
  Serial.printf("  Power     : %+d mW\n", g.avgPower_mW);
  Serial.printf("  Temp      : %.1f C  %s   (gauge die %.1f C)\n", g.temperature_C, tempVerdict(status), g.internalTemp_C);
  Serial.printf("  Capacity  : %u / %u mAh   (design %u)\n", g.remainingCap_mAh, g.fullChargeCap_mAh, g.designCap_mAh);
  Serial.printf("  Available : nominal %u / full %u mAh\n", g.nominalAvailCap_mAh, g.fullAvailCap_mAh);
  Serial.printf("  Energy    : %.2f Wh\n", status.remainingEnergy_Wh);
  if (status.state == ChargeState::Charging) Serial.printf("  Full in   : %s\n", formatMinutes(status.ttf_min).c_str());
  else                                       Serial.printf("  Empty in  : %s\n", formatMinutes(status.tte_min).c_str());
  Serial.printf("  Cycles    : %.2f   (%.0f mAh discharged lifetime)\n", status.cycles, status.dischargedTotal_mAh);
  Serial.printf("  Flags     : 0x%04X [%s]   Ctrl 0x%04X\n", g.flags, flagsToString(g.flags).c_str(), g.controlStatus);
  Serial.printf("  Alerts    : %s\n", alertsToString(status.alerts).c_str());
  Serial.printf("  Network   : %s   I2C errors %lu\n", web.info().c_str(), (unsigned long)gauge.errorCount());
}

static void printHelp() {
  Serial.println(F("\nCommands: h=help  s=status  j=toggle JSON  c=force gauge config"));
  Serial.println(F("          i=gauge info  x=reset cycle counter  n=next OLED page  r=gauge soft reset"));
  Serial.println(F("          l=restart SOH learning guide"));
}

static void handleSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    switch (c) {
      case 'h': case '?': printHelp(); break;
      case 's': printStatus(); break;
      case 'j': serialJson = !serialJson; Serial.printf("JSON output %s\n", serialJson ? "ON" : "OFF"); break;
      case 'c':
        Serial.println(F("[GAUGE] forcing config..."));
        Serial.println(gauge.applyConfig(kGaugeCfg) ? F("[GAUGE] config OK") : F("[GAUGE] config FAILED"));
        break;
      case 'i': {
        uint16_t t = 0, fw = 0, dm = 0, cs = 0;
        gauge.deviceType(t); gauge.fwVersion(fw); gauge.dmCode(dm); gauge.controlStatus(cs);
        Serial.printf("Device 0x%04X  FW 0x%04X  DM 0x%04X  CtrlStatus 0x%04X  I2C errors %lu\n",
                      t, fw, dm, cs, (unsigned long)gauge.errorCount());
        break;
      }
      case 'x':
        status.dischargedTotal_mAh = 0; lastSaved_mAh = 0;
        prefs.putFloat("dsg_mah", 0);
        Serial.println(F("Cycle counter reset"));
        break;
      case 'n': ui.nextPage(); break;
      case 'l':
        setLearnStep(status, LearnStep::NeedFullCharge);
        Serial.println(F("Learning guide restarted"));
        break;
      case 'r': Serial.println(gauge.softReset() ? F("Soft reset sent") : F("Soft reset failed")); break;
      default: break;
    }
  }
}

// ---------------------------------------------------------------- setup/loop
void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(200);
  Serial.println(F("\n\n=== Battery Monitor (BQ27441 + ESP32) booting ==="));

  prefs.begin("batmon", false);
  status.dischargedTotal_mAh = prefs.getFloat("dsg_mah", 0);
  lastSaved_mAh = status.dischargedTotal_mAh;
  status.learnStep = (LearnStep)min<uint8_t>(prefs.getUChar("learn", 0), (uint8_t)LearnStep::Done);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, I2C_FREQ_HZ);
  Wire.setTimeOut(50);

#if USE_EXTERNAL_NTC
  analogSetPinAttenuation(PIN_NTC, ADC_11db);
#endif

#if OLED_ENABLE
  if (!ui.begin(Wire, OLED_I2C_ADDR)) Serial.println(F("[OLED] not found (continuing without display)"));
#endif

  status.gaugeOnline = gaugeSetup();

  // GPOUT: open-drain, R15 10k pull-up on board, SOC_INT active-low pulse
  pinMode(PIN_GPOUT, INPUT);
  attachInterrupt(digitalPinToInterrupt(PIN_GPOUT), onGpout, FALLING);

#if WIFI_ENABLE
  web.begin(&status);
#endif

  sampleBattery(millis());
  printStatus();
  printHelp();
}

void loop() {
  uint32_t now = millis();

  handleSerial();

  if (gpoutEvent || now - lastSample_ms >= SAMPLE_PERIOD_MS) {
    if (gpoutEvent) { gpoutEvent = false; }
    lastSample_ms = now;
    sampleBattery(now);
  }

  if (now - lastPrint_ms >= SERIAL_PRINT_PERIOD_MS) {
    lastPrint_ms = now;
    printStatus();
  }

#if OLED_ENABLE
  ui.update(status, web.info());
#endif

#if WIFI_ENABLE
  web.loop();
#endif

  delay(2);  // watchdog / WiFi stack ko saans lene do
}
