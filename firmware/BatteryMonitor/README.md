# Battery Monitor Firmware — board "BATTERY WITH DW01A"

ESP32-WROOM-32U + TI BQ27441-G1 fuel gauge ke liye complete firmware.
Ye **SOC %, SOH %, voltage, current, power, temperature, remaining/full capacity,
time-to-empty, time-to-full, energy (Wh), cycle count aur alerts** dikhata hai:
OLED pe, Serial Monitor pe, aur WiFi web dashboard pe.

## 1. Hardware map (aapke KiCad PCB se nikala gaya)

| Signal  | ESP32 pin | Kahan judta hai |
|---------|-----------|-----------------|
| I2C_SDA | IO23      | BQ27441 (0x55), OLED J6, header J3 |
| I2C_SCL | IO22      | BQ27441, OLED J6, header J3 |
| GPOUT   | IO27      | BQ27441 GPOUT (R15 10k pull-up) → SOC change interrupt |
| TX / RX | IO1 / IO3 | CP2102 header J2 (programming) |
| BOOT/EN | IO0 / EN  | J2 auto-reset |

- **BQ24075 charger**: ISET 1.13 k → ~790 mA charge, ~79 mA termination. CHG → red LED D4, PGOOD → blue LED D5 (ye ESP32 tak nahi jaate).
- **Sense resistor R12 = 10 mΩ** → BQ27441 ka default calibration isi ke liye hai.
  ⚠️ **Rev A PCB pe R12 battery current path me nahi tha** (charger BAT seedha cell+ pe tha), isliye Rev A board pe current / SOC / SOH sahi nahi aate. **Rev B** me R12 cell+ aur charger BAT (`VSYS_BAT`) ke beech series me hai — TI datasheet ke hisaab se high-side: SRP → cell side, SRN → system side. Details: repo ka main `README.md`.
- **Rev B charger defaults:** JP4 bridged → EN1 = LOW, JP5 bridged → EN2 = HIGH → input current ILIM resistor se (~1.3 A). Rev A me EN pins kabhi HIGH nahi ho sakte the → charger 100 mA (USB100) mode me atka rehta.
- **DW01A + FS8205A** = over-charge / over-discharge / short protection (hardware, firmware ki zaroorat nahi).

## 2. Files

| File | Kaam |
|------|------|
| `BatteryMonitor.ino` | main: setup, loop, SOC/SOH logic, alerts, cycle counter, serial |
| `config.h` | **sirf ye file edit karo** — capacity, pins, thresholds, WiFi |
| `BQ27441.h/.cpp` | fuel gauge driver (koi external library nahi), config/unseal/checksum sab |
| `BatteryStatus.h/.cpp` | data struct, alert names, JSON |
| `DisplayUI.h/.cpp` | SSD1306 OLED, 4 pages auto-rotate |
| `WebDashboard.h/.cpp` | WiFi + live web page + `/api` JSON |

## 3. Upload kaise karein

1. Arduino IDE → Board: **ESP32 Dev Module** (esp32 core 2.x ya 3.x).
2. Library Manager se: **Adafruit SSD1306** aur **Adafruit GFX**.
3. `config.h` me **`BATTERY_DESIGN_CAPACITY_MAH`** apne cell ka daalo (sabse important!).
4. CP2102 ko J2 pe lagao, upload karo, Serial Monitor 115200.
5. WiFi: phone se `BatteryMonitor` hotspot (password `battery123`) join karo → browser me `http://192.168.4.1/`.
   Router pe chahiye to `WIFI_STA_SSID / WIFI_STA_PASS` bhar do, IP serial pe print hoga.

## 4. Kya-kya milta hai

