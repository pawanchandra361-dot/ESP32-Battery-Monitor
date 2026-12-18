#include "BQ27441.h"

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
