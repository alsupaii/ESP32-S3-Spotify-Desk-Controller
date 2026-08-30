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
#include <TJpg_Decoder.h>     // Bodmer/TJpg_Decoder - album art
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
static const uint16_t VOL_REPEAT_MS     = 350;    // (kept: chord volume repeat)
static const uint16_t DOUBLETAP_MS      = 350;    // window for the second tap
static const uint16_t SEEK_REPEAT_MS    = 300;    // scrub step rate while held
static const int32_t  SEEK_STEP_MS      = 10000;  // 10 s per scrub step
static const int8_t   VOL_STEP          = 5;      // % per repeat
static const uint16_t VOL_OVERLAY_MS    = 1400;   // how long the volume popup stays
static const uint16_t FRAME_MS          = 66;     // ~15 fps redraw (marquee smoothness)
static const uint16_t MARQUEE_PX_PER_S  = 26;     // scroll speed for long titles
static const uint32_t HTTP_TIMEOUT_MS   = 8000;

// --- Album art ---
static const uint8_t  COVER_PX          = 64;     // full panel height (64x64 = 512 bytes)
static const uint16_t JPEG_MAX_BYTES    = 8192;   // Spotify's 64x64 art is ~2.5 KB

// --- Lyrics (lrclib.net) ---
// Sized for the worst case measured against real tracks: a dense rap verse ran
// 93 lines. Anything past the cap is dropped, not truncated mid-song, so the
// screen simply stops following rather than showing the wrong line.
static const uint8_t  LYRIC_MAX_LINES   = 96;
static const uint8_t  LYRIC_MAX_CHARS   = 44;     // ~2 rows of 21 chars

// --- View switching ---
// The cover shows from a track change until the first sung line lands, then the
// screen follows the lyrics. Measured against playback position, not wall clock,
// so tuning in mid-song goes straight to the words.
static const uint32_t RESYNC_HOLD_MS    = 2500;   // PLAY held this long = resync
static const uint16_t HINT_MS           = 900;    // "released: X" confirmation

// How long the buttons must be quiet before a cover/lyrics download may start.
// Skipping through tracks queues a fetch per track; without this gate each one
// blocks the next button press behind a TLS round trip.
static const uint16_t FETCH_QUIET_MS    = 700;
static const uint32_t MEDIA_TIMEOUT_MS  = 4000;   // shorter than the API's 8 s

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
  String   album      = "";      // lrclib matches on album too
  String   device     = "";
  String   trackId    = "";      // Spotify track id - how we notice a change
  String   artUrl     = "";      // smallest album image (64x64, ~2.5 KB)
  uint32_t progressMs = 0;       // as of lastPollMs
  uint32_t durationMs = 0;
  uint8_t  volume     = 0;
};
static PlayerState ps;

// --- Album art -------------------------------------------------------------
// One 1-bit bitmap in XBM order, ready to hand straight to u8g2.drawXBM().
// 64x64 = 512 bytes, matching both the panel height and the size Spotify
// already serves. The grayscale scratch buffer is malloc'd only while decoding
// and freed immediately, so the steady-state cost really is 512 bytes.
static uint8_t coverBits[(COVER_PX / 8) * COVER_PX];
static bool    coverValid   = false;
static String  coverForId   = "";      // which track this bitmap belongs to

// --- Lyrics ----------------------------------------------------------------
struct LyricLine {
  uint32_t t;                          // ms into the track
  char     s[LYRIC_MAX_CHARS];
};
static LyricLine lyrics[LYRIC_MAX_LINES];
static uint8_t   lyricCount   = 0;
static String    lyricsForId  = "";

enum LyricState : uint8_t {
  LY_UNKNOWN,   // not looked up yet
  LY_NONE,      // looked up, this track has no time-synced lyrics
  LY_READY      // lyrics[] is populated
};
static LyricState lyricState = LY_UNKNOWN;

// --- View ------------------------------------------------------------------
enum View : uint8_t { VIEW_COVER, VIEW_LYRICS };
static View     view       = VIEW_COVER;
static bool     viewLocked = false;    // set when the user picks a view by hand
static uint32_t hintShownAt = 0;
static const char* hintText = "";

// --- Scrubbing -------------------------------------------------------------
// Holding PREV/NEXT moves a local target, and only the release sends one seek.
// Firing a request per repeat would be ~3 API calls a second, each of them a
// blocking round trip - the scrub would stutter against its own traffic.
static bool    seeking      = false;
static int32_t seekTargetMs = 0;

// True when PREV/NEXT was used as a volume chord while PLAY was held down, so
// releasing PLAY does not also fire its own action.
static bool playChordUsed = false;

static uint32_t tapPrevAt = 0, tapNextAt = 0;

// Work queued after a track change. Each item costs one blocking HTTP call, so
// we do at most one per loop pass - the same stall the player poll already has,
// never two back to back.
static bool needCover  = false;
static bool needLyrics = false;

static uint32_t lastPollMs   = 0;
static uint32_t nextPollAt   = 0;
static uint32_t lastFrameMs  = 0;
static uint32_t lastButtonMs = 0;   // last moment any button was physically down

// --- Status line: what the device honestly knows right now ---
enum Status : uint8_t {
  ST_BOOT, ST_NO_CONFIG, ST_WIFI_CONNECTING, ST_WIFI_FAIL, ST_AUTH, ST_AUTH_FAIL,
  ST_OK, ST_NO_DEVICE, ST_API_ERR, ST_NET_ERR
};