| Value | Source |
|-------|--------|
| SOC % | BQ27441 `StateOfCharge()` (Impedance Track, filtered) + unfiltered |
| SOH % | BQ27441 `StateOfHealth()` + status (learning/instant/initial/ready); cross-check = FCC / Design |
| Voltage / Current / Power | gauge, mV / mA / mW (+ = charging, − = discharging) |
| Temperature | gauge temperature (default internal sensor) + die temperature |
| Capacity | remaining, full-charge, nominal/full available, design |
| Time to empty / full | firmware calculation from remaining capacity ÷ average current |
| Cycles | lifetime discharged mAh ÷ design capacity, ESP32 flash (NVS) me save |
| State | CHARGING / DISCHARGING / IDLE / FULL (FC flag) |
| Alerts | SOC low/critical, V low/high, temp high/low (charge vs discharge window), SOH low, no battery, gauge comm fail |

### OLED screen (6 pages, har 4 sec me badalta hai)

| Page | Kya dikhata hai |
|------|-----------------|
| **1/6 SOC = CHARGE** | battery icon + bada %, kitne mAh bache, "Khali in" / "Full in", state |
| **2/6 SOH = SEHAT** | SOH %, verdict (EXCELLENT ≥90 / GOOD ≥80 / WEAK ≥70 / REPLACE), health bar with 80 % line, advice. Learning chal rahi ho to "SOH: --" + andaza |
| **3/6 CAPACITY** | 3 bars: Nayi (design) vs Ab (full charge cap) vs Bacha (remaining) |
| **4/6 LIVE DATA** | Volt, Current, Power, Temp (OK/HOT/COLD), Cycles |
| **5/6 KYA KARNA HAI** | "Charge pe laga do", "Battery badlo", "Garam!" ... ya "SAB THEEK" |
| **6/6 SOH LEARNING** | 4 steps `[x] [>] [ ]` + rest timer + WiFi IP |

Critical alert (SOC critical, temp, over-voltage, no battery, gauge fail) pe har 8 sec me 2 sec ke liye poori screen ulti (white) hokar alert dikhati hai.

Serial commands: `l` learning guide restart, `h` help, `s` status, `j` JSON on/off, `c` force config, `i` gauge info, `x` cycle reset, `n` OLED page, `r` gauge soft reset.

## 5. Calibration / accuracy (zaroor padho)

- **SOH turant accurate nahi hota.** BQ27441 ko ek *learning cycle* chahiye:
  1. Full charge karo jab tak FC flag / "FULL" na aaye, 2 ghante rest.
  2. Load lagake ~`BATTERY_TERMINATE_VOLTAGE_MV` tak discharge karo (C/5 ke aas-paas).
  3. 5 ghante rest. Iske baad Qmax update hota hai aur SOH status "ready" ho jaata hai.
- **Current ka sign check karo**: USB lagao → current `+` aana chahiye. Agar `−` aaye to `SENSE_CURRENT_INVERT 1` karo.
- Battery nikaal ke dobara lagane pe gauge ki RAM settings reset hoti hain — firmware ITPOR flag dekh ke apne aap re-configure kar deta hai.

## 6. Senior review: hardware notes (next PCB revision ke liye)

1. **Charger ka TS pin fixed 10 k (R26) pe hai** → BQ24075 kisi bhi temperature pe charge karega. Safety ke liye cell pe 10 k NTC lagao aur TS pe route karo.
2. **Cell pe koi NTC nahi** → firmware gauge ka die-temperature dikhata hai (PCB temp ≈ cell temp agar paas ho). Better: NTC IO34 pe lagao aur `USE_EXTERNAL_NTC 1` karo — driver gauge ko host temperature bhej dega.
3. **CHG / PGOOD ESP32 se connected nahi.** IO34/IO35 (input-only, free) pe route karo to firmware "USB connected / charging" seedha padh sake.
4. **SPX3819 LDO dropout**: battery ~3.55 V ke neeche 3.3 V rail girne lagti hai, isliye Terminate Voltage 3300 mV rakha hai (0 % pe ESP32 abhi bhi chalu rahe).
5. **WiFi ~80–120 mA khata hai.** Battery life chahiye to `WIFI_ENABLE 0` karo, ya deep-sleep add karo (GPOUT = IO27 RTC pin hai, wake-up source ban sakta hai).
