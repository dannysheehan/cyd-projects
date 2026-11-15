// CYD board 3 probe: read LCD controller ID over SPI, then scan GPIOs for a DHT11/DHT22.
// Serial 115200. Does not keep the backlight off — GPIO21 driven high.

#include <Arduino.h>
#include <SPI.h>
#include <DHT.h>

static const int PIN_BL = 21;

struct SpiPins {
  const char *name;
  int miso, mosi, sclk, cs, dc, rst, extraHigh;
};

// Standard Cheap Yellow Display (ESP32-2432S028) LCD pins, plus a common
// "touch / 2-USB / clone" alternative some boards use.
static const SpiPins PINSETS[] = {
  { "CYD-std MISO12 MOSI13 SCLK14 CS15 DC2 RST-none", 12, 13, 14, 15, 2, -1, -1 },
  { "CYD-std + GPIO27 HIGH",                           12, 13, 14, 15, 2, -1, 27 },
  { "alt MISO19 MOSI23 SCLK18 CS5 DC16 RST17",         19, 23, 18,  5, 16, 17, -1 },
  { "alt2 MISO12 MOSI13 SCLK14 CS15 DC2 RST4",         12, 13, 14, 15, 2,  4, -1 },
};

// Bidirectional DHT candidates. Skipped: 21 (backlight), 1/3 (UART0),
// 25 (touch CLK), 12-15/2 (LCD SPI), 32/33/36/39 (touch). GPIO 35 is
// input-only so a DHT cannot work there, but we try it for completeness.
static const int DHT_PINS[] = { 27, 22, 16, 17, 4, 26, 35 };
static const int DHT_PIN_COUNT = sizeof(DHT_PINS) / sizeof(DHT_PINS[0]);

static void pulseReset(int rst) {
  if (rst < 0) return;
  pinMode(rst, OUTPUT);
  digitalWrite(rst, HIGH);
  delay(10);
  digitalWrite(rst, LOW);
  delay(20);
  digitalWrite(rst, HIGH);
  delay(150);
}

static void busBegin(const SpiPins &p) {
  pinMode(p.cs, OUTPUT);
  digitalWrite(p.cs, HIGH);
  pinMode(p.dc, OUTPUT);
  digitalWrite(p.dc, HIGH);
  if (p.extraHigh >= 0) {
    pinMode(p.extraHigh, OUTPUT);
    digitalWrite(p.extraHigh, HIGH);
  }
  pulseReset(p.rst);
  SPI.begin(p.sclk, p.miso, p.mosi, p.cs);
  SPI.setFrequency(8000000);
  SPI.setDataMode(SPI_MODE0);
  delay(50);
}

static void busEnd(const SpiPins &p) {
  SPI.end();
  pinMode(p.cs, INPUT);
  pinMode(p.dc, INPUT);
  if (p.rst >= 0) pinMode(p.rst, INPUT);
  if (p.extraHigh >= 0) pinMode(p.extraHigh, INPUT);
}

static void swReset(const SpiPins &p) {
  digitalWrite(p.cs, LOW);
  digitalWrite(p.dc, LOW);
  SPI.transfer(0x01);  // SWRESET
  digitalWrite(p.cs, HIGH);
  delay(150);
}

static void readCmd(const SpiPins &p, uint8_t cmd, uint8_t *buf, int n, int dummy) {
  memset(buf, 0, n);
  digitalWrite(p.cs, LOW);
  digitalWrite(p.dc, LOW);
  SPI.transfer(cmd);
  digitalWrite(p.dc, HIGH);
  if (dummy) SPI.transfer(0x00);
  for (int i = 0; i < n; i++) buf[i] = SPI.transfer(0x00);
  digitalWrite(p.cs, HIGH);
}

static void printHex(const char *label, const uint8_t *b, int n) {
  Serial.printf("  %s:", label);
  for (int i = 0; i < n; i++) Serial.printf(" %02X", b[i]);
  Serial.println();
}

static const char *guessPanel(const uint8_t *d3, const uint8_t *id04) {
  // ILI9341 Read ID4 (0xD3) is typically 00 00 93 41 (sometimes with a dummy 00 first)
  if ((d3[0] == 0x00 && d3[1] == 0x00 && d3[2] == 0x93 && d3[3] == 0x41) ||
      (d3[1] == 0x00 && d3[2] == 0x93 && d3[3] == 0x41) ||
      (d3[0] == 0x00 && d3[1] == 0x93 && d3[2] == 0x41) ||
      (d3[2] == 0x93 && d3[3] == 0x41))
    return "ILI9341";
  // ST7789 / ST7789V identification (0x04) often 85 85 52, or 00 85 85 52
  if ((id04[0] == 0x85 && id04[1] == 0x85) ||
      (id04[1] == 0x85 && id04[2] == 0x85) ||
      (id04[0] == 0x00 && id04[1] == 0x85))
    return "ST7789";
  // ST7796 ID4 often 00 77 96 xx
  if ((d3[1] == 0x77 && d3[2] == 0x96) || (d3[2] == 0x77 && d3[3] == 0x96) ||
      (d3[0] == 0x77 && d3[1] == 0x96))
    return "ST7796";
  bool any = false;
  for (int i = 0; i < 4; i++) if (d3[i] || id04[i]) any = true;
  return any ? "UNKNOWN (non-zero ID, see hex)" : "NO RESPONSE (all zero)";
}

