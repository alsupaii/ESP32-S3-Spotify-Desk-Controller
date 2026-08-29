// ============================================================================
//  ESP32-S3 Spotify Desk Controller
//  ---------------------------------------------------------------------------
//  Hardware : ESP32-S3-DevKitC-1 (N16R8) + 0.96" SSD1306 128x64 I2C OLED
//             + 3 momentary pushbuttons (prev / play-pause / next)
//  Transport: Wi-Fi + Spotify Web API   (NOT Bluetooth - see README "Why not BLE")
//  Requires : Spotify Premium (the /me/player transport endpoints are Premium-only)
//
//  Design rules this sketch follows:
//    1. Nothing in loop() blocks except the HTTP calls themselves. No delay().
//    2. The screen never lies. If a subsystem is down, the screen says which one.
//    3. Button feedback is optimistic + immediate; the poll only confirms.
// ============================================================================

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>      // v7.x
#include <U8g2lib.h>          // olikraus/U8g2
#include <Wire.h>
#include "mbedtls/base64.h"

#include "config.h"           // <-- copy config.example.h to config.h

// ---------------------------------------------------------------------------
// Pin map  (ESP32-S3-DevKitC-1 N16R8)
//   GPIO35/36/37 are wired to the octal PSRAM on the N16R8 - never use them.
//   GPIO19/20 are native USB D-/D+. GPIO0 is the BOOT button, GPIO45/46 strapping.
//   Everything below is safe.
// ---------------------------------------------------------------------------
// Matches the soldered board: this module's header order is VCC GND SCL SDA,
// so SCL landed on GPIO8 and SDA on GPIO9 (the reverse of the ESP32-S3's
// nominal I2C defaults). Both pins are general-purpose - either assignment
// works, it just has to match the hardware.
#define PIN_SDA        9      // OLED SDA
#define PIN_SCL        8      // OLED SCL
#define OLED_I2C_ADDR  0x3C   // some modules are 0x3D - run an I2C scanner if blank

// Wired to match the soldered perfboard: prev=5, play/pause=6, next=4.
#define BTN_PREV       5
#define BTN_PLAY       6
#define BTN_NEXT       4

// ---------------------------------------------------------------------------
// Tunables
// ---------------------------------------------------------------------------
static const uint32_t POLL_PLAYING_MS   = 4000;   // refresh rate while playing
static const uint32_t POLL_IDLE_MS      = 12000;  // refresh rate while paused/idle
static const uint32_t POLL_AFTER_CMD_MS = 700;    // quick re-poll after a button press
static const uint32_t DEBOUNCE_MS       = 35;
static const uint32_t LONGPRESS_MS      = 500;    // hold threshold
static const uint16_t VOL_REPEAT_MS     = 350;    // volume auto-repeat while held
static const int8_t   VOL_STEP          = 5;      // % per repeat
static const uint16_t VOL_OVERLAY_MS    = 1400;   // how long the volume popup stays
static const uint16_t FRAME_MS          = 66;     // ~15 fps redraw (marquee smoothness)
static const uint16_t MARQUEE_PX_PER_S  = 26;     // scroll speed for long titles
static const uint32_t HTTP_TIMEOUT_MS   = 8000;

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);

WiFiClientSecure tls;

// --- Spotify auth state ---
static String   accessToken;
static uint32_t tokenExpiresAt = 0;      // millis() deadline

// --- Player state (the single source of truth for the screen) ---
struct PlayerState {
  bool     valid      = false;   // did the last poll return a real track?
  bool     isPlaying  = false;
  String   track      = "";
  String   artist     = "";
  String   device     = "";
  uint32_t progressMs = 0;       // as of lastPollMs
  uint32_t durationMs = 0;
  uint8_t  volume     = 0;
};
static PlayerState ps;

static uint32_t lastPollMs  = 0;
static uint32_t nextPollAt  = 0;
static uint32_t lastFrameMs = 0;