// spotifyRequest() sentinels. Deliberately far from zero: HTTPClient's own
// failures are -1..-11, and -1 in particular is CONNECTION_REFUSED. Sharing
// that range meant a refused TLS connection surfaced on the OLED as "WiFi YOK"
// while the Wi-Fi was perfectly fine - the screen lying about which subsystem
// had failed, which is the one thing this project is not allowed to do.
static const int REQ_NO_WIFI  = -100;
static const int REQ_NO_TOKEN = -101;
static const int REQ_BEGIN    = -102;
static const int REQ_RETRIES  = -103;
static Status status = ST_BOOT;
static String statusDetail = "";

// --- Button state ---
// Declared here, not next to pollButton(), because the Arduino IDE injects
// auto-generated prototypes above the first function in the file. A type used
// in a function signature must therefore be declared before any function.
struct Button {
  uint8_t  pin;
  uint16_t repeatMs     = 0;   // 0 = the hold event fires once, no auto-repeat
  bool     actOnRelease = false; // true = one hold action chosen by hold length
  bool     stable       = true;  // true = released (pull-up)
  bool     lastRead     = true;
  uint32_t lastEdge     = 0;
  uint32_t pressedAt    = 0;
  uint32_t lastRepeat   = 0;
  uint32_t heldMs       = 0;   // filled in on release
  bool     longFired    = false;
};
// PREV/NEXT auto-repeat while held (volume ramp).
// PLAY is different: it has three actions, told apart by how long you hold it,
// so it can only decide on release. Meanwhile the screen shows what letting go
// will do - you never have to guess which one you are about to trigger.
static Button bPrev{BTN_PREV, SEEK_REPEAT_MS, false},
              bPlay{BTN_PLAY, 0,              true},
              bNext{BTN_NEXT, SEEK_REPEAT_MS, false};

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
  uint32_t m = s / 60;
  if (m > 999) m = 999;      // bounded field width - nothing playable is longer
  snprintf(out, n, "%u:%02u", (unsigned)m, (unsigned)(s % 60));
}

// Draws text at baseline y, scrolling horizontally if it is wider than its
// column. Beside the album art that column is 76 px rather than the full 128,
// and the text must not spill over the cover - hence the clip window.
static void drawScrollingIn(const String& s, int x, int y, int w, uint32_t now) {
  int tw = u8g2.getUTF8Width(s.c_str());
  if (tw <= w) { u8g2.drawUTF8(x, y, s.c_str()); return; }

  u8g2.setClipWindow(x, y - 12, x + w, y + 3);
  const int gap  = 16;
  const int span = tw + gap;
  int offset = (int)((now / 1000.0f) * MARQUEE_PX_PER_S) % span;
  u8g2.drawUTF8(x - offset, y, s.c_str());
  u8g2.drawUTF8(x - offset + span, y, s.c_str());
  u8g2.setMaxClipWindow();
}

// Breaks one lyric line onto up to two rows at a word boundary. Returns the
// number of rows used. Falls back to a hard cut only when a single word is
// wider than the screen.
static uint8_t wrapTwo(const String& s, int maxW, String& a, String& b) {
  if (u8g2.getUTF8Width(s.c_str()) <= maxW) { a = s; b = ""; return 1; }

  int cut = -1;
  for (int i = 0; i < (int)s.length(); i++) {
    if (s[i] != ' ') continue;
    if (u8g2.getUTF8Width(s.substring(0, i).c_str()) <= maxW) cut = i;
    else break;
  }
  if (cut < 0) {                                   // one very long word
    int i = s.length();
    while (i > 1 && u8g2.getUTF8Width(s.substring(0, i).c_str()) > maxW) i--;
    cut = i;
    a = s.substring(0, cut);
    b = s.substring(cut);
  } else {
    a = s.substring(0, cut);
    b = s.substring(cut + 1);
  }
  return 2;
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
    case ST_NET_ERR:         return "baglanti kurulamadi";
    default:                 return "";
  }
}

// How long PLAY has been held right now, or 0 if it is not down. Defined here,
// above the drawing code that reads it, rather than beside pollButton() further
// down - a forward reference would rely on the IDE's injected prototypes, and
// that is exactly the trap that broke this sketch once already.
static uint32_t playHeldMs() {
  if (bPlay.stable) return 0;                   // not pressed
  return millis() - bPlay.pressedAt;
}

// Raw read of all three buttons, bypassing the debounce state machines.
//
// A download cannot poll the buttons properly - dispatching a command from
// inside an HTTP call would re-enter the network stack - but it can notice that
// a finger has gone down and get out of the way. That turns a two-second stall
// into a press that lands immediately, with the download simply re-queued.
static bool anyButtonDown() {
  return !digitalRead(BTN_PREV) || !digitalRead(BTN_PLAY) || !digitalRead(BTN_NEXT);
}

// Set when a fetch gave up because a button went down; the caller re-queues.
static bool fetchAborted = false;

static bool abortFetch() {
  if (!anyButtonDown()) return false;
  fetchAborted = true;
  return true;
}

// Playback position right now, interpolated between polls. Everything that
// has to stay in step with the music - the progress bar, which lyric line is
// lit, when the cover hands over - reads the clock through this one function.
static uint32_t nowProgressMs() {
  // While scrubbing the whole screen follows the target, not the music: the
  // bar, the clock and the lyric line all jump with it, so you can see where
  // you are about to land instead of guessing.
  if (seeking) return (uint32_t)(seekTargetMs < 0 ? 0 : seekTargetMs);

  uint32_t p = ps.progressMs;
  if (ps.isPlaying) p += (millis() - lastPollMs);
  if (ps.durationMs && p > ps.durationMs) p = ps.durationMs;
  return p;
}