static void probeLcd() {
  Serial.println("======= LCD panel ID =======");
  for (unsigned i = 0; i < sizeof(PINSETS) / sizeof(PINSETS[0]); i++) {
    const SpiPins &p = PINSETS[i];
    Serial.printf("Pin set: %s\n", p.name);
    busBegin(p);
    swReset(p);
    uint8_t id04[4] = {0}, d3[4] = {0}, da[2] = {0}, db[2] = {0}, dc[2] = {0};
    // 0x04 Read Display Identification Information (dummy + 3)
    readCmd(p, 0x04, id04, 3, 1);
    // also try without dummy
    uint8_t id04nd[4] = {0};
    readCmd(p, 0x04, id04nd, 4, 0);
    readCmd(p, 0xD3, d3, 4, 1);
    uint8_t d3nd[4] = {0};
    readCmd(p, 0xD3, d3nd, 4, 0);
    readCmd(p, 0xDA, da, 1, 1);
    readCmd(p, 0xDB, db, 1, 1);
    readCmd(p, 0xDC, dc, 1, 1);
    printHex("cmd04  dummy+3", id04, 3);
    printHex("cmd04  no-dummy 4", id04nd, 4);
    printHex("cmdD3  dummy+4", d3, 4);
    printHex("cmdD3  no-dummy 4", d3nd, 4);
    printHex("cmdDA  dummy+1", da, 1);
    printHex("cmdDB  dummy+1", db, 1);
    printHex("cmdDC  dummy+1", dc, 1);
    Serial.printf("  guess (D3+dummy / 04+dummy): %s\n", guessPanel(d3, id04));
    Serial.printf("  guess (D3 no-dummy / 04 no-dummy): %s\n", guessPanel(d3nd, id04nd));
    busEnd(p);
    delay(50);
  }
  Serial.println("======= end LCD ID =======");
}

static bool reasonable(float t, float h) {
  if (isnan(t) || isnan(h)) return false;
  if (t < -30 || t > 85) return false;
  if (h < 0 || h > 100) return false;
  // All-zero is almost certainly a failed/misframed read
  if (t == 0 && h == 0) return false;
  return true;
}

static void tryDht(int pin, int type, const char *typeName, int attempts) {
  // GPIO 34-39 are input-only; DHT needs to pull the line low.
  if (pin >= 34) {
    Serial.printf("PIN %d %s: skip-ish (input-only GPIO, DHT usually cannot work)\n", pin, typeName);
  }
  DHT dht(pin, type);
  dht.begin();
  delay(1500);  // first sample needs a moment after begin()
  int ok = 0;
  float lastT = NAN, lastH = NAN;
  for (int i = 0; i < attempts; i++) {
    delay(2200);
    float h = dht.readHumidity();
    float t = dht.readTemperature();
    bool good = reasonable(t, h);
    Serial.printf("PIN %d %s try %d: T=%.2f H=%.2f %s\n",
                  pin, typeName, i + 1, t, h, good ? "OK" : "FAIL");
    if (good) {
      ok++;
      lastT = t;
      lastH = h;
    }
  }
  if (ok > 0) {
    Serial.printf("*** FOUND DHT %s on GPIO %d (%d/%d good, last T=%.2f H=%.2f) ***\n",
                  typeName, pin, ok, attempts, lastT, lastH);
  }
  pinMode(pin, INPUT);
  delay(50);
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println();
  Serial.println("======= CYD board3 probe start =======");
  pinMode(PIN_BL, OUTPUT);
  digitalWrite(PIN_BL, HIGH);

  probeLcd();

  Serial.println("======= DHT scan (DHT22 then DHT11) =======");
  for (int i = 0; i < DHT_PIN_COUNT; i++) {
    tryDht(DHT_PINS[i], DHT22, "DHT22", 2);
  }
  Serial.println("======= DHT22 pass done; trying DHT11 =======");
  for (int i = 0; i < DHT_PIN_COUNT; i++) {
    tryDht(DHT_PINS[i], DHT11, "DHT11", 2);
  }
  Serial.println("======= DHT scan complete; repeating winners every 5s =======");
}

void loop() {
  // Re-check pins that looked good, so a late serial open still sees results.
  static int idx = 0;
  static const int types[] = { DHT22, DHT11 };
  static const char *names[] = { "DHT22", "DHT11" };
  int pin = DHT_PINS[idx % DHT_PIN_COUNT];
  int ti = (idx / DHT_PIN_COUNT) % 2;
  idx++;
  DHT dht(pin, types[ti]);
  dht.begin();
  delay(2000);
  float h = dht.readHumidity();
  float t = dht.readTemperature();
  bool good = reasonable(t, h);
  if (good) {
    Serial.printf("LOOP *** %s GPIO %d T=%.2f H=%.2f ***\n", names[ti], pin, t, h);
  } else {
    Serial.printf("LOOP %s GPIO %d FAIL\n", names[ti], pin);
  }
  pinMode(pin, INPUT);
}
