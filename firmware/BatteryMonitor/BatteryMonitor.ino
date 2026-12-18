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
#include <Arduino.h>
#include <Wire.h>
#include <Preferences.h>
#include "config.h"
#include "BQ27441.h"
#include "BatteryStatus.h"
#include "DisplayUI.h"
#include "WebDashboard.h"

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