// Index of the lyric line that should be lit, or -1 during the intro.
static int currentLyricIdx() {
  if (lyricState != LY_READY || lyricCount == 0) return -1;
  if (lyricsForId != ps.trackId) return -1;   // words belong to another song
  uint32_t p = nowProgressMs();
  int idx = -1;
  for (uint8_t i = 0; i < lyricCount; i++) {
    if (lyrics[i].t <= p) idx = (int)i;
    else break;
  }
  return idx;
}

// When the cover gives way to the lyrics: exactly when the first sung line
// lands, no sooner and no later.
//
// This used to enforce a 10 s floor. That was wrong, and wrong in the worst
// direction: on a track whose first line arrives at 0:03 the floor held the
// cover over the opening words - the moment the lyrics are most wanted. A long
// instrumental intro still shows the cover for as long as it lasts, because
// that falls out of the first timestamp on its own.
static uint32_t coverHoldUntil() {
  if (lyricState == LY_READY && lyricCount) return lyrics[0].t;
  return 0;
}

// Auto-switch, unless the user has picked a view by hand for this track.
static void updateView() {
  if (viewLocked || !ps.valid) return;
  if (lyricState == LY_READY) {
    view = (nowProgressMs() >= coverHoldUntil()) ? VIEW_LYRICS : VIEW_COVER;
  } else {
    view = VIEW_COVER;                 // no synced lyrics: nothing to switch to
  }
}

// ---------------------------------------------------------------------------
// Screen pieces
// ---------------------------------------------------------------------------
static void drawProgressStrip(int y) {
  uint32_t prog = nowProgressMs();
  u8g2.drawFrame(0, y, 128, 4);
  if (ps.durationMs) {
    int fill = (int)((uint64_t)126 * prog / ps.durationMs);
    if (fill > 0) u8g2.drawBox(1, y + 1, fill, 2);
  }
}

// Cover view: the art as large as the panel allows - 64x64, the full height,
// centred. That leaves two narrow columns, and they are split by meaning rather
// than crammed with everything:
//
//   far left   a vertical progress bar, using otherwise dead pixels
//   left       where you are: volume, play state, elapsed, total
//   right      what it is: track and artist, scrolling
//
// The side text is 4x6 - about seven characters at a time. That is the price of
// a full-height cover, and it is the trade the cover is worth.
static void renderCover(uint32_t now) {
  const int COVER_X = 32;                 // (128 - 64) / 2
  const int LX = 4;                       // left column (no clip: nothing in it
                                          //   is ever wider than 26 px)
  const int RX = 98, RW = 30;             // right column

  // --- the cover itself ---
  if (coverValid && coverForId == ps.trackId) {
    u8g2.drawXBM(COVER_X, 0, COVER_PX, COVER_PX, coverBits);
  } else {
    u8g2.drawFrame(COVER_X, 0, COVER_PX, COVER_PX);
    u8g2.setFont(u8g2_font_5x7_tf);
    const char* second = needCover ? "geliyor" : "yok";
    u8g2.drawUTF8(COVER_X + (COVER_PX - u8g2.getUTF8Width("kapak")) / 2, 29, "kapak");
    u8g2.drawUTF8(COVER_X + (COVER_PX - u8g2.getUTF8Width(second)) / 2, 39, second);
  }

  // --- far left: progress as a vertical bar, filling downward ---
  u8g2.drawFrame(0, 0, 3, 64);
  if (ps.durationMs) {
    int fill = (int)((uint64_t)62 * nowProgressMs() / ps.durationMs);
    if (fill > 0) u8g2.drawBox(1, 1, 1, fill);
  }

  // --- left column: where you are ---
  u8g2.setFont(u8g2_font_4x6_tf);
  char buf[10];
  snprintf(buf, sizeof(buf), "%%%u", (unsigned)ps.volume);
  u8g2.drawUTF8(LX, 6, buf);

  drawPlayIcon(LX + 8, 20, ps.isPlaying);

  fmtTime(buf, sizeof(buf), nowProgressMs());
  u8g2.drawUTF8(LX, 50, buf);
  fmtTime(buf, sizeof(buf), ps.durationMs);
  u8g2.drawUTF8(LX, 58, buf);

  // --- right column: what it is ---
  drawScrollingIn(foldUtf8(ps.track),  RX, 26, RW, now);
  drawScrollingIn(foldUtf8(ps.artist), RX, 36, RW, now);
  if (WiFi.isConnected()) drawWifiBars(RX + 9, 52);
}

// Lyrics take the whole width: previous line small, current line large across
// up to two rows, next line small. Small type reads as quieter on a 1-bit
// panel - there is no dimming to fall back on.
static void renderLyrics(uint32_t now) {
  int idx = currentLyricIdx();

  u8g2.setFont(u8g2_font_5x7_tf);
  if (idx > 0) u8g2.drawUTF8(2, 8, foldUtf8(String(lyrics[idx - 1].s)).c_str());
  u8g2.drawHLine(0, 12, 128);

  u8g2.setFont(u8g2_font_6x12_tf);
  if (idx < 0) {
    // Intro: the first line has not landed yet. Show what is playing.
    u8g2.setFont(u8g2_font_5x7_tf);
    String t = foldUtf8(ps.track);
    drawScrollingIn(t, 2, 26, 124, now);
    u8g2.drawUTF8(2, 38, foldUtf8(ps.artist).c_str());
  } else {
    String a, b;
    uint8_t rows = wrapTwo(foldUtf8(String(lyrics[idx].s)), 124, a, b);
    if (rows == 1) {
      u8g2.drawUTF8(2, 33, a.c_str());
    } else {
      u8g2.drawUTF8(2, 27, a.c_str());
      u8g2.drawUTF8(2, 39, b.c_str());
    }
  }

  u8g2.drawHLine(0, 44, 128);
  u8g2.setFont(u8g2_font_5x7_tf);
  if (idx + 1 < (int)lyricCount)
    u8g2.drawUTF8(2, 53, foldUtf8(String(lyrics[idx + 1].s)).c_str());

  drawProgressStrip(59);
}

