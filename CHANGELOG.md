# Changelog

All notable changes to this project are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

For firmware, "breaking" means: **existing wiring, `config.h`, or muscle memory
must change.** A bump to MAJOR is a warning that flashing the update alone is not
enough.

## [Unreleased]

Nothing yet.

## [1.0.0] — 2026-08-29

First working build, verified on hardware.

### Added

- Three-button Spotify desk remote for ESP32-S3 with a 128×64 I²C SSD1306 OLED
- Transport control via the Spotify Web API: play/pause, next, previous
- Live display: track, artist, active device, volume, and a progress bar that
  interpolates locally between polls so it moves smoothly rather than jumping
- **Volume control on button hold** — hold ⏭ to raise, ⏮ to lower, repeating
  ~3×/second in 5% steps, with a temporary on-screen level overlay
- Long-press ⏯ forces a full token and state resync
- Marquee scrolling for track and artist names wider than the display
- UTF-8 → ASCII folding so Turkish and accented titles render on the bitmap font
  instead of showing empty boxes (`FOLD_UNICODE_TO_ASCII` in `config.h`)
- Optimistic button feedback that rolls back if the API refuses the command
- Startup guard: if `config.h` still holds shipped placeholder values, the OLED
  says `config.h duzenlenmedi / READMEyi oku` instead of failing later as a
  misleading `WiFi YOK`
- Distinct on-screen message for every failure mode — Wi-Fi down, token rejected,
  no active device, HTTP error with its code
- Adaptive polling: 4 s playing, 12 s idle, 700 ms after a button press
- Filtered JSON parsing — only the seven fields the screen draws are
  deserialised, so the ~10 KB player payload never lands in RAM as a full tree
- Automatic Wi-Fi reconnect and access-token refresh
- `tools/get_refresh_token.py` — one-time PC-side OAuth helper, stdlib only
- `tools/I2CScanner` — scans both SDA/SCL assignments and reports which is wired
- `tools/ButtonTest` — verifies buttons, debounce, long-press, and OLED rendering
  before any network setup
- English and Turkish documentation, wiring guide with the ESP32-S3 N16R8 pin traps

### Security

- `config.h` gitignored; `config.example.h` ships as the template
- `tools/install-hooks.sh` installs a pre-commit hook that blocks staged
  credentials (gate 1)
- CI runs gitleaks on full history and fails if `config.h` is ever tracked (gate 2)
- `SECURITY.md` documents the threat model, 90-day coordinated disclosure, and
  which properties are accepted trade-offs rather than bugs
- Minimum OAuth scopes only: `user-read-playback-state`,
  `user-modify-playback-state`, `user-read-currently-playing`

### Known limitations

- **Requires Spotify Premium.** The `/me/player` transport endpoints are
  Premium-only; this cannot be worked around in firmware.
- **No Bluetooth.** The ESP32-S3 has no Bluetooth Classic radio, so AVRCP is
  impossible, and BLE HID is one-way — the display would have nothing to show.
  See [Why not Bluetooth](README.md#why-not-bluetooth).
- Remote volume control is refused by some Spotify Connect devices, phones
  especially. The overlay says so rather than failing silently.
- TLS certificates are not verified (`setInsecure()`), a deliberate trade-off
  documented in `SECURITY.md`.
- Credentials live in plaintext in flash and are recoverable with physical access.

[Unreleased]: https://github.com/alsupaii/ESP32-S3-Spotify-Desk-Controller/compare/v1.0.0...HEAD
[1.0.0]: https://github.com/alsupaii/ESP32-S3-Spotify-Desk-Controller/releases/tag/v1.0.0
