// I2C diagnostic for the Spotify desk controller.
//
// Scans the OLED bus on GPIO8/GPIO9, then AUTOMATICALLY RETRIES with SDA/SCL
// swapped -- so if you soldered them the other way round, this tells you
// instead of just saying "nothing found".
//
// It also does a static line check first: with the internal pull-ups on and
// nothing driving the bus, both SDA and SCL must read HIGH. A line stuck LOW
// means a short to GND, a wrong pin, or a dead module.
//
// A 0.96" SSD1306 answers at 0x3C (most modules) or 0x3D.

#include <Wire.h>

#define PIN_A 9    // wired as SDA in docs/wiring.md
#define PIN_B 8    // wired as SCL in docs/wiring.md

static void lineCheck() {
  pinMode(PIN_A, INPUT_PULLUP);
  pinMode(PIN_B, INPUT_PULLUP);
  delay(5);
  int a = digitalRead(PIN_A);
  int b = digitalRead(PIN_B);

  Serial.printf("Line check (idle, pull-ups on): GPIO%d=%s  GPIO%d=%s\n",
                PIN_A, a ? "HIGH" : "LOW ", PIN_B, b ? "HIGH" : "LOW ");

  if (!a || !b) {
    Serial.println("  !! A line stuck LOW. Both must be HIGH when idle.");
    Serial.println("     -> short to GND, solder bridge, or wrong pin.");
  } else {
    Serial.println("  ok - both lines idle HIGH, bus looks electrically sane.");
  }
}

// Returns the number of devices found on this pin assignment.
static int scan(uint8_t sda, uint8_t scl) {
  Wire.end();
  delay(20);
  Wire.begin(sda, scl);
  Wire.setClock(100000);          // slow clock: more forgiving of long wires
  delay(20);

  int found = 0;
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.printf("   >>> DEVICE at 0x%02X\n", addr);
      found++;
    }
  }
  return found;
}

void setup() {
  Serial.begin(115200);
  delay(1500);                    // let the USB CDC port enumerate
  Serial.println("\n\n===== I2C diagnostic =====");
  lineCheck();
}

void loop() {
  Serial.println("\n-- Pass 1: SDA=GPIO9, SCL=GPIO8  (as documented) --");
  int n1 = scan(PIN_A, PIN_B);
  if (!n1) Serial.println("   nothing");

  Serial.println("-- Pass 2: SDA=GPIO8, SCL=GPIO9  (swapped) --");
  int n2 = scan(PIN_B, PIN_A);
  if (!n2) Serial.println("   nothing");

  Serial.println();
  if (n1) {
    Serial.println("RESULT: wiring is CORRECT. Use the address above as");
    Serial.println("        OLED_I2C_ADDR in the main sketch. Done here.");
  } else if (n2) {
    Serial.println("RESULT: SDA and SCL are SWAPPED on your board.");
    Serial.println("        Either resolder them, or just change the main");
    Serial.println("        sketch to  PIN_SDA 8  /  PIN_SCL 9.");
  } else {
    Serial.println("RESULT: no device on either assignment. Check, in order:");
    Serial.println("  1. Measure DC volts on the OLED module's own VCC/GND");
    Serial.println("     pads (not the ESP32 header). Must read ~3.3 V.");
    Serial.println("  2. Read the silkscreen on YOUR module. Pin order varies:");
    Serial.println("     some are GND VCC SCL SDA, others VCC GND SCL SDA.");
    Serial.println("  3. Continuity-test each of the 4 joints, ESP32 pin to");
    Serial.println("     OLED pad. Perfboard cold joints look fine and aren't.");
    Serial.println("  4. Check for a solder bridge between adjacent pads.");
  }
  Serial.println("=========================");
  delay(4000);
}