// While PLAY is held, announce what letting go will do, and what the other two
// buttons mean for as long as it is down. The user should never have to
// discover which of the three actions they triggered after the fact.
static void drawHoldHint(uint32_t now) {
  const char* msg  = nullptr;
  const char* msg2 = nullptr;
  uint32_t held = playHeldMs();

  if (held >= RESYNC_HOLD_MS)    { msg = "BIRAK: SENKRON"; msg2 = "PREV/NEXT: ses"; }
  else if (held >= LONGPRESS_MS) { msg = (view == VIEW_LYRICS) ? "BIRAK: KAPAK"
                                                               : "BIRAK: SOZLER";
                                   msg2 = "PREV/NEXT: ses"; }
  else if (held > 0)             { msg = "PREV/NEXT: ses"; }
  else if (now - hintShownAt < HINT_MS && hintText[0]) msg = hintText;

  if (!msg) return;

  u8g2.setFont(u8g2_font_5x7_tf);
  int w = u8g2.getUTF8Width(msg);
  if (msg2) { int w2 = u8g2.getUTF8Width(msg2); if (w2 > w) w = w2; }
  w += 8;
  int h = msg2 ? 24 : 14;
  int x = (128 - w) / 2, y = msg2 ? 20 : 25;

  u8g2.setDrawColor(0); u8g2.drawBox(x, y, w, h);
  u8g2.setDrawColor(1); u8g2.drawFrame(x, y, w, h);
  u8g2.drawUTF8(x + 4, y + 10, msg);
  if (msg2) u8g2.drawUTF8(x + 4, y + 20, msg2);
}

// Scrub overlay: where the release will land, and how far that is from here.
// Without the delta you are reading an absolute time with nothing to compare
// it to, which is exactly the moment you overshoot.
static void drawSeekOverlay() {
  char target[10], delta[14];
  fmtTime(target, sizeof(target), (uint32_t)seekTargetMs);

  int32_t base = (int32_t)ps.progressMs;
  if (ps.isPlaying) base += (int32_t)(millis() - lastPollMs);
  int32_t d = (seekTargetMs - base) / 1000;
  snprintf(delta, sizeof(delta), "%+ld sn", (long)d);

  const int w = 74, x = (128 - w) / 2, y = 18;
  u8g2.setDrawColor(0); u8g2.drawBox(x, y, w, 28);
  u8g2.setDrawColor(1); u8g2.drawFrame(x, y, w, 28);

  u8g2.setFont(u8g2_font_6x12_tf);
  u8g2.drawUTF8(x + (w - u8g2.getUTF8Width(target)) / 2, y + 13, target);
  u8g2.setFont(u8g2_font_5x7_tf);
  u8g2.drawUTF8(x + (w - u8g2.getUTF8Width(delta)) / 2, y + 24, delta);
}

static void drawVolumeOverlay() {
  u8g2.setDrawColor(0);
  u8g2.drawBox(2, 13, 124, 30);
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

static void render() {
  uint32_t now = millis();
  updateView();
  u8g2.clearBuffer();

  if (!ps.valid) {
    // Nothing is playing, or a subsystem is down. Name it.
    drawWifiBars(0, 0);
    u8g2.drawHLine(0, 10, 128);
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

  if (view == VIEW_LYRICS) renderLyrics(now);
  else                     renderCover(now);

  if (seeking)                           drawSeekOverlay();
  else if (now - volShownAt < VOL_OVERLAY_MS) drawVolumeOverlay();
  drawHoldHint(now);

  u8g2.sendBuffer();
}

// ---------------------------------------------------------------------------
// Album art and lyrics
//
// Both are fetched once per track change, never on the regular poll. Each one
// is a single blocking HTTP call - the same kind of stall pollPlayer() already
// has - and loop() runs at most one of them per pass so two never land back
// to back and make the buttons feel stuck.
// ---------------------------------------------------------------------------

static String urlEncode(const String& s) {
  static const char* hex = "0123456789ABCDEF";
  String out;
  out.reserve(s.length() * 3);
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = (uint8_t)s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else {
      out += '%'; out += hex[c >> 4]; out += hex[c & 0x0F];
    }
  }
  return out;
}

// Streams a response into a caller-owned buffer. Returns bytes read, or 0.
static size_t httpGetBytes(const String& url, uint8_t* buf, size_t maxLen,
                           const char* userAgent = nullptr) {
  if (!WiFi.isConnected()) return 0;

  // Its own TLS client, not the shared one the Spotify calls use. Cycling a
  // single WiFiClientSecure between api.spotify.com, i.scdn.co and lrclib.net
  // forces a fresh handshake every time anyway, and leaves the next Spotify
  // call fighting for a socket that just talked to somebody else.
  WiFiClientSecure mtls;
  mtls.setInsecure();

  HTTPClient http;
  http.setTimeout(MEDIA_TIMEOUT_MS);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!http.begin(mtls, url)) return 0;
  if (userAgent) http.setUserAgent(userAgent);

  int code = http.GET();
  if (code != 200) { http.end(); return 0; }

  int      declared = http.getSize();
  WiFiClient* strm  = http.getStreamPtr();
  size_t   got      = 0;
  uint32_t lastData = millis();

  while (http.connected() && got < maxLen &&
         (declared < 0 || got < (size_t)declared)) {
    size_t avail = strm->available();
    if (avail) {
      size_t want = maxLen - got;
      if (avail < want) want = avail;
      int r = strm->readBytes(buf + got, want);
      if (r <= 0) break;
      got += r;
      lastData = millis();
    } else if (millis() - lastData > MEDIA_TIMEOUT_MS || abortFetch()) {
      break;
    } else {
      delay(1);          // inside a call that already blocks; not in loop()
    }
  }
  http.end();
  return got;
}

