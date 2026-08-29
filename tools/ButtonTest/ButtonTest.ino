// Hardware check before any Wi-Fi / Spotify setup.
//
// Verifies, in one go:
//   * the OLED actually renders (not just answers on I2C)
//   * all three buttons are soldered correctly and debounce cleanly
//   * long-press detection works
//
// Nothing here touches the network. If this sketch behaves, every hardware
// problem is ruled out and anything that breaks later is software/account.

#include <Wire.h>
#include <U8g2lib.h>

#define PIN_SDA        9
#define PIN_SCL        8
#define OLED_I2C_ADDR  0x3C

#define BTN_PREV       5
#define BTN_PLAY       6
#define BTN_NEXT       4

U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);

struct Btn {
  uint8_t  pin;
  const char* name;
  bool     stable = true, lastRead = true, longFired = false;
  uint32_t lastEdge = 0, pressedAt = 0;
  uint16_t count = 0;
  bool     held = false;
};
static Btn b[3] = {
  {BTN_PREV, "PREV (GPIO5)"},
  {BTN_PLAY, "PLAY (GPIO6)"},
  {BTN_NEXT, "NEXT (GPIO4)"},
};

static String lastEvent = "press a button";
static uint32_t lastEventAt = 0;

void setup() {
  Serial.begin(115200);
  for (auto& x : b) pinMode(x.pin, INPUT_PULLUP);

  Wire.begin(PIN_SDA, PIN_SCL);
  u8g2.setI2CAddress(OLED_I2C_ADDR << 1);
  u8g2.begin();
  u8g2.setBusClock(400000);

  delay(1200);
  Serial.println("\n=== Button + OLED test ===");
  Serial.println("Tap each button. Hold PLAY ~1s for the long-press test.");
}

void loop() {
  uint32_t now = millis();

  for (auto& x : b) {
    bool r = digitalRead(x.pin);
    if (r != x.lastRead) { x.lastRead = r; x.lastEdge = now; }
    if (now - x.lastEdge < 35) continue;

    if (r != x.stable) {
      x.stable = r;
      if (!r) { x.pressedAt = now; x.longFired = false; x.held = true; }
      else {
        x.held = false;
        if (!x.longFired) {
          x.count++;
          lastEvent = String(x.name) + " tap";
          lastEventAt = now;
          Serial.printf("%-14s tap    (total %u)\n", x.name, x.count);
        }
      }
    } else if (!x.stable && !x.longFired && now - x.pressedAt >= 800) {
      x.longFired = true;
      x.count++;
      lastEvent = String(x.name) + " HOLD";
      lastEventAt = now;
      Serial.printf("%-14s HOLD   (total %u)\n", x.name, x.count);
    }
  }

  // ---- draw ----
  u8g2.clearBuffer();

  u8g2.setFont(u8g2_font_6x12_tf);
  u8g2.drawStr(0, 10, "BUTTON / OLED TEST");
  u8g2.drawHLine(0, 13, 128);

  // One row per button: name, live state box, press counter
  u8g2.setFont(u8g2_font_5x7_tf);
  for (int i = 0; i < 3; i++) {
    int y = 25 + i * 11;
    u8g2.drawStr(0, y, b[i].name);

    // filled square while physically held
    if (b[i].held) u8g2.drawBox(88, y - 6, 7, 7);
    else           u8g2.drawFrame(88, y - 6, 7, 7);

    char c[8];
    snprintf(c, sizeof(c), "%u", b[i].count);
    u8g2.drawStr(128 - u8g2.getStrWidth(c), y, c);
  }

  // last event, flashes for 1.2 s
  u8g2.drawHLine(0, 54, 128);
  if (now - lastEventAt < 1200 || lastEventAt == 0) {
    u8g2.drawStr(0, 63, lastEvent.c_str());
  } else {
    u8g2.drawStr(0, 63, "ok - all quiet");
  }

  u8g2.sendBuffer();
  delay(20);
}