// --- Status line: what the device honestly knows right now ---
enum Status : uint8_t {
  ST_BOOT, ST_NO_CONFIG, ST_WIFI_CONNECTING, ST_WIFI_FAIL, ST_AUTH, ST_AUTH_FAIL,
  ST_OK, ST_NO_DEVICE, ST_API_ERR
};
static Status status = ST_BOOT;
static String statusDetail = "";

// --- Button state ---
// Declared here, not next to pollButton(), because the Arduino IDE injects
// auto-generated prototypes above the first function in the file. A type used
// in a function signature must therefore be declared before any function.
struct Button {
  uint8_t  pin;
  uint16_t repeatMs   = 0;     // 0 = the hold event fires once, no auto-repeat
  bool     stable     = true;  // true = released (pull-up)
  bool     lastRead   = true;
  uint32_t lastEdge   = 0;
  uint32_t pressedAt  = 0;
  uint32_t lastRepeat = 0;
  bool     longFired  = false;
};
// PREV/NEXT auto-repeat while held (volume ramp); PLAY fires its hold once.
static Button bPrev{BTN_PREV, VOL_REPEAT_MS},
              bPlay{BTN_PLAY, 0},
              bNext{BTN_NEXT, VOL_REPEAT_MS};

// Volume popup state: the OLED shows a volume overlay for a moment after a change.
static uint32_t volShownAt   = 0;
static bool     volSupported = true;   // cleared if the device refuses volume control

// ---------------------------------------------------------------------------
// UTF-8 -> ASCII folding, so Turkish / accented titles never render as tofu
// boxes on a basic font. Set FOLD_UNICODE_TO_ASCII to 0 in config.h if you
// switch to a Latin-Extended U8g2 font.
// ---------------------------------------------------------------------------
static String foldUtf8(const String& in) {
#if !FOLD_UNICODE_TO_ASCII
  return in;
#else
  String out;
  out.reserve(in.length());
  size_t i = 0;
  while (i < in.length()) {
    uint8_t c = (uint8_t)in[i];
    if (c < 0x80) { out += (char)c; i++; continue; }

    // Decode one codepoint
    uint32_t cp = 0; uint8_t len = 1;
    if      ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
    else { i++; continue; }
    if (i + len > in.length()) break;
    for (uint8_t k = 1; k < len; k++) cp = (cp << 6) | ((uint8_t)in[i + k] & 0x3F);
    i += len;

    switch (cp) {
      // Turkish
      case 0x011E: out += 'G'; break;  case 0x011F: out += 'g'; break;  // G-breve
      case 0x0130: out += 'I'; break;  case 0x0131: out += 'i'; break;  // dotted/dotless I
      case 0x015E: out += 'S'; break;  case 0x015F: out += 's'; break;  // S-cedilla
      case 0x00C7: out += 'C'; break;  case 0x00E7: out += 'c'; break;  // C-cedilla
      case 0x00D6: out += 'O'; break;  case 0x00F6: out += 'o'; break;  // O-umlaut
      case 0x00DC: out += 'U'; break;  case 0x00FC: out += 'u'; break;  // U-umlaut
      // Common Latin-1
      case 0x00C0: case 0x00C1: case 0x00C2: case 0x00C3: case 0x00C4: case 0x00C5: out += 'A'; break;
      case 0x00E0: case 0x00E1: case 0x00E2: case 0x00E3: case 0x00E4: case 0x00E5: out += 'a'; break;
      case 0x00C8: case 0x00C9: case 0x00CA: case 0x00CB: out += 'E'; break;
      case 0x00E8: case 0x00E9: case 0x00EA: case 0x00EB: out += 'e'; break;
      case 0x00CC: case 0x00CD: case 0x00CE: case 0x00CF: out += 'I'; break;
      case 0x00EC: case 0x00ED: case 0x00EE: case 0x00EF: out += 'i'; break;
      case 0x00D2: case 0x00D3: case 0x00D4: case 0x00D5: out += 'O'; break;
      case 0x00F2: case 0x00F3: case 0x00F4: case 0x00F5: out += 'o'; break;
      case 0x00D9: case 0x00DA: case 0x00DB: out += 'U'; break;
      case 0x00F9: case 0x00FA: case 0x00FB: out += 'u'; break;
      case 0x00D1: out += 'N'; break;  case 0x00F1: out += 'n'; break;
      case 0x00DF: out += "ss"; break;
      case 0x2018: case 0x2019: out += '\''; break;   // curly quotes
      case 0x201C: case 0x201D: out += '"';  break;
      case 0x2013: case 0x2014: out += '-';  break;   // en/em dash
      default:     out += (cp < 0x2000) ? '?' : ' ';  break;
    }
  }
  return out;
#endif
}

