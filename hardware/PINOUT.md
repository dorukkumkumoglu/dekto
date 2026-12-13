# Dekto — pin reference

**Board:** Seeed XIAO ESP32-S3. **Status:** paper design, revised 2026-09-06. Not yet wired or
verified on hardware. See `README.md` in this folder for rationale and gotchas.

## Master pin map

| XIAO | GPIO | Net | Notes |
|---|---|---|---|
| D0 | 1 | Encoder `A` | |
| D1 | 2 | Encoder `B` | |
| D2 | 3 | Mic `WS` | strapping pin (JTAG_SEL) — safe, mic input is high-Z |
| D3 | 4 | Mic `SCK` | |
| D4 | 5 | Mic `SD` | |
| D5 | 6 | Battery sense | ADC1_CH5 |
| D6 | 43 | TP4056 `CHRG` | `U0TXD` — **100 kΩ in series, mandatory** |
| D7 | 44 | Buzzer + | |
| D8 | 7 | Switch 1 | RTC-capable |
| D9 | 8 | Switch 2 | RTC-capable |
| D10 | 9 | Switch 3 (wake, held) | RTC → EXT1 |
| `MTCK` | 39 | Display `SCLK` | back pad |
| `MTDO` | 40 | Display `MOSI` | back pad |
| `MTDI` | 41 | Display `CS` | back pad |
| `MTMS` | 42 | Buzzer − | back pad |

All fifteen GPIOs are allocated. No spare.

## Back-side pads

Ten pads, not four (the main project README predates this and lists only the JTAG four):

`MTDO` · `MTDI` · `GND` · `EN` · `MTCK` · `MTMS` · `USB_D+` · `USB_D−` · `BAT+` · `BAT−`

- `GND` → display ground (adjacent to its three signals — short return loop)
- `BAT+` / `BAT−` → cell, 26 AWG twisted
- `EN`, `USB_D±` → unused

## Per module

### SHARP LS027B7DH01 — Adafruit 4694

Header order from the VIN end: `VIN · 3V3 · GND · SCLK · MOSI · CS · EXTMD · DISP · EXTIN`

| Module | To |
|---|---|
| VIN | header 3V3 (front) |
| GND | **back GND pad** |
| SCLK | GPIO 39 `MTCK` |
| MOSI | GPIO 40 `MTDO` |
| CS | GPIO 41 `MTDI` — **active HIGH**, fit 100 kΩ pulldown |
| 3V3 | **leave open — it is an output** |
| EXTMD / DISP / EXTIN | leave open — resolved on-board by 10 kΩ |

### INMP441

| Module | To |
|---|---|
| VDD | 3V3 — **3.3 V only, 5 V destroys it** |
| GND | GND |
| SCK | D3 / GPIO 4 |
| WS | D2 / GPIO 3 |
| SD | D4 / GPIO 5 |
| L/R | GND — jumper on the module to the adjacent GND pad |

`L/R` grounded = left slot. Must be tied, never floating.

### Buzzer — Murata PKLCS1212E2400-R1

Two terminals, **no polarity, no ground connection**.

| Terminal | To |
|---|---|
| either | D7 / GPIO 44, via 47 Ω |
| other | `MTMS` / GPIO 42, via 47 Ω |

Series resistors at the **GPIO end**. Twisted pair.

### Switches ×3

One side to D8 / D9 / D10, other side to GND. 100 nF at each pin.

### Rotary encoder (no push)

`A` → D0, `B` → D1, common `C` → GND. 100 nF at each pin.

### Battery sense

```
BAT+ ──┬── R1 (1 MΩ) ──┬── R2 (1 MΩ) ── GND
                       │
                       ├── 100 nF ── GND
                       │
                       └── D5 (GPIO 6)
```

Divider at the XIAO end, not at the battery. 1 MΩ pair, **not** 100 kΩ.

**Note (2026-11-22):** 150 kΩ resistors ordered for this divider. A matched
150 kΩ / 150 kΩ pair keeps the 2:1 ratio, so `analogReadMilliVolts(D5) * 2`
stays correct — but it draws ~14 µA at 4.2 V against ~2 µA for the 1 MΩ pair,
a constant drain that never switches off. Either accept the extra idle current
or gate the divider's low side with a MOSFET and only enable it around a read.
Lower source impedance does help ADC settling, so no 100 nF retune is needed.

### TP4056 charge sense

```
TP4056 CHRG (pin 7) ── 100 kΩ ── D6 (GPIO 43)
TP4056 GND ─────────────────────  common GND
```

No pull-up. LOW = charging.

## Firmware pin constants

```cpp
SPI.begin(39, -1, 40, -1);        // MISO -1: panel is write-only
// I2S: SCK=4, WS=3, SD=5, slot_mask = I2S_STD_SLOT_LEFT
// EXT1 wake mask: bit 9 (switch 3; hold checked in software)
// Battery: analogReadMilliVolts(D5) * 2
// CHRG: pinMode(D6, INPUT), no pullup
```
