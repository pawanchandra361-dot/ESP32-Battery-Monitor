#include "DisplayUI.h"
#include "config.h"
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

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