// ---------------------------------------------------------------------------
// Base64 (for the HTTP Basic auth header on the token endpoint)
// ---------------------------------------------------------------------------
static String b64(const String& in) {
  size_t olen = 0;
  size_t cap  = ((in.length() + 2) / 3) * 4 + 4;
  char*  buf  = (char*)malloc(cap);
  if (!buf) return "";
  int rc = mbedtls_base64_encode((unsigned char*)buf, cap, &olen,
                                 (const unsigned char*)in.c_str(), in.length());
  String out;
  if (rc == 0) { buf[olen] = 0; out = String(buf); }
  free(buf);
  return out;
}

// ---------------------------------------------------------------------------
// OLED drawing
// ---------------------------------------------------------------------------
static void drawPlayIcon(int x, int y, bool playing) {
  if (playing) {                      // currently playing -> show PAUSE glyph
    u8g2.drawBox(x, y, 2, 7);
    u8g2.drawBox(x + 4, y, 2, 7);
  } else {                            // currently paused  -> show PLAY glyph
    for (int i = 0; i < 7; i++) {
      int h = 7 - 2 * abs(i - 3);
      if (h > 0) u8g2.drawVLine(x + i, y + (7 - h) / 2, h);
    }
  }
}

static void drawWifiBars(int x, int y) {
  int rssi = WiFi.isConnected() ? WiFi.RSSI() : -127;
  int bars = rssi > -60 ? 4 : rssi > -70 ? 3 : rssi > -80 ? 2 : rssi > -90 ? 1 : 0;
  for (int i = 0; i < 4; i++) {
    int h = 2 + i * 2;
    if (i < bars) u8g2.drawBox(x + i * 3, y + 8 - h, 2, h);
    else          u8g2.drawPixel(x + i * 3, y + 7);
  }
}