// --- Album art -------------------------------------------------------------

static uint8_t* gGray = nullptr;      // 64x64 scratch, live only during decode

// TJpg_Decoder hands back RGB565 blocks; we keep luminance only.
static bool jpegToGray(int16_t x, int16_t y, uint16_t w, uint16_t h,
                       uint16_t* bmp) {
  if (!gGray) return false;
  for (uint16_t j = 0; j < h; j++) {
    int Y = y + j;
    if (Y < 0 || Y >= 64) continue;
    for (uint16_t i = 0; i < w; i++) {
      int X = x + i;
      if (X < 0 || X >= 64) continue;
      uint16_t c = bmp[j * w + i];
      uint16_t r = ((c >> 11) & 0x1F) * 255 / 31;
      uint16_t g = ((c >> 5)  & 0x3F) * 255 / 63;
      uint16_t b = ( c        & 0x1F) * 255 / 31;
      gGray[Y * 64 + X] = (uint8_t)((r * 30 + g * 59 + b * 11) / 100);
    }
  }
  return true;
}

// Box-resample 64x64 -> COVER_PX, then Atkinson-dither to 1 bit.
//
// Atkinson rather than Floyd-Steinberg on purpose: it pushes only 6/8 of the
// error onward, which keeps large flat areas from filling with noise. On a
// 48 px square that difference is the whole reason a cover stays recognisable.
static void ditherIntoCover(const uint8_t* src64) {
  const int N = COVER_PX;
  static int16_t buf[COVER_PX * COVER_PX];

  // 64 -> 48 is not an integer ratio, so each destination pixel averages the
  // source rectangle it actually covers rather than sampling one pixel.
  for (int y = 0; y < N; y++) {
    for (int x = 0; x < N; x++) {
      int sx0 = x * 64 / N, sx1 = (x + 1) * 64 / N;
      int sy0 = y * 64 / N, sy1 = (y + 1) * 64 / N;
      if (sx1 <= sx0) sx1 = sx0 + 1;
      if (sy1 <= sy0) sy1 = sy0 + 1;
      uint32_t sum = 0; uint16_t n = 0;
      for (int sy = sy0; sy < sy1 && sy < 64; sy++)
        for (int sx = sx0; sx < sx1 && sx < 64; sx++) { sum += src64[sy * 64 + sx]; n++; }
      buf[y * N + x] = n ? (int16_t)(sum / n) : 0;
    }
  }

  memset(coverBits, 0, sizeof(coverBits));
  for (int y = 0; y < N; y++) {
    for (int x = 0; x < N; x++) {
      int16_t old = buf[y * N + x];
      int16_t nw  = (old > 127) ? 255 : 0;
      buf[y * N + x] = nw;
      int16_t err = (int16_t)((old - nw) / 8);

      static const int8_t dx[6] = { 1, 2, -1, 0, 1, 0 };
      static const int8_t dy[6] = { 0, 0,  1, 1, 1, 2 };
      for (int k = 0; k < 6; k++) {
        int nx = x + dx[k], ny = y + dy[k];
        if (nx < 0 || nx >= N || ny < 0 || ny >= N) continue;
        int16_t v = buf[ny * N + nx] + err;
        buf[ny * N + nx] = v < 0 ? 0 : (v > 255 ? 255 : v);
      }
      // XBM packs least-significant bit leftmost. A lit pixel = bright here,
      // so a dark cover stays dark instead of glowing as a negative.
      if (nw) coverBits[y * (N / 8) + (x >> 3)] |= (1 << (x & 7));
    }
  }
}

static void fetchCover() {
  fetchAborted = false;
  coverValid   = false;
  coverForId   = ps.trackId;
  if (!ps.artUrl.length()) { needCover = false; return; }

  uint8_t* jpg = (uint8_t*)malloc(JPEG_MAX_BYTES);
  if (!jpg) return;                       // out of memory: leave it queued
  size_t len = httpGetBytes(ps.artUrl, jpg, JPEG_MAX_BYTES);

  // A button went down mid-download. Drop it and stay queued: the press is
  // worth more than the picture, and the picture costs 2.5 KB to try again.
  if (fetchAborted) { free(jpg); return; }

  needCover = false;
  if (len < 128) { free(jpg); return; }

  gGray = (uint8_t*)malloc(64 * 64);
  if (!gGray) { free(jpg); return; }
  memset(gGray, 0, 64 * 64);

  TJpgDec.setJpgScale(1);
  TJpgDec.setSwapBytes(false);
  TJpgDec.setCallback(jpegToGray);
  JRESULT rc = TJpgDec.drawJpg(0, 0, jpg, len);

  if (rc == JDR_OK) { ditherIntoCover(gGray); coverValid = true; }

  free(gGray); gGray = nullptr;
  free(jpg);
}

// --- Lyrics ----------------------------------------------------------------

