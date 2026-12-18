/*
 * BQ27441.h  -  TI BQ27441-G1 fuel gauge driver (no external library needed)
 *
 * Reference: TI SLUUAC9 (bq27441-G1 Technical Reference Manual)
 * I2C address 0x55, Impedance Track algorithm.
 * Data memory RAM me hoti hai -> battery hatane / POR pe reset ho jati hai,
 * isliye har boot pe ITPOR flag check karke config dobara likhte hain.
 */
#pragma once
#include <Arduino.h>
#include <Wire.h>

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
