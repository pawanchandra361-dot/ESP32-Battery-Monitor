/*
 * BatteryStatus.h  -  App-level battery state (gauge data + derived values + alerts)
 */
#pragma once
#include <Arduino.h>
#include "BQ27441.h"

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
