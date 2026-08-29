# Wiring — ESP32-S3-DevKitC-1 (N16R8)

## Bill of materials

| Qty | Part |
|-----|------|
| 1 | ESP32-S3-DevKitC-1 **N16R8** (16 MB flash, 8 MB octal PSRAM) |
| 1 | 0.96" OLED, SSD1306, **128×64, I²C** (4-pin: VCC / GND / SCL / SDA) |
| 3 | Momentary pushbutton (tactile switch) |
| — | Jumper wires + breadboard, or perfboard |

No resistors needed. The buttons use the ESP32's **internal pull-ups**, so each
button just shorts a GPIO to GND.

## OLED (I²C)

| OLED pin | ESP32-S3 pin | Note |
|----------|--------------|------|
| `VCC` | **3V3** | ⚠️ **Not 5 V.** These modules are 3.3 V logic. |
| `GND` | `GND` | |
| `SDA` | **GPIO 9** | |
| `SCL` | **GPIO 8** | |

This module's header order is **VCC GND SCL SDA** (some are GND VCC SCL SDA —
read your own silkscreen). Either GPIO can be SDA or SCL; the firmware just
has to match what you soldered.

Default address is `0x3C`. If your module is `0x3D`, flash
`tools/I2CScanner/I2CScanner.ino` to confirm, then change `OLED_I2C_ADDR`
in the main sketch.

## Buttons

Each button: **one leg → GPIO, other leg → GND.** That's it.

| Button | ESP32-S3 pin |
|--------|--------------|
| ⏮ Previous | **GPIO 5** |
| ⏯ Play / Pause | **GPIO 6** |
| ⏭ Next | **GPIO 4** |

> A 4-pin tactile switch has two internally-connected pairs. If a press does
> nothing, rotate the switch 90° in the breadboard — you bridged the wrong pair.

## ASCII diagram

```
        ESP32-S3-DevKitC-1 (N16R8)
       ┌──────────────────────────┐
       │                          │
       │  3V3 ●──────────────┐    │
       │  GND ●─────────┐    │    │
       │                │    │    │       ┌───────────────┐
       │ GPIO9  ●───────┼────┼────┼───────● SDA           │
       │ GPIO8  ●───────┼────┼────┼───────● SCL  SSD1306  │
       │                │    └────┼───────● VCC   128x64  │
       │                ├─────────┼───────● GND           │
       │                │         │       └───────────────┘
       │ GPIO5  ●──[ ⏮ ]┤         │
       │ GPIO6  ●──[ ⏯ ]┤         │
       │ GPIO4  ●──[ ⏭ ]┤         │
       │                │         │
       │               GND        │
       │  USB-C (UART)  USB-C(OTG)│
       └──────────────────────────┘
```

## Pins you must NOT use on the N16R8

| Pin(s) | Why |
|--------|-----|
| **GPIO 35, 36, 37** | Wired to the **octal PSRAM** on the R8 variant. Using them crashes the board. (They *are* free on non-PSRAM N8 boards — this is the single most common N16R8 mistake.) |
| GPIO 26–32 | SPI flash |
| GPIO 19, 20 | Native USB D− / D+ |
| GPIO 0 | BOOT strapping pin (has the BOOT button on it) |
| GPIO 3, 45, 46 | Strapping pins — safe as outputs after boot, avoid as inputs |

`GPIO 4/5/6/8/9` used here are all clear of every one of those.

## Which USB port?

The DevKitC-1 has two USB-C ports:

* **UART** — the CP2102/CH343 bridge. Use this one for flashing; it always works.
* **USB / OTG** — native USB. Also flashes (via USB-CDC), but you must enable
  *Tools → USB CDC On Boot → Enabled* and it re-enumerates on reset.

**Recommendation: use the UART port.** Powering from either is fine — this
project draws well under 200 mA.
