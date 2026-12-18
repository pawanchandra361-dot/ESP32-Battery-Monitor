# ESP32 Battery Monitor — 1S Li-ion Charger, Protection & Fuel Gauge

![Rev](https://img.shields.io/badge/hardware-Rev%20B-blue) ![DRC](https://img.shields.io/badge/DRC-0%20errors-brightgreen) ![ERC](https://img.shields.io/badge/ERC-0%20errors-brightgreen) ![Parity](https://img.shields.io/badge/sch%E2%86%94pcb%20parity-0%20issues-brightgreen) ![Status](https://img.shields.io/badge/Rev%20B-awaiting%20fabrication-orange)

A single-cell (1S) Li-ion board that charges from USB-C, protects the cell, and reports
**State of Charge (SOC), State of Health (SOH), voltage, current, power and temperature**
over I²C to an ESP32, which shows them on an OLED, a serial console and a Wi-Fi dashboard.

> **Revision status — read first**
> - **Rev A** was fabricated and assembled. It powered up but **did not deliver usable
>   SOC / SOH / current data and charged poorly.** I traced this to three design errors in my
>   schematic. They are documented openly below.
> - **Rev B** (this branch) fixes all three. It passes ERC, DRC and schematic↔PCB parity with zero
>   errors. **Rev B has not been fabricated or bench-tested yet**, so treat it as "design-verified",
>   not "hardware-proven". Bring-up results will be added here.

![3D view, Rev B](docs/images/battery_3d_top.png)

| | |
|---|---|
| Board | 50.8 × 49.5 mm, 2-layer FR-4 |
| Cell | 1S Li-ion / Li-Po, XT30 connector (BT1) |
| Input | USB-C 5 V, CC pull-downs 5.1 kΩ |
| Charge current | ≈ 790 mA (ISET 1.13 kΩ); input limit ≈ 1.3 A (ILIM 1.18 kΩ) |
| Fuel gauge | TI BQ27441-G1, 10 mΩ high-side sense |
| MCU | ESP32-WROOM-32U (u.FL antenna) |
| Tools | KiCad 9/10, Arduino-ESP32 core 3.x |

---

## Block diagram (Rev B)

```mermaid
flowchart LR
    USB[USB-C J1<br/>VBUS] --> D1[Schottky D1] --> CHG[BQ24075 U2<br/>charger + power-path]
    CHG -- BAT --> VSYS((VSYS_BAT))
    VSYS -- SRN --- RS[R12 10 mΩ<br/>sense]
    RS -- SRP --- CELLP((BATTERY +))
    CELLP --> CELL[(1S Li-ion BT1)]
    CELL -- BAT− --> PROT[DW01A U3 + FS8205A U4<br/>protection] --> GND[System GND]
    CHG -- OUT --> LDO[SPX3819 U5 3.3 V] -- JP1 closed --> V33[+3V3]
    V33 --> ESP[ESP32-WROOM-32U U8]
    GAUGE[BQ27441-G1 U6<br/>I²C 0x55] -- SDA IO23 / SCL IO22 / GPOUT IO27 --> ESP
    CELLP -. BAT Kelvin .- GAUGE
    ESP -- I²C --> OLED[SSD1306 OLED J6]
```

All battery current, charge and discharge, now flows through R12. The gauge sees it on SRP (cell
side) and SRN (system side), exactly as the TI datasheet asks: *"SRP to the battery pack side of
RSENSE and SRN to the system side of the RSENSE."*

---

## What went wrong in Rev A, and what Rev B changes

I found these by exporting the Rev A netlist and checking every power and control net against
the TI datasheets (SLUSBH1 for the BQ27441-G1, SLUS810 for the BQ24075).

### 1. 🔴 Sense resistor R12 was not in the battery current path
**Rev A netlist**

| Net | Members |
|---|---|
| `BATTERY +` | BT1+, **U2 BAT (charger)**, C5, C9, C13, C42, R14, TP3, U6 BAT, U6 SRP, R12 pin 2 |
| `Net-(U6-SRN)` | R12 pin 1, U6 SRN — **nothing else** |

The charger's BAT pin sat directly on the cell. R12 hung off the same node with its other end
going only to the gauge's SRN pin. No current ever flowed through it, so the coulomb counter read
≈ 0 mA. With no current, the BQ27441 cannot integrate charge, cannot learn full-charge capacity
(FCC), and SOH never becomes valid. SOC falls back to voltage-only estimates.

**Rev B fix:** a new net, `VSYS_BAT`, now carries U2 BAT, its bulk capacitor C13, R12 pin 1 and
U6 SRN. R12 is in series between the cell and the charger/system.
- PCB: the cell-to-charger copper is cut between C42 and C13.
- A 0.6 / 0.5 mm path (F.Cu → via → B.Cu → via → F.Cu) joins R12 pad 1 to C13 / U2 BAT.
- C42 moved 0.5 mm to make room for the via.
- The Kelvin sense traces to SRP and SRN were already correct and are unchanged.

> **Correction to my first review:** I originally suspected the SRP pin was on the wrong side,
> because I assumed the gauge sensed on the low side. The datasheet shows the BQ27441-G1 is a
> **high-side** gauge, and SRP/SRN are rated to VBAT + 0.3 V. So SRP on the cell side was right.
> Reading the datasheet before concluding is the lesson there too.

### 2. 🔴 Charger input stuck in 100 mA (USB100) mode
The BQ24075 picks its input-current limit from EN2/EN1. The values come from datasheet
Table 7-2: `00` = 100 mA, `01` = 500 mA, `10` = ILIM resistor, `11` = suspend.

In Rev A, each 3-pad solder jumper had **GND on the centre pad** and EN on an outer pad. The third
pad was the 10 kΩ pull-up. The centre pad is the only one that can bridge to either side, so EN could
only ever be tied to GND or left floating. It could **never be driven HIGH**. Floating EN pins fall
back to the internal ~285 kΩ pull-downs (`00`), and the datasheet states *"Do not leave EN1 or EN2
unconnected."*

The charger was therefore limited to **100 mA from USB**. The ESP32 with Wi-Fi alone draws about
that much, so there was little or nothing left to charge the cell.

**Rev B fix:** the jumpers are rewired so the **centre pad is the EN signal**:

| Jumper | Pad 1 | Pad 2 (centre) | Pad 3 | Default (factory bridge) | Result |
|---|---|---|---|---|---|
| JP4 | EN1 | GND | 10 kΩ pull-up | 1–2 bridged | EN1 = LOW |
| JP5 | 10 kΩ pull-up | EN2 | GND | 1–2 bridged | EN2 = HIGH |

`EN2 = 1, EN1 = 0` means the input limit comes from the ILIM resistor (1.18 kΩ, about 1.3 A).
Cut the copper bridge and re-solder to choose another mode.

### 3. 🟡 3.3 V rail open by default
JP1 (LDO output → `+3V3`) was a normally-open solder jumper. Until someone bridged it, the ESP32,
the I²C pull-ups and the OLED had no supply.
**Rev B fix:** JP1 is now a normally-closed (bridged) jumper. You can still cut it to measure ESP32
current.

### 4. 🟡 Schematic ↔ PCB mismatch
Five footprints carried part names as reference designators (`DW01A`, `FS8205A`, `BQ24771`, `EN1`,
`EN2`), which caused 10 parity warnings and a confusing assembly drawing.
**Rev B fix:** they are renamed to U3, U4, U6, JP4 and JP5. **Parity issues: 10 → 0.**

### ✅ Reviewed and kept as-is
- **DW01A + FS8205A protection:**
  - BT1− → S1, S2 → system GND.
  - OD → G1, OC → G2.
  - CS via 1 kΩ.
  - VCC via 100 Ω + 100 nF.
- **BQ24075 programming:**
  - ISET 1.13 kΩ (≈ 790 mA).
  - ILIM 1.18 kΩ.
  - TMR 47 kΩ.
  - /CE and SYSOFF low.
- **BQ27441:**
  - BAT Kelvin to the cell, 1 µF on BAT.
  - 0.47 µF on VDD.
  - BIN 10 kΩ to VSS.
  - GPOUT pull-up to IO27.

### Verification summary

| Check | Rev A | Rev B |
|---|---|---|
| ERC errors | 0 (did not catch the faults) | **0** |
| DRC errors / unconnected | 0 / 0 | **0 / 0** |
| Schematic ↔ PCB parity | 10 issues | **0** |
| Battery current through R12 | ❌ no | ✅ yes (netlist-verified) |
| Charger input mode | ❌ USB100 (100 mA) | ✅ ILIM (~1.3 A) |
| Built and bench-tested | ✅ built, failed | ⏳ pending |

Remaining DRC items are 43 `lib_footprint_mismatch` warnings. They mean the board's footprints are
older copies of the KiCad library ones, which is cosmetic.

**Takeaway:** ERC passed on a board that could not work. Neither problem is an electrical-rule
violation; both are *design-intent* errors. They are caught by tracing the high-current loop and
every configuration pin against the datasheet, which I now do as a checklist before release.

---

## Open items for Rev C (not blocking)

| Item | Why |
|---|---|
| 10 kΩ NTC on the cell → BQ24075 TS (now a fixed 10 kΩ, R26) | Charger currently charges at any temperature |
| Route CHG / PGOOD to IO34 / IO35 | Firmware could read charge state directly |
| Low-dropout or buck-boost 3.3 V | SPX3819 drops out below ~3.55 V cell |
| Confirm OLED module pin order before plugging into J6 (SDA, SCL, 3V3, GND) | Many SSD1306 modules are GND, VCC, SCL, SDA |

## Rev B bring-up plan

1. Inspect the JP1, JP4 and JP5 bridges. Power from a current-limited bench supply at 3.7 V on BT1 (no USB).
2. Check `+3V3`. On I²C, scan for the gauge at **0x55**.
3. Apply a known load and confirm the gauge `AverageCurrent()` matches a series ammeter within ±5 %.
4. Connect USB. Current should turn **positive** and be ≈ 790 mA in the CC phase. Check that `CHG` lights.
5. Run one learning cycle (full → rest → discharge to 3.3 V → rest) and confirm SOH reports *ready*.

---

## Firmware

Located in [`firmware/`](firmware/). Compiles cleanly for **ESP32 Dev Module** (≈ 75 % flash,
15 % RAM).

| Folder | Use |
|---|---|
| `firmware/BatteryMonitor/` | Multi-file sketch (open `BatteryMonitor.ino`, all tabs load) |
| `firmware/BatteryMonitor_SingleFile/` | Same code in one file for copy-paste into a new sketch |

Features:
- **BQ27441 driver** with no external library:
  - unseal, data-memory config with checksum
  - ITPOR re-config after battery removal
  - I²C bus recovery
- **Battery data:**
  - SOC (filtered / unfiltered) and SOH with learning status
  - FCC vs design capacity
  - voltage, current, power, temperature, Wh
  - time-to-empty / time-to-full
  - cycle counter saved in NVS
- **Alerts:** SOC low / critical, over- and under-voltage, hot / cold, SOH low, battery missing, gauge fault.
- **6-page SSD1306 UI:** SOC, SOH verdict, capacity bars, live data, advice, SOH learning guide.
- **Wi-Fi AP dashboard** at `http://192.168.4.1/` and JSON at `/api`.

Before flashing:
- Set **`BATTERY_DESIGN_CAPACITY_MAH`** in `config.h`.
- Change the default AP password (`WIFI_AP_PASS`) for anything beyond bench use.

Detailed usage: [`firmware/BatteryMonitor/README.md`](firmware/BatteryMonitor/README.md).

---

## Gallery

| Top (Rev B) | Bottom (Rev B) |
|---|---|
| ![Top](docs/images/battery_top_flat.png) | ![Bottom](docs/images/battery_bottom.png) |

Copper: [F.Cu](docs/images/battery_F_Cu.svg) · [B.Cu](docs/images/battery_B_Cu.svg) · Rev A render: [battery_revA_3d_top.png](docs/images/battery_revA_3d_top.png)

**3D model:** [`hardware/3d/BatteryMonitor.stl`](hardware/3d/BatteryMonitor.stl) opens in GitHub's
interactive viewer, so you can drag to rotate it. STEP and GLB are in the same folder.

## Repository layout

```
hardware/
  BatteryMonitor.kicad_sch / .kicad_pcb / .kicad_pro   KiCad project — Rev B
  fab/BatteryMonitor_RevB_gerbers.zip                  Gerbers + drill (Rev B)
  fab/BatteryMonitor_RevB_CPL.csv                      Pick-and-place (top)
  3d/                                                  STL, STEP, GLB (Rev B)
  archive/rev_a/                                       Original Rev A design + gerbers (do not order)
firmware/
  BatteryMonitor/                                      Multi-file Arduino sketch
  BatteryMonitor_SingleFile/                           Single-file version
docs/
  BatteryMonitor_RevB_schematic.pdf, _BOM.csv, _DRC.rpt, _ERC.rpt
  archive/BatteryMonitor_RevA_schematic.pdf
  images/                                              Renders and copper plots
```

---

**Designed by Pawan Chandra Pathak** — Embedded Hardware Engineer · KiCad · ESP32 · Battery management
*All rights reserved. Shared for portfolio viewing only; not licensed for reuse or manufacture.*