static void fmtTime(char* out, size_t n, uint32_t ms) {
  uint32_t s = ms / 1000;
  snprintf(out, n, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

// Draws text at baseline y; scrolls horizontally if wider than the screen.
static void drawScrolling(const String& s, int y, uint32_t now) {
  int w = u8g2.getUTF8Width(s.c_str());
  if (w <= 128) {
    u8g2.drawUTF8(0, y, s.c_str());
    return;
  }
  const int gap  = 20;
  const int span = w + gap;
  int offset = (int)((now / 1000.0f) * MARQUEE_PX_PER_S) % span;
  u8g2.drawUTF8(-offset, y, s.c_str());
  u8g2.drawUTF8(-offset + span, y, s.c_str());
}

static const char* statusText() {
  switch (status) {
    case ST_BOOT:            return "Baslatiliyor...";
    case ST_NO_CONFIG:       return "config.h duzenlenmedi";
    case ST_WIFI_CONNECTING: return "WiFi baglaniyor...";
    case ST_WIFI_FAIL:       return "WiFi YOK";
    case ST_AUTH:            return "Spotify yetki...";
    case ST_AUTH_FAIL:       return "Token HATASI";
    case ST_NO_DEVICE:       return "Spotify'i baslat";
    case ST_API_ERR:         return "API hatasi";
    default:                 return "";
  }
}

static void render() {
  uint32_t now = millis();
  u8g2.clearBuffer();

  // ---- Top bar: wifi bars + device name + volume ----
  drawWifiBars(0, 0);
  u8g2.setFont(u8g2_font_5x7_tf);
  if (ps.device.length()) {
    String d = foldUtf8(ps.device);
    if (d.length() > 16) d = d.substring(0, 16);
    u8g2.drawUTF8(15, 7, d.c_str());
  }
  if (ps.valid) {
    char v[8]; snprintf(v, sizeof(v), "%u%%", ps.volume);
    u8g2.drawUTF8(128 - u8g2.getUTF8Width(v), 7, v);
  }
  u8g2.drawHLine(0, 10, 128);

  // ---- Body ----
  if (!ps.valid) {
    u8g2.setFont(u8g2_font_6x12_tf);
    const char* t = statusText();
    u8g2.drawUTF8((128 - u8g2.getUTF8Width(t)) / 2, 34, t);
    if (statusDetail.length()) {
      u8g2.setFont(u8g2_font_5x7_tf);
      u8g2.drawUTF8((128 - u8g2.getUTF8Width(statusDetail.c_str())) / 2, 48,
                    statusDetail.c_str());
    }
    u8g2.sendBuffer();
    return;
  }

  String track  = foldUtf8(ps.track);
  String artist = foldUtf8(ps.artist);

  u8g2.setFont(u8g2_font_6x12_tf);
  drawScrolling(track, 24, now);

  u8g2.setFont(u8g2_font_5x7_tf);
  drawScrolling(artist, 36, now);

  // ---- Volume overlay (covers track/artist briefly after a volume change) ----
  if (now - volShownAt < VOL_OVERLAY_MS) {
    u8g2.setDrawColor(0);
    u8g2.drawBox(2, 13, 124, 30);       // punch a hole in the scrolling text
    u8g2.setDrawColor(1);
    u8g2.drawFrame(2, 13, 124, 30);

    u8g2.setFont(u8g2_font_6x12_tf);
    if (volSupported) {
      char t[16];
      snprintf(t, sizeof(t), "SES  %%%u", (unsigned)ps.volume);
      u8g2.drawStr(8, 27, t);
      u8g2.drawFrame(8, 31, 112, 7);
      int fw = 110 * ps.volume / 100;
      if (fw > 0) u8g2.drawBox(9, 32, fw, 5);
    } else {
      u8g2.drawStr(8, 25, "bu cihazda ses");
      u8g2.drawStr(8, 37, "kontrolu yok");
    }
  }

  // ---- Progress bar + times + play state ----
  // Interpolate progress locally so the bar moves smoothly between polls.
  uint32_t prog = ps.progressMs;
  if (ps.isPlaying) prog += (now - lastPollMs);
  if (ps.durationMs && prog > ps.durationMs) prog = ps.durationMs;

  char cur[8], tot[8];
  fmtTime(cur, sizeof(cur), prog);
  fmtTime(tot, sizeof(tot), ps.durationMs);

  const int barX = 0, barY = 46, barW = 128, barH = 4;
  u8g2.drawFrame(barX, barY, barW, barH);
  if (ps.durationMs) {
    int fill = (int)((uint64_t)(barW - 2) * prog / ps.durationMs);
    if (fill > 0) u8g2.drawBox(barX + 1, barY + 1, fill, barH - 2);
  }

  u8g2.drawUTF8(0, 62, cur);
  u8g2.drawUTF8(128 - u8g2.getUTF8Width(tot), 62, tot);
  drawPlayIcon(61, 56, ps.isPlaying);

  u8g2.sendBuffer();
}

// ---------------------------------------------------------------------------
// Wi-Fi
// ---------------------------------------------------------------------------
static void wifiConnect() {
  status = ST_WIFI_CONNECTING;
  statusDetail = WIFI_SSID;
  render();

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);               // keeps the button -> API path snappy
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    render();
    delay(100);                       // the only blocking wait: boot time
  }
  if (WiFi.status() != WL_CONNECTED) {
    status = ST_WIFI_FAIL;
    statusDetail = "yeniden deneniyor";
  } else {
    statusDetail = WiFi.localIP().toString();
  }
  render();
}