// One LRC line: "[mm:ss.xx] text". Anything whose bracket does not hold a pure
// numeric minute field is a metadata tag ([ar:...], [length:...]) and is skipped.
static bool parseLrcStamp(const String& tag, uint32_t* outMs) {
  int colon = tag.indexOf(':');
  if (colon <= 0) return false;
  for (int i = 0; i < colon; i++) if (!isdigit((uint8_t)tag[i])) return false;
  uint32_t mm = (uint32_t)tag.substring(0, colon).toInt();
  float    ss = tag.substring(colon + 1).toFloat();
  if (ss < 0 || ss >= 60.0f) return false;
  *outMs = mm * 60000UL + (uint32_t)(ss * 1000.0f);
  return true;
}

static void parseLrc(const String& lrc) {
  lyricCount = 0;
  int i = 0;
  while (i < (int)lrc.length() && lyricCount < LYRIC_MAX_LINES) {
    int nl = lrc.indexOf('\n', i);
    String line = (nl < 0) ? lrc.substring(i) : lrc.substring(i, nl);
    i = (nl < 0) ? lrc.length() : nl + 1;
    line.trim();
    if (line.length() < 4 || line[0] != '[') continue;

    int rb = line.indexOf(']');
    if (rb < 1) continue;
    uint32_t ms;
    if (!parseLrcStamp(line.substring(1, rb), &ms)) continue;

    int last = line.lastIndexOf(']');          // "[t1][t2]text" -> take the text
    String text = line.substring(last + 1);
    text.trim();

    lyrics[lyricCount].t = ms;
    strncpy(lyrics[lyricCount].s, text.c_str(), LYRIC_MAX_CHARS - 1);
    lyrics[lyricCount].s[LYRIC_MAX_CHARS - 1] = '\0';
    lyricCount++;
  }
}

// lrclib.net: free, no API key, no rate limit. Its own docs ask callers to
// identify themselves, so we send a real User-Agent.
static const char* LRC_UA =
  "ESP32-S3-Spotify-Desk-Controller/1.1 "
  "(+https://github.com/alsupaii/ESP32-S3-Spotify-Desk-Controller)";

// Pulls the first non-null "syncedLyrics" value straight off the socket.
//
// Deliberately not a JSON parse. lrclib's /api/search can return twenty
// matches, each carrying a full copy of the plain *and* synced lyrics -
// hundreds of kilobytes. Buffering that, or letting ArduinoJson build a tree
// from it, needs more memory than an ESP32 has free once TLS is up. Scanning
// the stream costs one string, whatever the response size.
static bool streamFindSynced(Stream& s, String& out) {
  static const char KEY[] = "\"syncedLyrics\":";
  const uint8_t KLEN = sizeof(KEY) - 1;
  const size_t  CAP  = 8192;

  uint8_t  matched  = 0;
  uint32_t lastData = millis();

  for (;;) {
    if (!s.available()) {
      if (millis() - lastData > MEDIA_TIMEOUT_MS || abortFetch()) return false;
      delay(1);
      continue;
    }
    lastData = millis();
    int ci = s.read();
    if (ci < 0) return false;
    char c = (char)ci;

    if (matched < KLEN) {                       // still hunting for the key
      if (c == KEY[matched])      matched++;
      else if (c == KEY[0])       matched = 1;
      else                        matched = 0;
      continue;
    }
    if (c != '"') { matched = 0; continue; }    // value was null - keep looking

    out = "";
    out.reserve(4096);
    bool esc = false;
    for (;;) {
      if (!s.available()) {
        if (millis() - lastData > MEDIA_TIMEOUT_MS || abortFetch()) break;
        delay(1);
        continue;
      }
      lastData = millis();
      int vi = s.read();
      if (vi < 0) break;
      char v = (char)vi;

      if (esc) {
        switch (v) {
          case 'n': out += '\n'; break;
          case 't': out += ' ';  break;
          case 'u': for (int k = 0; k < 4; k++) s.read(); out += '?'; break;
          default:  out += v;    break;
        }
        esc = false;
      } else if (v == '\\') {
        esc = true;
      } else if (v == '"') {
        break;
      } else {
        out += v;
      }
      if (out.length() >= CAP) break;
    }
    return out.length() > 8;
  }
}

static bool lyricsFromUrl(const String& url) {
  if (!WiFi.isConnected()) return false;

  WiFiClientSecure mtls;
  mtls.setInsecure();

  HTTPClient http;
  http.setTimeout(MEDIA_TIMEOUT_MS);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!http.begin(mtls, url)) return false;
  http.setUserAgent(LRC_UA);

  if (http.GET() != 200) { http.end(); return false; }

  String lrc;
  bool found = streamFindSynced(*http.getStreamPtr(), lrc);
  http.end();
  if (!found) return false;

  parseLrc(lrc);
  return lyricCount > 0;
}

static void fetchLyrics() {
  fetchAborted = false;
  lyricCount   = 0;
  lyricsForId  = ps.trackId;
  if (!ps.track.length() || !ps.artist.length()) {
    needLyrics = false; lyricState = LY_NONE; return;
  }

  // Only the first credited artist - lrclib matches on that, and a "A, B, C"
  // string sends an exact lookup straight to a miss.
  String artist = ps.artist;
  int comma = artist.indexOf(',');
  if (comma > 0) artist = artist.substring(0, comma);

  // 1) Exact lookup. Small response, and the right answer when it hits.
  bool ok = lyricsFromUrl(
      "https://lrclib.net/api/get?artist_name=" + urlEncode(artist) +
      "&track_name=" + urlEncode(ps.track) +
      "&album_name=" + urlEncode(ps.album) +
      "&duration="   + String(ps.durationMs / 1000));

  // 2) Fall back to search. Measured over a 12-track sample, this is what
  //    lifts coverage from "often misses" to 8/12: the exact lookup is strict
  //    about album and duration, and Spotify's metadata rarely agrees with
  //    lrclib's to the second.
  if (!ok) {
    ok = lyricsFromUrl(
        "https://lrclib.net/api/search?artist_name=" + urlEncode(artist) +
        "&track_name=" + urlEncode(ps.track));
  }

  if (fetchAborted && !ok) return;        // interrupted: stay queued, stay unknown

  needLyrics = false;
  lyricState = ok ? LY_READY : LY_NONE;
}

