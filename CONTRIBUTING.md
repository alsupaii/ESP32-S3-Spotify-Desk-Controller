# Contributing

Thanks for looking. This is a small, opinionated firmware project — contributions
are welcome, but please read the scope section first so we don't waste each
other's time.

## Scope

**What this project is:** a three-button desk remote for Spotify, on an
ESP32-S3 with a 128×64 I²C OLED, using the Spotify Web API over Wi-Fi.

**Accepted gladly**
- Bug fixes, especially crashes, heap leaks, or wrong API handling
- Support for other SSD1306/SH1106 sizes, or other ESP32 variants
- Better failure messages on the OLED
- Documentation and translation fixes
- Reducing complexity while keeping behaviour identical

**Please open an issue to discuss first**
- New buttons, new gestures, new screens
- Anything that adds a library dependency
- Album art (the display is 1-bit monochrome, 128×64 — this is harder than it looks)

**Will be declined**
- A Bluetooth transport. See [Why not Bluetooth](README.md#why-not-bluetooth):
  the ESP32-S3 has no Bluetooth Classic radio, so AVRCP is impossible, and BLE
  HID is one-way so the display would have nothing to show. A BLE-HID build is a
  legitimate project — it is just a *different* project. Fork it, don't bend this one.
- Anything that ships credentials in the repository.
- Rewrites into a different framework (ESP-IDF, MicroPython, PlatformIO-only)
  without a concrete problem it solves.

## Development setup

You need the hardware. There is no emulator for this.

1. Arduino IDE 2.x + esp32 board package **v3.x** (Espressif)
2. Libraries: `ArduinoJson` **v7.x**, `U8g2`
3. `cp SpotifyDeskController/config.example.h SpotifyDeskController/config.h`
   and fill it in — see the README for the Spotify app setup
4. Board settings: *ESP32S3 Dev Module*, Flash 16MB, PSRAM **OPI PSRAM**

Or headless, with [`arduino-cli`](https://arduino.github.io/arduino-cli/):

```bash
arduino-cli core install esp32:esp32 \
  --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli lib install ArduinoJson U8g2
cp SpotifyDeskController/config.example.h SpotifyDeskController/config.h
arduino-cli compile --fqbn esp32:esp32:esp32s3 SpotifyDeskController
```

CI runs exactly that compile step on every push and PR, for all three sketches.

## Testing

There are no unit tests — this is firmware whose entire job is talking to real
hardware and a real API. Testing means **flashing it and using it**. Before
opening a PR, confirm on real hardware:

| Check | How |
|-------|-----|
| It compiles | `arduino-cli compile` above, or CI going green |
| Buttons debounce cleanly | `tools/ButtonTest` — one tap must increment by exactly 1 |
| The OLED bus is healthy | `tools/I2CScanner` — a device answers, no dropouts |
| Cold boot works | Power-cycle. Wi-Fi connects, token refreshes, a track appears |
| Failure paths are honest | Pull the Wi-Fi / stop Spotify everywhere / use a bad token. The screen must name the failure, never show stale data as if live |
| No blocking regressions | The marquee must keep scrolling; buttons must respond within one frame |

State in your PR which of these you actually ran. "Compiles" is not "works".

## Code style

Match what is already there. Concretely:

- 2-space indent, no tabs, ~90 column soft limit
- `camelCase` functions and variables, `UPPER_SNAKE` for `#define` and `const` tunables
- Comments explain **why**, not what. If a line needs a "what" comment, rename something instead.
- **No `delay()` in `loop()`.** This is the project's load-bearing rule — it is what
  makes buttons feel instant. Use `millis()` deadlines. The only permitted blocking
  is an HTTP call and the boot-time Wi-Fi wait.
- **The screen must never lie.** Every new failure mode needs its own visible state.
  Do not silently swallow an error and leave the last-known-good frame on screen.
- Optimistic UI is allowed and encouraged, but it must roll back when the API refuses.
- New tunables go in the `Tunables` block at the top of the sketch, not inline.

## Commits and branches

- Branch names: `fix/short-description`, `feat/short-description`, `docs/short-description`
- Commit subjects in the imperative present: `fix: roll back volume on 403`,
  not `fixed volume` or `volume fix`
- One logical change per commit. Rebase your branch rather than merging `main` into it.

## Pull requests

1. Fork, branch, commit
2. Fill in the PR template honestly — especially the "tested on hardware" section
3. Ensure CI is green (compile + secret scan)
4. **Never commit `config.h`.** CI will fail the secret scan, but check yourself first:
   `git status --porcelain` should never list it

Small PRs get reviewed fast. A 900-line refactor with no issue behind it may sit
for a long time or be declined.

## Reporting bugs

Use the issue template. Include: board variant, OLED module, Arduino core version,
library versions, and the **Serial Monitor output at 115200** — that last one
resolves most reports on its own.

## Security

Do not open a public issue for a vulnerability. See [SECURITY.md](SECURITY.md).