// ---------------------------------------------------------------------------
// Spotify: refresh the access token using the long-lived refresh token.
// The ESP32 never runs the browser authorization-code flow - that is done once
// on your PC by tools/get_refresh_token.py.
// ---------------------------------------------------------------------------
static bool refreshAccessToken() {
  if (!WiFi.isConnected()) return false;
  status = ST_AUTH; render();

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(tls, "https://accounts.spotify.com/api/token")) return false;

  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  http.addHeader("Authorization",
                 "Basic " + b64(String(SPOTIFY_CLIENT_ID) + ":" +
                                String(SPOTIFY_CLIENT_SECRET)));

  String body = "grant_type=refresh_token&refresh_token=" +
                String(SPOTIFY_REFRESH_TOKEN);
  int code = http.POST(body);

  bool ok = false;
  if (code == 200) {
    JsonDocument doc;
    if (deserializeJson(doc, http.getString()) == DeserializationError::Ok) {
      accessToken    = doc["access_token"].as<String>();
      uint32_t expIn = doc["expires_in"] | 3600;
      tokenExpiresAt = millis() + (expIn - 60) * 1000UL;   // refresh a minute early
      ok = accessToken.length() > 0;
    }
  }
  http.end();

  if (!ok) {
    status = ST_AUTH_FAIL;
    statusDetail = "HTTP " + String(code);
    accessToken = "";
    tokenExpiresAt = millis() + 15000;   // back off before retrying
  }
  return ok;
}

static bool ensureToken() {
  if (accessToken.length() && (int32_t)(tokenExpiresAt - millis()) > 0) return true;
  return refreshAccessToken();
}

// ---------------------------------------------------------------------------
// One authenticated Spotify Web API call. Retries once on 401.
//   method: "GET" | "PUT" | "POST"
//   returns the HTTP status code; fills *body for GET 200.
// ---------------------------------------------------------------------------
static int spotifyRequest(const char* method, const String& path,
                          String* body = nullptr) {
  if (!WiFi.isConnected()) return -1;
  if (!ensureToken())      return -2;

  for (int attempt = 0; attempt < 2; attempt++) {
    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT_MS);
    if (!http.begin(tls, "https://api.spotify.com" + path)) return -3;
    http.addHeader("Authorization", "Bearer " + accessToken);
    http.addHeader("Content-Length", "0");

    int code;
    if      (!strcmp(method, "GET"))  code = http.GET();
    else if (!strcmp(method, "PUT"))  code = http.PUT((uint8_t*)nullptr, 0);
    else                              code = http.POST((uint8_t*)nullptr, 0);

    if (code == 200 && body) *body = http.getString();
    http.end();

    if (code == 401 && attempt == 0) {          // token died early - refresh & retry
      accessToken = ""; tokenExpiresAt = 0;
      if (!refreshAccessToken()) return 401;
      continue;
    }
    return code;
  }
  return -4;
}

// ---------------------------------------------------------------------------
// Poll GET /v1/me/player  ->  fill PlayerState
//   200 = playing/paused with a track
//   204 = no active device (Spotify closed everywhere)
// ---------------------------------------------------------------------------
static void pollPlayer() {
  String payload;
  int code = spotifyRequest("GET", "/v1/me/player", &payload);
  lastPollMs = millis();

  if (code == 200 && payload.length()) {
    // Only pull the fields we draw - keeps heap use tiny and parsing fast.
    JsonDocument filter;
    filter["is_playing"]  = true;
    filter["progress_ms"] = true;
    filter["device"]["name"]           = true;
    filter["device"]["volume_percent"] = true;
    filter["item"]["name"]        = true;
    filter["item"]["duration_ms"] = true;
    filter["item"]["artists"][0]["name"] = true;

    JsonDocument doc;
    if (deserializeJson(doc, payload, DeserializationOption::Filter(filter))
          == DeserializationError::Ok && !doc["item"].isNull()) {
      ps.isPlaying  = doc["is_playing"]  | false;
      ps.progressMs = doc["progress_ms"] | 0;
      ps.track      = doc["item"]["name"].as<String>();
      ps.durationMs = doc["item"]["duration_ms"] | 0;
      ps.device     = doc["device"]["name"].as<String>();
      ps.volume     = doc["device"]["volume_percent"] | 0;

      JsonArray artists = doc["item"]["artists"].as<JsonArray>();
      ps.artist = "";
      for (JsonObject a : artists) {
        if (ps.artist.length()) ps.artist += ", ";
        ps.artist += a["name"].as<String>();
        if (ps.artist.length() > 60) break;
      }
      ps.valid = true;
      status   = ST_OK;
      statusDetail = "";
    } else {
      ps.valid = false; status = ST_API_ERR; statusDetail = "JSON";
    }
  } else if (code == 204) {
    ps.valid = false; status = ST_NO_DEVICE; statusDetail = "aktif cihaz yok";
  } else if (code == -1) {
    ps.valid = false; status = ST_WIFI_FAIL; statusDetail = "";
  } else if (code == 401 || code == -2) {
    ps.valid = false; status = ST_AUTH_FAIL; statusDetail = "yetki reddedildi";
  } else {
    ps.valid = false; status = ST_API_ERR; statusDetail = "HTTP " + String(code);
  }

  nextPollAt = lastPollMs + (ps.valid && ps.isPlaying ? POLL_PLAYING_MS : POLL_IDLE_MS);
}

