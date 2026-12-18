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
#pragma once
#include <Arduino.h>
#include <Wire.h>
#include "BatteryStatus.h"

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
