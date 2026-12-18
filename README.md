# ESP32 Battery Monitor — 1S Li-ion Charger, Protection & Fuel Gauge (Rev A)

> **Status: Rev A — built, did not work as intended. Kept public as an honest design log.**
> The charger and protection sections are wired correctly, but the fuel-gauge current-sense path
> was connected wrong, so SOC / SOH / current could not be read. The root cause, the evidence and
> the Rev B fixes are documented below in [Rev A lessons learned](#rev-a-lessons-learned).

A single-cell (1S) Li-ion board that charges from USB-C, protects the cell, and reports
**State of Charge (SOC), State of Health (SOH), voltage, current, power and temperature**
over I²C to an ESP32, which shows them on an OLED, a serial console and a Wi-Fi dashboard.

![3D view](docs/images/battery_3d_top.png)

| | |
|---|---|
| Board | 50.8 × 49.5 mm, 2-layer FR-4 |
| Cell | 1S Li-ion / Li-Po, XT30 connector (BT1) |
| Input | USB-C (5 V), CC pull-downs 5.1 kΩ |
| Charge current | ≈ 790 mA (ISET 1.13 kΩ), input limit ≈ 1.3 A (ILIM 1.18 kΩ) |
| MCU | ESP32-WROOM-32U (u.FL antenna) |
| Tools | KiCad 9/10, Arduino-ESP32 core 3.x |

---

## Block diagram

```mermaid
flowchart LR
    USB[USB-C J1<br/>VBUS] --> D1[Schottky D1] --> CHG[BQ24075<br/>charger + power-path]
    CHG -- BAT --> CELL[(1S Li-ion<br/>BT1)]
    CELL -- BAT− --> PROT[DW01A + FS8205A<br/>protection]
    PROT --> GND[System GND / PACK−]
    CHG -- OUT --> LDO[SPX3819 3.3 V LDO] -- JP1 --> V33[+3V3]
    V33 --> ESP[ESP32-WROOM-32U]
    GAUGE[BQ27441-G1<br/>fuel gauge 0x55] -- I²C SDA IO23 / SCL IO22 --> ESP
    GAUGE -- GPOUT → IO27 --> ESP
    ESP -- I²C --> OLED[SSD1306 OLED J6]
    CELL -. BAT / SRP / SRN .- GAUGE
```

## Main parts

| Ref | Part | Function |
|---|---|---|
| U2 | TI **BQ24075** (VQFN-16) | USB Li-ion charger with power-path (OUT), CHG → red LED, PGOOD → blue LED |
| U3 + U4 | **DW01A** + **FS8205A** dual N-MOSFET | Over-charge, over-discharge, over-current, short protection on BAT− |
| U6 | TI **BQ27441-G1** | Impedance Track fuel gauge: SOC, SOH, FCC, voltage, current, temperature |
| R12 | 10 mΩ 1206 | Coulomb-counter sense resistor (see Rev A fault) |
| U5 | SPX3819-3.3 | 3.3 V LDO for ESP32 / OLED / pull-ups |
| U8 | ESP32-WROOM-32U | Reads the gauge, drives OLED and Wi-Fi |
| J2 | 1×6 header | CP2102 programming (TX/RX/DTR/RTS/3V3/GND) |
| J3, J6 | JST-EH 4-pin | I²C expansion / OLED |

Full BOM: [`docs/BatteryMonitor_BOM.csv`](docs/BatteryMonitor_BOM.csv) · Schematic: [`docs/BatteryMonitor_schematic.pdf`](docs/BatteryMonitor_schematic.pdf)

## ESP32 pin map

| Signal | ESP32 | Notes |
|---|---|---|
| I2C_SDA | IO23 | BQ27441, J3, J6 — 5.1 kΩ pull-up (R19) |
| I2C_SCL | IO22 | BQ27441, J3, J6 — 5.1 kΩ pull-up (R18) |
| GPOUT | IO27 | BQ27441 SOC-change interrupt, 10 kΩ pull-up (R15) |
| TX / RX | IO1 / IO3 | J2 programming header |
| BOOT / EN | IO0 / EN | J2 auto-reset |

---

## Rev A lessons learned

The board was assembled and powered, but **no usable SOC, SOH or current readings were obtained.**
A netlist review (KiCad → `sch export netlist`) shows why.

### 🔴 Fault 1 — the sense resistor is not in the current path

| Net | Connected to |
|---|---|
| `BATTERY +` | BT1+, charger BAT, gauge BAT, **gauge SRP**, **R12 pin 2**, DW01A VCC (via R14) |
| `Net-(U6-SRN)` | **R12 pin 1, gauge SRN — nothing else** |
| `BATT_NEG_RAW` | BT1−, DW01A GND, FS8205A S1 |

R12 hangs off `BATTERY +` with its other end going only to SRN. No battery current flows through it,
so the coulomb counter always sees ~0 A. Without current integration the gauge can neither track
SOC properly nor learn full-charge capacity (FCC), so SOH never becomes valid.

### 🔴 Fault 2 — high-side connection on a low-side gauge

The BQ27441-G1 measures current on the **low side**: SRP goes to the cell's negative (BAT−) side
and SRN to the pack/system ground side, with the sense resistor between them. Here SRP sits on
`BATTERY +` (~3.0–4.2 V above the gauge's VSS). That is far outside the SRP/SRN input range and,
going by the datasheet's absolute-maximum ratings, may have damaged U6, which would also explain
the gauge not answering reliably on I²C. *(Check the exact limit in the TI datasheet for your
revision.)*

### 🟡 Other findings

| # | Item | Risk | Rev B action |
|---|---|---|---|
| 3 | **JP1** (LDO OUT → +3V3) is a normally-open solder jumper | No 3.3 V anywhere until bridged | Replace with 0 Ω or close by default |
| 4 | **JP4 / JP5** pin A not connected; EN1/EN2 of BQ24075 only reach GND when bridged | Floating EN pins → undefined input-current mode | Default to a defined state with resistors |
| 5 | **J6 OLED pin order** is SDA, SCL, 3V3, GND | Most SSD1306 modules are GND, VCC, SCL, SDA → reversed supply | Match the module, mark pin 1 on silk |
| 6 | BQ24075 **TS** tied to a fixed 10 kΩ (R26), no cell NTC | Charges at any temperature | Add 10 kΩ NTC at the cell to TS (and gauge) |
| 7 | CHG / PGOOD only drive LEDs | Firmware cannot see charge state | Route to IO34 / IO35 |
| 8 | SPX3819 dropout | 3.3 V rail sags below ~3.55 V cell | Terminate voltage set to 3.3 V in firmware; consider buck-boost |
| 9 | 5 PCB footprints carry part names as references (`DW01A`, `FS8205A`, `BQ24771`, `EN1`, `EN2`) | Schematic ↔ PCB parity warnings, confusing assembly | Re-annotate and update PCB from schematic |

### ✅ Verified correct in Rev A

- DW01A + FS8205A protection: BT1− → S1, S2 → system GND, OD → G1, OC → G2, CS via 1 kΩ, VCC via 100 Ω + 100 nF.
- BQ24075 programming: ISET 1.13 kΩ (≈ 790 mA), ILIM 1.18 kΩ, TMR 47 kΩ, /CE pulled low, SYSOFF low.
- I²C, GPOUT and the programming header are wired as intended.
- PCB DRC: **0 unconnected items, 0 copper / clearance errors** (remaining items are library-version
  mismatches and the reference-name parity warnings above). Report: [`docs/BatteryMonitor_DRC.rpt`](docs/BatteryMonitor_DRC.rpt)

### Rev B sense path (correct)

```
Cell −  ──┬── SRP (U6)
          │
         [R12 10 mΩ]   ← all battery current flows here
          │
PACK− / protection FETs ──┴── SRN (U6)      (follow the TI reference schematic for VSS placement)
```

**Takeaway:** for any gauge or current-sense IC, trace the high-current loop on the schematic
and confirm the sense resistor is in series with it, and that the sense pins sit inside their
common-mode range. An ERC run does not catch this; a netlist review does.

---

## Firmware

Located in [`firmware/`](firmware/). Written for the Rev B sense path, compiles cleanly for
**ESP32 Dev Module** (≈ 75 % flash, 15 % RAM).

| Folder | Use |
|---|---|
| `firmware/BatteryMonitor/` | Multi-file sketch (open `BatteryMonitor.ino`, all tabs load) |
| `firmware/BatteryMonitor_SingleFile/` | Same code in one file for copy-paste into a new sketch |

Features:
- Own BQ27441 driver (no external library): unseal, data-memory config with checksum,
  ITPOR re-config after battery removal, I²C bus recovery.
- SOC (filtered / unfiltered), SOH with learning status, FCC vs design capacity, voltage,
  current, power, temperature, Wh, time-to-empty / time-to-full, cycle counter saved in NVS.
- Alerts: SOC low / critical, over / under-voltage, hot / cold, SOH low, battery missing, gauge fault.
- 6-page SSD1306 UI (SOC, SOH verdict, capacity bars, live data, advice, SOH learning guide).
- Wi-Fi AP dashboard at `http://192.168.4.1/` and JSON at `/api`.

Set **`BATTERY_DESIGN_CAPACITY_MAH`** in `config.h` before flashing, and change the default
AP password (`WIFI_AP_PASS`) for anything other than bench use.
Detailed usage: [`firmware/BatteryMonitor/README.md`](firmware/BatteryMonitor/README.md).

---

## Gallery

| Top | Bottom |
|---|---|
| ![Top](docs/images/battery_top_flat.png) | ![Bottom](docs/images/battery_bottom.png) |

Copper: [F.Cu](docs/images/battery_F_Cu.svg) · [B.Cu](docs/images/battery_B_Cu.svg)

**3D model:** [`hardware/3d/BatteryMonitor.stl`](hardware/3d/BatteryMonitor.stl) opens in GitHub's
interactive viewer (drag to rotate). STEP and GLB are in the same folder.

## Repository layout

```
hardware/
  BatteryMonitor.kicad_sch / .kicad_pcb / .kicad_pro   KiCad project (Rev A)
  fab/BatteryMonitor_gerbers.zip                       Gerbers + drill (Rev A — do not reorder as-is)
  3d/                                                  STL, STEP, GLB
firmware/
  BatteryMonitor/                                      Multi-file Arduino sketch
  BatteryMonitor_SingleFile/                           Single-file version
docs/
  BatteryMonitor_schematic.pdf, _BOM.csv, _DRC.rpt, _ERC.rpt
  images/                                              Renders and copper plots
```

---

**Designed by Pawan Chandra Pathak** — Embedded Hardware Engineer · KiCad · ESP32 · Battery management
*All rights reserved. Shared for portfolio viewing only; not licensed for reuse or manufacture.*