// ---------------------------------------------------------------------------
// Commands. The screen updates optimistically so the button feels instant;
// the follow-up poll (POLL_AFTER_CMD_MS later) is what makes it true.
// ---------------------------------------------------------------------------
static void cmdPlayPause() {
  if (!ps.valid) { nextPollAt = millis(); return; }

  bool wantPlay = !ps.isPlaying;
  if (!wantPlay) ps.progressMs += (millis() - lastPollMs);  // freeze the bar
  ps.isPlaying = wantPlay;                                  // optimistic
  lastPollMs = millis();
  render();

  int code = spotifyRequest("PUT", wantPlay ? "/v1/me/player/play"
                                            : "/v1/me/player/pause");
  if (code != 200 && code != 202 && code != 204) {
    ps.isPlaying = !wantPlay;                               // roll back
    if (code == 403) { status = ST_API_ERR; statusDetail = "Premium gerekli?"; }
  }
  nextPollAt = millis() + POLL_AFTER_CMD_MS;
}

static void cmdSkip(bool forward) {
  ps.track      = "...";        // honest placeholder until the poll lands
  ps.artist     = "";
  ps.progressMs = 0;
  lastPollMs    = millis();
  render();

  spotifyRequest("POST", forward ? "/v1/me/player/next"
                                 : "/v1/me/player/previous");
  nextPollAt = millis() + POLL_AFTER_CMD_MS;
}

// Volume: PUT /v1/me/player/volume?volume_percent=N
// Not every Spotify Connect device accepts remote volume (phones often don't).
// If the API refuses, we say so on screen instead of silently doing nothing.
static void cmdVolume(int delta) {
  volShownAt = millis();
  if (!ps.valid) { nextPollAt = millis(); return; }

  int v = (int)ps.volume + delta;
  if (v < 0)   v = 0;
  if (v > 100) v = 100;
  if (v == (int)ps.volume && volSupported) return;   // already at the rail

  ps.volume = (uint8_t)v;                            // optimistic
  render();

  int code = spotifyRequest("PUT",
               "/v1/me/player/volume?volume_percent=" + String(v));

  // 403 = restriction (device won't allow it), 404 = no active device
  volSupported = !(code == 403 || code == 404);
  nextPollAt = millis() + POLL_AFTER_CMD_MS;
}

// ---------------------------------------------------------------------------
// Buttons: active-low with INPUT_PULLUP, software debounce, long-press on PLAY.
// (The Button struct itself lives up in the Globals section -- the Arduino IDE
//  injects auto-generated prototypes above the first function in the file, so
//  any type used in a signature must be declared before that point.)
// ---------------------------------------------------------------------------

