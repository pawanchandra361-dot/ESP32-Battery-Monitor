#include "BatteryStatus.h"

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