// Called when pollPlayer() sees a different track id. Everything tied to the
// old song is dropped at once, so the screen can never pair one song's cover
// with another song's words.
static void clearTrackMedia() {
  coverValid  = false;
  coverForId  = "";
  lyricCount  = 0;
  lyricsForId = "";
  lyricState  = LY_UNKNOWN;
  view        = VIEW_COVER;
  viewLocked  = false;
}

static void onTrackChanged() {
  clearTrackMedia();
  needCover  = true;
  needLyrics = true;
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
  if (!WiFi.isConnected()) return REQ_NO_WIFI;
  if (!ensureToken())      return REQ_NO_TOKEN;

  for (int attempt = 0; attempt < 2; attempt++) {
    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT_MS);
    if (!http.begin(tls, "https://api.spotify.com" + path)) return REQ_BEGIN;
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
  return REQ_RETRIES;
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
    filter["item"]["id"]          = true;
    filter["item"]["duration_ms"] = true;
    filter["item"]["artists"][0]["name"] = true;
    filter["item"]["album"]["name"] = true;
    // A single-element array filter applies to every element, so this keeps
    // the url/height of all three sizes Spotify offers (640, 300, 64).
    filter["item"]["album"]["images"][0]["url"]    = true;
    filter["item"]["album"]["images"][0]["height"] = true;

    JsonDocument doc;
    if (deserializeJson(doc, payload, DeserializationOption::Filter(filter))
          == DeserializationError::Ok && !doc["item"].isNull()) {
      ps.isPlaying  = doc["is_playing"]  | false;
      ps.progressMs = doc["progress_ms"] | 0;
      ps.track      = doc["item"]["name"].as<String>();
      ps.durationMs = doc["item"]["duration_ms"] | 0;
      ps.device     = doc["device"]["name"].as<String>();
      ps.volume     = doc["device"]["volume_percent"] | 0;
      ps.album      = doc["item"]["album"]["name"].as<String>();

      String newId = doc["item"]["id"].as<String>();

      JsonArray artists = doc["item"]["artists"].as<JsonArray>();
      ps.artist = "";
      for (JsonObject a : artists) {
        if (ps.artist.length()) ps.artist += ", ";
        ps.artist += a["name"].as<String>();
        if (ps.artist.length() > 60) break;
      }

      // Pick the smallest image Spotify offers. For every track that is the
      // 64x64 one at roughly 2.5 KB - already the size we draw at, so there is
      // nothing to downscale and nothing to pay for in bandwidth.
      ps.artUrl = "";
      int bestH = 100000;
      // Named, not iterated straight off the subscript chain: a range-for does
      // not extend the lifetime of sub-expression temporaries, and GCC flags it.
      JsonArray images = doc["item"]["album"]["images"].as<JsonArray>();
      for (JsonObject im : images) {
        int h = im["height"] | 0;
        const char* u = im["url"];
        if (u && h > 0 && h < bestH) { bestH = h; ps.artUrl = u; }
      }

      if (newId != ps.trackId) {
        ps.trackId = newId;
        onTrackChanged();
      }

      ps.valid = true;
      status   = ST_OK;
      statusDetail = "";
    } else {
      ps.valid = false; status = ST_API_ERR; statusDetail = "JSON";
    }
  } else if (code == 204) {
    ps.valid = false; status = ST_NO_DEVICE; statusDetail = "aktif cihaz yok";
  } else if (code == REQ_NO_WIFI) {
    ps.valid = false; status = ST_WIFI_FAIL; statusDetail = "";
  } else if (code == 401 || code == REQ_NO_TOKEN) {
    ps.valid = false; status = ST_AUTH_FAIL; statusDetail = "yetki reddedildi";
  } else if (code < 0) {
    // The radio is up but the call did not complete: refused connection, TLS
    // handshake failure, read timeout. Naming it separately from "WiFi YOK" is
    // the difference between looking at the router and looking at the network.
    ps.valid = false; status = ST_NET_ERR;
    statusDetail = "kod " + String(code);
    // Drop the socket so the next attempt starts from a clean handshake rather
    // than retrying through a connection that has already failed once.
    tls.stop();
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
  // Drop the old cover and words too. Leaving them up would pair the previous
  // song's art with the next song's title for a second and a half - the screen
  // showing something that is no longer true.
  clearTrackMedia();
  render();

  spotifyRequest("POST", forward ? "/v1/me/player/next"
                                 : "/v1/me/player/previous");
  nextPollAt = millis() + POLL_AFTER_CMD_MS;
}