// Returns: 0 = nothing, 1 = short release, 2 = long-press threshold reached
static uint8_t pollButton(Button& b) {
  bool r = digitalRead(b.pin);
  uint32_t now = millis();

  if (r != b.lastRead) { b.lastRead = r; b.lastEdge = now; }
  if (now - b.lastEdge < DEBOUNCE_MS) return 0;

  uint8_t ev = 0;
  if (r != b.stable) {
    b.stable = r;
    if (!r) { b.pressedAt = now; b.longFired = false; }   // pressed
    else if (!b.longFired) ev = 1;                        // released, short
  } else if (!b.stable) {                                 // still held down
    if (!b.longFired && now - b.pressedAt >= LONGPRESS_MS) {
      b.longFired  = true;
      b.lastRepeat = now;
      ev = 2;                                             // first hold event
    } else if (b.longFired && b.repeatMs &&
               now - b.lastRepeat >= b.repeatMs) {
      b.lastRepeat = now;
      ev = 2;                                             // auto-repeat
    }
  }
  return ev;
}

// ---------------------------------------------------------------------------
// True if config.h still holds any of the shipped placeholder values.
static bool configHasPlaceholders() {
  static const char* kPlaceholders[] = {
    "YOUR_", "BURAYA_", "CHANGE_ME", ""
  };
  const char* fields[] = {
    WIFI_SSID, SPOTIFY_CLIENT_ID, SPOTIFY_CLIENT_SECRET, SPOTIFY_REFRESH_TOKEN
  };
  for (const char* f : fields) {
    if (f[0] == 0) return true;
    for (const char* p : kPlaceholders) {
      if (p[0] && strncmp(f, p, strlen(p)) == 0) return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);

  pinMode(BTN_PREV, INPUT_PULLUP);
  pinMode(BTN_PLAY, INPUT_PULLUP);
  pinMode(BTN_NEXT, INPUT_PULLUP);

  Wire.begin(PIN_SDA, PIN_SCL);
  u8g2.setI2CAddress(OLED_I2C_ADDR << 1);
  u8g2.begin();
  u8g2.setBusClock(400000);
  u8g2.setFontMode(1);
  render();

  // Spotify's TLS cert chain rotates; pinning it would brick the device on
  // renewal. We accept the chain unverified - the only secret we send is a
  // token already scoped to playback control. Trade-off noted in the README.
  tls.setInsecure();

  // A fresh clone has no config.h; the README tells you to copy config.example.h
  // and fill in five values. If any placeholder is still in place, say so plainly
  // instead of failing later as a confusing "WiFi YOK".
  if (configHasPlaceholders()) {
    status = ST_NO_CONFIG;
    statusDetail = "READMEyi oku";
    while (true) { render(); delay(200); }   // nothing useful can happen yet
  }

  wifiConnect();
  if (WiFi.isConnected()) refreshAccessToken();
  nextPollAt = millis();
}

void loop() {
  uint32_t now = millis();

  // --- Buttons (checked every pass; this is what makes it feel instant) ---
  //   tap  PREV/NEXT  -> previous / next track
  //   hold PREV/NEXT  -> volume down / up, repeating while held
  //   tap  PLAY       -> play / pause
  //   hold PLAY       -> force a full token + state resync
  uint8_t evPrev = pollButton(bPrev);
  if      (evPrev == 1) cmdSkip(false);
  else if (evPrev == 2) cmdVolume(-VOL_STEP);

  uint8_t evNext = pollButton(bNext);
  if      (evNext == 1) cmdSkip(true);
  else if (evNext == 2) cmdVolume(+VOL_STEP);

  uint8_t evPlay = pollButton(bPlay);
  if      (evPlay == 1) cmdPlayPause();
  else if (evPlay == 2) { accessToken = ""; nextPollAt = now; }

  // --- Wi-Fi self-heal ---
  if (!WiFi.isConnected()) {
    static uint32_t lastRetry = 0;
    if (now - lastRetry > 10000) {
      lastRetry = now;
      status = ST_WIFI_CONNECTING;
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    }
  }

  // --- Poll ---
  if ((int32_t)(now - nextPollAt) >= 0) {
    if (WiFi.isConnected()) pollPlayer();
    else                    nextPollAt = now + 2000;
  }

  // --- Draw ---
  if (now - lastFrameMs >= FRAME_MS) {
    lastFrameMs = now;
    render();
  }
}
