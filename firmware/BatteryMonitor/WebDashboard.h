/*
 * WebDashboard.h  -  WiFi + live web dashboard
 *   http://<ip>/       -> dashboard page (auto refresh 1 s)
 *   http://<ip>/api    -> JSON (sab values)
 * STA SSID config.h me diya ho to router se judta hai, warna khud ka AP banata hai.
 */
#pragma once
#include <Arduino.h>
#include "BatteryStatus.h"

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