// Seek: PUT /v1/me/player/seek?position_ms=N
// Sent once, on release, with wherever the scrub ended up.
static void cmdSeek(int32_t posMs) {
  if (!ps.valid) { nextPollAt = millis(); return; }
  if (posMs < 0) posMs = 0;
  if (ps.durationMs && posMs > (int32_t)ps.durationMs - 1000)
    posMs = (int32_t)ps.durationMs - 1000;

  ps.progressMs = (uint32_t)posMs;      // optimistic: the bar is already there
  lastPollMs    = millis();
  render();

  int code = spotifyRequest("PUT",
      "/v1/me/player/seek?position_ms=" + String(posMs));
  if (code == 403 || code == 404) {
    status = ST_API_ERR;
    statusDetail = "sarma reddedildi";
  }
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

// Returns: 0 = nothing
//          1 = short release (tap)
//          2 = hold threshold reached / auto-repeat  (actOnRelease == false)
//          3 = released after a hold, b.heldMs says how long (actOnRelease)
//          4 = released after a hold (repeating buttons: commit the scrub)
static uint8_t pollButton(Button& b) {
  bool r = digitalRead(b.pin);
  uint32_t now = millis();

  if (r != b.lastRead) { b.lastRead = r; b.lastEdge = now; }
  if (now - b.lastEdge < DEBOUNCE_MS) return 0;

  uint8_t ev = 0;
  if (r != b.stable) {
    b.stable = r;
    if (!r) {                                             // pressed
      b.pressedAt = now;
      b.longFired = false;
    } else {                                              // released
      b.heldMs = now - b.pressedAt;
      if (b.actOnRelease) ev = (b.heldMs >= LONGPRESS_MS) ? 3 : 1;
      else ev = b.longFired ? 4 : 1;      // 4 = released after a hold
    }
  } else if (!b.stable && !b.actOnRelease) {              // still held down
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
  if (anyButtonDown()) lastButtonMs = now;

  // --- Buttons (checked every pass; this is what makes it feel instant) ---
  //   tap  PREV/NEXT   -> previous / next track
  //   hold PREV/NEXT   -> volume down / up, repeating while held
  //   tap  PLAY        -> play / pause
  //   hold PLAY 0.5 s  -> switch cover <-> lyrics, and stop auto-switching
  //   hold PLAY 2.5 s  -> force a full token + state resync
  // The last two are told apart on release, and the screen announces which one
  // is armed while the button is still down.
  uint8_t evPrev = pollButton(bPrev);
  uint8_t evNext = pollButton(bNext);

  // A single tap is deliberately inert. That is what keeps the double tap
  // instant: with no action to hold back, there is nothing to wait 350 ms for.
  // The screen says so rather than leaving you wondering if the button works.
  if (evPrev == 1) {
    if (!bPlay.stable) { cmdVolume(-VOL_STEP); playChordUsed = true; }
    else if (now - tapPrevAt < DOUBLETAP_MS) { tapPrevAt = 0; cmdSkip(false); }
    else { tapPrevAt = now; hintText = "cift dokun"; hintShownAt = now; }
  } else if (evPrev == 2) {
    if (!seeking) { seekTargetMs = (int32_t)nowProgressMs(); seeking = true; }
    seekTargetMs -= SEEK_STEP_MS;
    if (seekTargetMs < 0) seekTargetMs = 0;
  } else if (evPrev == 4 && seeking) {
    seeking = false;
    cmdSeek(seekTargetMs);
  }

  if (evNext == 1) {
    if (!bPlay.stable) { cmdVolume(+VOL_STEP); playChordUsed = true; }
    else if (now - tapNextAt < DOUBLETAP_MS) { tapNextAt = 0; cmdSkip(true); }
    else { tapNextAt = now; hintText = "cift dokun"; hintShownAt = now; }
  } else if (evNext == 2) {
    if (!seeking) { seekTargetMs = (int32_t)nowProgressMs(); seeking = true; }
    seekTargetMs += SEEK_STEP_MS;
    if (ps.durationMs && seekTargetMs > (int32_t)ps.durationMs)
      seekTargetMs = (int32_t)ps.durationMs;
  } else if (evNext == 4 && seeking) {
    seeking = false;
    cmdSeek(seekTargetMs);
  }

  uint8_t evPlay = pollButton(bPlay);
  if (evPlay == 1 || evPlay == 3) {
    // PLAY was only the modifier for a volume chord - it does not also toggle
    // playback or flip the view on the way up.
    if (playChordUsed) { playChordUsed = false; evPlay = 0; }
  }
  if (evPlay == 1) {
    cmdPlayPause();
  } else if (evPlay == 3) {
    if (bPlay.heldMs >= RESYNC_HOLD_MS) {
      accessToken = "";
      ps.trackId  = "";           // forces a full reload of cover and lyrics
      nextPollAt  = now;
      hintText    = "senkron...";
    } else if (lyricState == LY_READY) {
      view       = (view == VIEW_LYRICS) ? VIEW_COVER : VIEW_LYRICS;
      viewLocked = true;          // released until the next track change
      hintText   = (view == VIEW_LYRICS) ? "sozler" : "kapak";
    } else {
      hintText   = (lyricState == LY_NONE) ? "bu sarkida soz yok"
                                           : "sozler araniyor";
    }
    hintShownAt = now;
  }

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

  // --- Per-track fetches: at most one per pass, and only once the buttons
  //     have been quiet for a moment ---
  // Skipping through tracks queues a cover and a lyric fetch per track. Without
  // the quiet gate every press waits behind the previous track's downloads,
  // which is what turned a skip into a two-second stall.
  else if (WiFi.isConnected() && ps.valid &&
           now - lastButtonMs > FETCH_QUIET_MS) {
    if      (needCover)  fetchCover();
    else if (needLyrics) fetchLyrics();
  }

  // --- Draw ---
  if (now - lastFrameMs >= FRAME_MS) {
    lastFrameMs = now;
    render();
  }
}
