# Changelog

All notable changes to this project are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

For firmware, "breaking" means: **existing wiring, `config.h`, or muscle memory
must change.** A bump to MAJOR is a warning that flashing the update alone is not
enough.

## [Unreleased]

### Added

- **Scrubbing.** Hold ⏮/⏭ to move through the track in 10 s steps. The target
  moves locally while held — bar, clock and current lyric line all follow it —
  and exactly one `PUT /me/player/seek` is sent on release. Firing per repeat
  would be ~3 blocking round trips a second, and the scrub would stutter
  against its own traffic.
- **Double-tap ⏮/⏭ changes track.** A single tap is deliberately inert, which
  is what keeps the double tap instant: with no action to hold back there is
  nothing to wait 350 ms for. A lone tap prints `cift dokun` rather than
  leaving the button feeling broken.
- **Volume moved to a chord:** hold ⏯ and tap ⏮/⏭. It collides with no other
  gesture, works one-handed, and ⏯'s existing hold hint now also names it, so
  it is discoverable rather than hidden.

### Fixed

- **CI compiled nothing, from the first commit onwards.** `ci.yml` asked for
  `ArduinoJson@^7.0.0`; arduino-cli does not understand semver ranges and fails
  with `Invalid version: no major version found`, which killed the library
  install and took the whole compile job with it. All three libraries are now
  pinned to exact versions. The green badge on v1.0.0 was never earned.
- **gitleaks never ran either.** `.gitleaks.toml` used a negative lookahead;
  gitleaks compiles rules with Go's RE2, which has none, so it panicked on
  startup instead of scanning. Placeholders are now excluded with a rule-level
  allowlist. Verified locally: clean on this repo, and still catches a planted
  password and client secret.

## [1.1.0] — 2026-08-30

Album art and time-synced lyrics. Verified compiling against the real ESP32-S3
toolchain: 83% of program storage, 19% of dynamic memory, zero warnings at
`--warnings all`.

### Added

- **Album cover on the OLED.** Spotify's smallest album image (64×64, ~2.5 KB)
  is downloaded once per track and **Atkinson-dithered** to 1 bit, then drawn at
  64×64 — the full height of the panel, centred. Atkinson rather than
  Floyd–Steinberg on purpose: it forwards only 6/8 of the quantisation error,
  which keeps flat areas from filling with noise, and at this size that is the
  difference between a recognisable cover and a smudge. The two 30 px columns
  either side are split by meaning: left is position (volume, play state,
  elapsed, total, and a vertical progress bar down the far edge), right is
  identity (track and artist, scrolling at 4×6). Steady-state cost is 512 bytes;
  the grayscale scratch buffer is freed as soon as the decode finishes.
- **Time-synced lyrics** from [lrclib.net](https://lrclib.net) — free, open, no
  API key. Spotify has no lyrics endpoint and never has, so this is a separate
  source, not a Spotify feature. Exact lookup first, then a search fallback,
  because the exact lookup matches on album and duration and Spotify's metadata
  rarely agrees to the second.
- **Automatic view switching.** A track change shows the cover until the first
  sung line lands, then follows the lyrics. Measured against playback position
  rather than wall clock, so powering on mid-song goes straight to the words,
  and a long instrumental intro keeps the cover up for exactly as long as it
  lasts.
- **Three-way ⏯ button.** Tap = play/pause, hold ~0.5 s = switch view and stop
  auto-switching until the next track, hold ~2.5 s = full resync. The action is
  chosen on *release*, and while the button is down the screen names the one
  that is armed, so it is never discovered after the fact.
- Column-clipped marquee, so a long title scrolling beside the album art cannot
  spill over it.

### Changed

- `GET /v1/me/player` now also requests the track id, album name and album image
  list. The track id is what detects a track change; before this the firmware
  had no way to know one song had ended and another begun.
- Lyric responses are **scanned as they stream off the socket** instead of being
  parsed. lrclib's search can return twenty matches each carrying a full copy of
  the plain *and* synced lyrics — hundreds of kilobytes. Buffering that, or
  letting ArduinoJson build a tree from it, needs more memory than an ESP32 has
  free once TLS is up.

### Fixed

- **A failed connection no longer reports itself as "WiFi YOK".**
  `spotifyRequest()` used -1 to mean "no Wi-Fi", but HTTPClient also returns -1
  for `CONNECTION_REFUSED`. A refused or timed-out TLS connection therefore lit
  the Wi-Fi failure message while the radio was fine - the screen lying about
  which subsystem had broken. Sentinels moved to -100..-103, clear of
  HTTPClient's range, and connection failures now get their own message,
  `baglanti kurulamadi`, with the code.
- **Cover and lyric downloads no longer share the Spotify TLS client.** Cycling
  one `WiFiClientSecure` between `api.spotify.com`, `i.scdn.co` and `lrclib.net`
  forced a fresh handshake on every switch and left each call contending for a
  socket that had just served another host. The media fetches now build their
  own client, freed between calls.
- **Downloads yield to the buttons.** A fetch reads the pins directly while
  waiting on the socket and abandons the transfer the moment a finger goes down,
  leaving the work queued. Fetches also wait for 700 ms of button silence before
  starting, so skipping through tracks no longer queues each press behind the
  previous track's downloads.
- **Skipping clears the old cover and lyrics immediately**, instead of pairing
  the previous song's art with the next song's title until the poll lands.
- A connection failure now drops the socket so the next attempt starts from a
  clean handshake.

### Known limitations

- **Lyrics exist for roughly two thirds of tracks.** Measured over a 12-track
  Turkish and international sample: 8 time-synced, 1 plain-text only (no
  timestamps, unusable), 3 absent. Coverage is thinner outside the Anglophone
  mainstream. The screen falls back to the cover rather than showing an
  empty pane.
- Covers are 1-bit dithered, not greyscale. The panel has no greys. Smooth
  colour art needs a different display, not different firmware.

### Dependencies

- Adds `TJpg_Decoder` by Bodmer.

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

[Unreleased]: https://github.com/alsupaii/ESP32-S3-Spotify-Desk-Controller/compare/v1.1.0...HEAD
[1.1.0]: https://github.com/alsupaii/ESP32-S3-Spotify-Desk-Controller/releases/tag/v1.1.0
[1.0.0]: https://github.com/alsupaii/ESP32-S3-Spotify-Desk-Controller/releases/tag/v1.0.0
