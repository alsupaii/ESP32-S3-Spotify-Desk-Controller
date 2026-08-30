# ESP32-S3 Spotify Desk Controller

[![CI](https://github.com/alsupaii/ESP32-S3-Spotify-Desk-Controller/actions/workflows/ci.yml/badge.svg)](https://github.com/alsupaii/ESP32-S3-Spotify-Desk-Controller/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Board: ESP32-S3](https://img.shields.io/badge/board-ESP32--S3%20N16R8-E7352C)](docs/wiring.md)
[![Display: SSD1306](https://img.shields.io/badge/display-SSD1306%20128x64-informational)](docs/wiring.md)
[![Requires: Spotify Premium](https://img.shields.io/badge/requires-Spotify%20Premium-1DB954)](#requirements)
[![Status: working](https://img.shields.io/badge/status-working%20on%20hardware-brightgreen)](CHANGELOG.md)

A small desk box with three buttons and a 0.96" OLED: **play/pause, next,
previous**, plus the current track, artist, device, volume and a live progress
bar. Talks to the **Spotify Web API over Wi-Fi**.

Since v1.1.0 it also shows the **album cover**, dithered to 1 bit, and follows
**time-synced lyrics** where they exist. Album art comes from Spotify; lyrics do
not — the Web API has never had a lyrics endpoint — so they are fetched from
[lrclib.net](https://lrclib.net), which is free and needs no key. See
[Covers and lyrics](#covers-and-lyrics) for what that costs and where it fails.

*Türkçe kurulum rehberi: [README.tr.md](README.tr.md)*

---

## Hardware

| Qty | Part |
|-----|------|
| 1 | ESP32-S3-DevKitC-1 **N16R8** |
| 1 | 0.96" SSD1306 **128×64 I²C** OLED |
| 3 | Tactile pushbuttons |

Full pinout, ASCII diagram and the N16R8 pin traps: **[docs/wiring.md](docs/wiring.md)**

Short version:

| Signal | GPIO |
|--------|------|
| OLED SDA | 9 |
| OLED SCL | 8 |
| OLED VCC | **3V3** (not 5 V) |
| ⏮ Previous | 5 |
| ⏯ Play/Pause | 6 |
| ⏭ Next | 4 |

Buttons go straight to GND — internal pull-ups are enabled in firmware, so no
external resistors.

---

## Why not Bluetooth?

This was the first thing I tried, and it does not work on this chip. Writing it
down so nobody re-opens the question:

* The Bluetooth profile that carries *both* transport commands and track
  metadata is **AVRCP**, and AVRCP is a **Bluetooth Classic (BR/EDR)** profile.
* **The ESP32-S3 has no Bluetooth Classic radio at all — BLE only.** (Same for
  C3/C6/H2. Only the original ESP32 has BR/EDR.) So AVRCP is not "hard" here,
  it is *absent*.
* **BLE HID** media keys *do* work on the S3 and would give you play/pause/next/
  previous. But HID is a **one-way input protocol** — the host never sends
  anything back. There is no channel for a track title, so **the OLED would have
  nothing to show.**

So the choice is: Bluetooth **or** the screen. Not both. This project keeps the
screen, which means Wi-Fi + the Spotify Web API.

> If you only want the buttons and don't care about the display, a BLE-HID
> build is genuinely simpler and needs no account setup — but it is a different
> project, and it controls *whatever app has media focus*, not Spotify
> specifically.

---

## Requirements

* **Spotify Premium.** Not optional. The `/me/player` transport endpoints
  (play, pause, next, previous) have always been Premium-only, and since
  February 2026 the *owner* of a Development-Mode app must also hold an active
  Premium subscription or the app stops working.
* Arduino IDE 2.x with the **esp32 board package v3.x** by Espressif
* Libraries (Library Manager):
  * `ArduinoJson` by Benoit Blanchon — **v7.x**
  * `U8g2` by oliver
  * `TJpg_Decoder` by Bodmer — decodes the album art
* Python 3.8+ on your PC, for the one-time token step

---

## Setup

### 1. Create a Spotify app

1. Go to <https://developer.spotify.com/dashboard> → **Create app**
2. Redirect URI — register it **exactly** as:

   ```
   http://127.0.0.1:8888/callback
   ```

   ⚠️ Spotify **no longer accepts `localhost`**. It must be the loopback IP.
   This is the single most common setup failure.
3. Under *APIs used*, tick **Web API**.
4. Copy the **Client ID** and **Client Secret**.

### 2. Get a refresh token (once, on your PC)

```bash
python tools/get_refresh_token.py
```

It opens your browser, you approve, and it prints three `#define` lines.
The ESP32 **never** runs this browser flow — it only stores the resulting
refresh token and does a single `POST /api/token` when its hourly access token
expires.

### 3. Configure the firmware

Copy the template — the new file is named `config.h` and sits in the same folder:

```bash
cp SpotifyDeskController/config.example.h SpotifyDeskController/config.h
```

Then open `SpotifyDeskController/config.h` and replace every placeholder.
There are exactly five values:

| Line in `config.h` | Replace with | Where to get it |
|---|---|---|
| `#define WIFI_SSID` | Your Wi-Fi network name | Exactly as it appears on your phone. **Must be 2.4 GHz** — the ESP32-S3 has no 5 GHz radio. Case-sensitive. |
| `#define WIFI_PASSWORD` | Your Wi-Fi password | — |
| `#define SPOTIFY_CLIENT_ID` | 32-character hex string | Dashboard → your app → *Settings* |
| `#define SPOTIFY_CLIENT_SECRET` | 32-character hex string | Same page → *View client secret* |
| `#define SPOTIFY_REFRESH_TOKEN` | Long string starting `AQ...` | Printed by step 2's script |

Keep the double quotes. Only the text *between* them changes:

```c
#define WIFI_SSID  "MyNetwork_2G"
                   ^^^^^^^^^^^^^^ this part
```

The sixth value, `FOLD_UNICODE_TO_ASCII`, is not a credential — leave it at `1`
unless you switched to a Latin-Extended font.

> **`config.h` is gitignored and must stay that way.** It holds your Wi-Fi
> password and Spotify credentials in plaintext. It never leaves your computer.
> `config.example.h` — the placeholder version — is what gets published.
> Verify before your first push: `git check-ignore -v SpotifyDeskController/config.h`

### 4. Arduino IDE board settings

| Setting | Value |
|---------|-------|
| Board | **ESP32S3 Dev Module** |
| Flash Size | **16MB (128Mb)** |
| PSRAM | **OPI PSRAM** |
| Partition Scheme | *16M Flash (3MB APP/9.9MB FATFS)* |
| USB CDC On Boot | Enabled *(only if flashing via the native USB port)* |
| Upload Speed | 921600 |

Open `SpotifyDeskController/SpotifyDeskController.ino` and upload.

### 5. First run

Start Spotify on **any** device — phone, desktop app, web player. The Web API
controls whatever your account's *active device* is; the ESP32 is a remote, not
a player. If nothing is playing anywhere, the screen honestly says
`Spotify'i baslat` / *no active device*.

---

## Controls

| Action | Result |
|--------|--------|
| **Double-tap ⏮ / ⏭** | Previous / next track |
| **Hold ⏮ / ⏭** | Scrub back / forward in 10 s steps |
| Tap ⏮ / ⏭ | Nothing. The screen says `cift dokun` — *double-tap* |
| Tap ⏯ | Play / pause |
| **Hold ⏯ + tap ⏮ / ⏭** | Volume down / up in 5% steps |
| **Hold ⏯ ~0.5 s** | Switch between cover and lyrics, and stop auto-switching |
| **Hold ⏯ ~2.5 s** | Force a full token + state resync |

A single tap is **deliberately inert**, and that is what keeps the double tap
instant: with no action to hold back, there is nothing to wait 350 ms for. A
lone tap prints a hint instead of leaving you wondering whether the button
works.

**Scrubbing sends one request, not thirty.** While you hold the button the
target moves locally — the progress bar, the clock and the current lyric line
all follow it, so you see where you are about to land — and the seek is sent
once, on release. Firing per repeat would be about three blocking round trips a
second, and the scrub would stutter against its own traffic.

⏯ has three actions of its own, so it decides on **release**, by how long you
held it. While the button is down the screen shows which one is armed —
`BIRAK: SOZLER`, `BIRAK: KAPAK`, `BIRAK: SENKRON` (*birak* = let go) — along
with `PREV/NEXT: ses`, because holding ⏯ also turns the other two buttons into
a volume control. You never have to find out after the fact which one you
triggered.

Hold threshold is 500 ms. Volume changes pop up a temporary overlay on the OLED
showing the level and a bar. Not every Spotify Connect device accepts remote
volume — phones frequently refuse it — and when the API says no, the overlay
says `bu cihazda ses kontrolu yok` rather than silently doing nothing.

The **percentage in the top-right corner is the active device's volume**
(`device.volume_percent` from the API), not battery or signal strength.

Button feedback is **optimistic**: the icon flips the instant you press, and the
follow-up poll (700 ms later) confirms it. If the API rejects the command, the
icon rolls back rather than lying to you.

---

## Covers and lyrics

### What the screen does

A track change puts the **cover** up. It stays until the **first sung line
lands**, then the screen follows the **lyrics**. On a track whose first line
arrives at 0:03 that is three seconds of cover; on one with a long instrumental
intro the cover holds for the whole intro. Hold ⏯ to override the choice; the
override lasts until the next track. Tracks with no synced lyrics stay on the
cover — there is nothing to switch to, and the screen says so if you ask.

The changeover is measured against **playback position**, not wall clock, so
powering the box on mid-song goes straight to the lyrics instead of showing the
cover for a song that is already half over.

### Album art

Spotify returns three sizes; the firmware takes the smallest, which is **64×64
and about 2.5 KB**. Nothing is downscaled at the network end, and the download
happens once per track, not once per poll.

Converting it for a 1-bit panel is the interesting part. Plain thresholding
turns most covers into an unreadable blob, so the firmware uses **Atkinson
dithering**, which passes only 6/8 of the quantisation error to neighbouring
pixels. Leaving some error behind keeps large flat areas from filling with
noise, and at this size that is the whole difference between a recognisable
cover and a smudge.

The cover is drawn at **64×64 — the full height of the panel**, centred, which
is as large as a square can be here. That leaves two 30 px columns, split by
meaning rather than filled with everything: **left is where you are** (volume,
play state, elapsed, total, plus a vertical progress bar down the far edge),
**right is what is playing** (track and artist, scrolling). Side text is 4×6,
about seven characters at a time — the price of a full-height cover.

Steady-state cost is **512 bytes** for the packed bitmap. The grayscale scratch
buffer is allocated during decode and freed immediately.

### Lyrics

**Spotify has no lyrics endpoint** and never has. Projects that appear to read
lyrics from Spotify are calling undocumented internal endpoints with a scraped
session cookie: against the terms of service, and broken the moment Spotify
changes anything. This project does not do that.

Instead it queries **[lrclib.net](https://lrclib.net)** — free, open, no API key,
no rate limit. It tries an exact lookup first, then falls back to search, because
the exact lookup matches on album and duration and Spotify's metadata rarely
agrees to the second.

Coverage is real but partial. Measured against a 12-track sample of Turkish and
international music:

| Result | Count |
|--------|-------|
| Time-synced lyrics | 8 |
| Plain text only (unusable — no timestamps) | 1 |
| Nothing in the database | 3 |

So roughly **a third of tracks will have no lyrics**, more if your library is
outside the Anglophone mainstream. That is a property of the database, not a
bug, and the screen falls back to the cover rather than showing an empty pane.

The response is **scanned as it arrives off the socket** rather than parsed.
lrclib's search can return twenty matches, each carrying a full copy of both the
plain and the synced lyrics — hundreds of kilobytes. Buffering that, or letting
ArduinoJson build a tree from it, needs more memory than an ESP32 has free once
TLS is up.

Scanning also lets the firmware **hang up the moment it has what it needs**,
which turns out to matter more than the memory did. Measured against real
responses:

| Track | Full response | Downloaded before hanging up |
|-------|---------------|------------------------------|
| Duman — Her Şeyi Yak | 161 KB | 3 KB |
| Tarkan — Kuzu Kuzu | 187 KB | 3 KB |
| Radiohead — Creep | 116 KB | 2 KB |
| Sagopa Kajmer — Bir Pesimistin Gözyaşları | 60 KB | 8 KB |

So the fallback costs a few kilobytes, not a few hundred, and the buttons do not
stall noticeably on a track change.

### Why the cover is not in colour

The projects you may have seen with smooth colour album art are using a
**colour TFT** — typically an ST7789 240×240 SPI panel. A 0.96" SSD1306 is
128×64 and **1 bit**: no greys, seven times fewer pixels. Everything above is
what that panel can honestly do, not a compromised version of a colour design.

---

## How it works

```
   buttons ──► loop() ──► spotifyRequest()  ──HTTPS──►  api.spotify.com
                  │                                          │
                  │            ┌── refreshAccessToken() ──►  accounts.spotify.com
                  │            │      (only when the token is ~60 s from expiry)
                  ▼            │
              PlayerState ◄── pollPlayer()  GET /v1/me/player
                  │
                  │  track id changed?
                  ├──────────────► fetchCover()   ──►  i.scdn.co    (64×64 JPEG)
                  │                                      └► dither ─┐
                  ├──────────────► fetchLyrics()  ──►  lrclib.net   │
                  │                                      └► LRC ────┤
                  ▼                                                 ▼
              render() ──I²C──► SSD1306          coverBits[] / lyrics[]
```

* **No `delay()` in `loop()`.** Buttons are sampled every pass, so they stay
  responsive; the only blocking is the HTTP call itself.
* **Adaptive polling** — 4 s while playing, 12 s while idle, 700 ms right after
  a button press. Well inside Spotify's rate limits.
* **Local progress interpolation** — the progress bar advances from `millis()`
  between polls, so it moves smoothly instead of jumping every 4 seconds.
* **Filtered JSON parsing** — ArduinoJson's `DeserializationOption::Filter`
  extracts only the seven fields the screen draws, so the ~10 KB player payload
  never has to fit in RAM as a parsed tree.
* **One fetch per pass, never two.** The cover and the lyrics are each a
  blocking HTTP call. They are queued on a track change and drained one per
  loop iteration, so the buttons never stall for two round trips back to back.
  The cover goes first — it is what the screen shows for the first ten seconds.
* **Marquee scrolling** for titles wider than 128 px, clipped to its column so
  it cannot spill over the album art.
* **UTF-8 → ASCII folding** so Turkish and accented titles (`Şarkı`, `Öyle`)
  render on the small bitmap font instead of showing empty boxes. Set
  `FOLD_UNICODE_TO_ASCII 0` in `config.h` if you switch to a Latin-Extended
  U8g2 font.
* **The screen never lies.** Every failure mode has its own message —
  Wi-Fi down, token rejected, no active device, HTTP error with its code.

---

## Troubleshooting

| Symptom | Cause / fix |
|---------|-------------|
| OLED completely blank | Wrong I²C address. Flash `tools/I2CScanner/I2CScanner.ino`, read the address it prints, set `OLED_I2C_ADDR`. Also check VCC is on **3V3**, not 5 V. |
| `INVALID_CLIENT: Invalid redirect URI` | You registered `localhost`. It must be `http://127.0.0.1:8888/callback`, character for character. |
| `Token HATASI` / HTTP 400 | Client ID/secret mismatch, or the refresh token was revoked. Re-run `get_refresh_token.py`. |
| `aktif cihaz yok` (HTTP 204) | Nothing is playing anywhere on your account. Open Spotify and press play once. |
| Play/pause returns **403** | Free account, or the device restricts that action. Transport control requires **Premium**. |
| Board reboots randomly | You used GPIO 35/36/37. On the **N16R8** those belong to the octal PSRAM. |
| A button does nothing | 4-pin tactile switches connect in pairs — rotate it 90°. |
| `baglanti kurulamadi` + a negative code | Wi-Fi is up but the call did not complete — refused connection, TLS handshake failure, or a read timeout. Usually transient; the firmware drops the socket and retries on the next poll. |
| Lyrics never appear on a track you know has them | lrclib matches on the **first credited artist** as Spotify reports it. Remixes and features whose metadata differs from the original release often miss. |
| Compile errors on `JsonDocument` / `DeserializationOption::Filter` | You have ArduinoJson v6. This sketch needs **v7.x** — update it in Library Manager. |

---

## Security notes

* `config.h` holds your Wi-Fi password, Spotify client secret and refresh token
  **in plaintext in flash**. It's gitignored, but anyone with physical access
  and `esptool.py read_flash` can extract them. Treat the board as a secret-
  bearing device; revoke at <https://www.spotify.com/account/apps/> if you lose it.
* TLS uses `setInsecure()` — the certificate chain is not verified. Pinning
  Spotify's root CA would brick the device whenever they rotate it, and the only
  thing on the wire is a token already scoped to playback control. If you want
  verification, add `tls.setCACert(...)` and accept that you'll have to reflash
  on rotation.
* Each person who clones this repo registers **their own** Spotify app and is
  their own owner, so my Premium status has no effect on your build.

---

---

## Project

| | |
|---|---|
| [CONTRIBUTING.md](CONTRIBUTING.md) | Scope, dev setup, code style, PR process |
| [SECURITY.md](SECURITY.md) | Threat model, 90-day coordinated disclosure, accepted trade-offs |
| [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) | Contributor Covenant v2.1 |
| [CHANGELOG.md](CHANGELOG.md) | Keep a Changelog / SemVer |
| [docs/wiring.md](docs/wiring.md) | Pinout, diagram, ESP32-S3 N16R8 pin traps |
| [docs/github-hardening-checklist.md](docs/github-hardening-checklist.md) | Repo settings to enable after publishing |

### Continuous integration

CI compiles all three sketches against the real ESP32-S3 toolchain on every push,
runs a gitleaks scan over full history, and fails if `config.h` is ever tracked.

### Before your first commit

```bash
sh tools/install-hooks.sh
```

Installs a pre-commit hook that blocks a staged `config.h` or any real-looking
credential. `config.h` is already gitignored — the hook is the second layer, and
GitHub's Push Protection is the third.

## Credits

Inspired by [koenll23/ESP32-Spotify-Controller](https://github.com/koenll23/ESP32-Spotify-Controller)
(classic ESP32 + ST7735 SPI TFT). This is a rewrite for the ESP32-S3 with an
I²C SSD1306, a non-blocking main loop, and the February-2026 Spotify API rules.

MIT licensed — see [LICENSE](LICENSE).
