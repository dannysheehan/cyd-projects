// CYD #2 ftmon status display (USB serial). Receives one JSON line per update at 115200.
// Board: 1-USB CYD, no touch. Display driver chosen at compile time (see TFT_eSPI User_Setup dispatcher).
#include <TFT_eSPI.h>
#include <ArduinoJson.h>
#include <Preferences.h>

#ifndef FW_VERSION
#define FW_VERSION "cyd-ftmon 1.0"
#endif

TFT_eSPI tft;
Preferences prefs;

#define C_BG     TFT_BLACK
#define C_CARD   0x18E3   // dark grey
#define C_TEXT   TFT_WHITE
#define C_DIM    0x8410
#define C_GREEN  0x07E0
#define C_AMBER  0xFD20
#define C_RED    0xF800
#define C_BLUE   0x041F

const int W = 320, H = 240;
const int BOOT_BTN = 0;

bool inv = false;
uint8_t rot = 1;

// ---- data ----
struct Data {
  bool have = false;
  unsigned long rxMs = 0;
  char t[12] = "--:--", d[20] = "", st[12] = "", host[20] = "", dl[6] = "C:", top[40] = "", ctxt[24] = "";
  float cpu = -1, mem = -1, dsk = -1, gt = -1, gu = -1, ct = -1, ld = -1;
  int age = -1, inc = 0, sev = 0, acked = 0;
  char it[3][64] = {"", "", ""};
} D;
unsigned long nAck = 0, nErr = 0;
bool lastWaiting = true;

// ---- panel ID probe (bit-banged SPI, before TFT init) ----
#define P_SCK 14
#define P_MOSI 13
#define P_MISO 12
#define P_CS 15
#define P_DC 2
static void bbWrite(uint8_t b) {
  for (int i = 7; i >= 0; i--) { digitalWrite(P_MOSI, (b >> i) & 1); delayMicroseconds(1); digitalWrite(P_SCK, 1); delayMicroseconds(1); digitalWrite(P_SCK, 0); }
}
static uint32_t bbReadBits(int n) {
  uint32_t v = 0;
  for (int i = 0; i < n; i++) { digitalWrite(P_SCK, 1); delayMicroseconds(1); v = (v << 1) | digitalRead(P_MISO); digitalWrite(P_SCK, 0); delayMicroseconds(1); }
  return v;
}
static uint32_t bbCmdRead(uint8_t cmd, int bits) {
  digitalWrite(P_CS, 0); digitalWrite(P_DC, 0); bbWrite(cmd); digitalWrite(P_DC, 1);
  uint32_t v = bbReadBits(bits); digitalWrite(P_CS, 1); delayMicroseconds(5); return v;
}
static void bbCmd(uint8_t cmd) { digitalWrite(P_CS, 0); digitalWrite(P_DC, 0); bbWrite(cmd); digitalWrite(P_CS, 1); }
String probeId;
void probePanel() {
  pinMode(P_SCK, OUTPUT); pinMode(P_MOSI, OUTPUT); pinMode(P_CS, OUTPUT); pinMode(P_DC, OUTPUT); pinMode(P_MISO, INPUT_PULLUP);
  digitalWrite(P_CS, 1); digitalWrite(P_SCK, 0);
  bbCmd(0x01); delay(150); bbCmd(0x11); delay(120);
  uint32_t id04 = bbCmdRead(0x04, 32);   // 1 dummy clk + 24 bits (ILI9341/ST7789 RDDID)
  uint32_t idD3 = bbCmdRead(0xD3, 32);   // dummy byte + 00 93 41 (ILI9341) / 00 77 96 (ST7796) / 00 94 88 (ILI9488)
  uint32_t st09 = bbCmdRead(0x09, 33);
  uint32_t idD3b = idD3 & 0xFFFF;
  const char* guess = "unknown";
  if (idD3b == 0x9341) guess = "ILI9341";
  else if (idD3b == 0x7796) guess = "ST7796";
  else if (idD3b == 0x9488) guess = "ILI9488";
  else if (((id04 >> 7) & 0xFFFFFF) == 0x858552 || ((id04 >> 8) & 0xFFFFFF) == 0x858552) guess = "ST7789";
  char buf[160];
  snprintf(buf, sizeof buf, "PANELID 04=%08lX D3=%08lX 09=%08lX guess=%s", (unsigned long)id04, (unsigned long)idD3, (unsigned long)st09, guess);
  probeId = guess;
  Serial.println(buf);
  pinMode(P_MISO, INPUT);
}

// ---- drawing helpers ----
uint16_t lvlColor(float v, float warn, float crit) {
  if (v < 0) return C_DIM;
  return v >= crit ? C_RED : (v >= warn ? C_AMBER : C_GREEN);
}

void bootScreen() {
  const char* names[] = {"RED", "GREEN", "BLUE", "WHITE", "BLACK"};
  uint16_t cols[] = {C_RED, C_GREEN, C_BLUE, TFT_WHITE, TFT_BLACK};
  int bh = 36;
  for (int i = 0; i < 5; i++) {
    tft.fillRect(0, i * bh, W, bh, cols[i]);
    tft.setTextColor(i == 3 ? TFT_BLACK : TFT_WHITE, cols[i]);
    tft.setTextDatum(ML_DATUM); tft.drawString(names[i], 10, i * bh + bh / 2, 4);
  }
  tft.fillRect(0, 180, W, 60, C_CARD);
  tft.setTextColor(TFT_WHITE, C_CARD); tft.setTextDatum(TL_DATUM);
  tft.drawString(String("Driver: ") + USER_SETUP_INFO + "  ID: " + probeId, 6, 184, 2);
  tft.drawString(String(FW_VERSION) + (inv ? "  invert:ON" : "  invert:off") + "  rot:" + rot, 6, 202, 2);
  tft.drawString("BOOT btn: tap=invert colours, hold=flip 180", 6, 220, 2);
  // corner markers to check orientation/size
  tft.fillRect(0, 0, 8, 8, TFT_YELLOW); tft.fillRect(W - 8, H - 8, 8, 8, TFT_YELLOW);
}

void drawHeader(bool waiting) {
  tft.fillRect(0, 0, W, 26, C_CARD);
  tft.setTextDatum(ML_DATUM); tft.setTextColor(C_TEXT, C_CARD);
  tft.drawString("ftmon", 6, 13, 4);
  uint16_t sc; const char* s;
  if (waiting) { sc = C_AMBER; s = "NO DATA"; }
  else if (!strcmp(D.st, "ok")) { sc = C_GREEN; s = "OK"; }
  else if (!strcmp(D.st, "stale")) { sc = C_AMBER; s = "STALE"; }
  else { sc = C_RED; s = D.st[0] ? D.st : "?"; }
  tft.fillRoundRect(80, 4, 70, 18, 4, sc);
  tft.setTextColor(TFT_BLACK, sc); tft.setTextDatum(MC_DATUM); tft.drawString(s, 115, 13, 2);
  tft.setTextColor(C_TEXT, C_CARD); tft.setTextDatum(MR_DATUM);
  tft.drawString(String(D.d) + "  " + D.t, W - 6, 13, 2);
}

void drawBanner(bool waiting) {
  int y = 28, h = 56;
  if (waiting) {
    tft.fillRect(0, y, W, h, C_AMBER);
    tft.setTextColor(TFT_BLACK, C_AMBER); tft.setTextDatum(MC_DATUM);
    tft.drawString("Waiting for ftmon...", W / 2, y + 20, 4);
    tft.drawString("bridge: ftmon_cyd_bridge.py on PC (USB)", W / 2, y + 44, 2);
    return;
  }
  if (D.inc <= 0) {
    tft.fillRect(0, y, W, h, 0x0320);
    tft.setTextColor(TFT_WHITE, 0x0320); tft.setTextDatum(MC_DATUM);
    tft.drawString(D.acked > 0 ? "All clear (" + String(D.acked) + " acked)" : String("All clear"), W / 2, y + h / 2, 4);
    return;
  }
  uint16_t bc = D.sev >= 3 ? C_RED : C_AMBER;
  uint16_t fc = D.sev >= 3 ? TFT_WHITE : TFT_BLACK;
  tft.fillRect(0, y, W, h, bc);
  tft.setTextColor(fc, bc); tft.setTextDatum(TL_DATUM);
  String hdr = String(D.inc) + (D.inc == 1 ? " ALERT" : " ALERTS");
  tft.drawString(hdr, 6, y + 2, 4);
  tft.setTextDatum(TR_DATUM);
  tft.drawString(D.sev >= 3 ? "CRIT" : (D.sev == 2 ? "WARN" : "INFO"), W - 6, y + 6, 2);
  tft.setTextDatum(TL_DATUM);
  for (int i = 0; i < 2; i++) if (D.it[i][0]) tft.drawString(D.it[i], 6, y + 26 + i * 15, 2);
}

void drawTile(int x, int y, int w, int h, const char* label, const String& val, const String& sub, float pct, uint16_t col) {
  tft.fillRect(x, y, w, h, C_CARD);
  tft.setTextColor(C_DIM, C_CARD); tft.setTextDatum(TL_DATUM); tft.drawString(label, x + 6, y + 4, 2);
  tft.setTextColor(C_DIM, C_CARD); tft.setTextDatum(TR_DATUM); tft.drawString(sub, x + w - 6, y + 4, 2);
  tft.setTextColor(col == C_DIM ? C_DIM : C_TEXT, C_CARD); tft.setTextDatum(TL_DATUM); tft.drawString(val, x + 6, y + 20, 4);
  int bx = x + 6, by = y + h - 14, bw = w - 12, bh = 9;
  tft.drawRect(bx, by, bw, bh, C_DIM);
  if (pct >= 0) {
    int fw = (int)((bw - 2) * (pct > 100 ? 100 : pct) / 100.0f);
    tft.fillRect(bx + 1, by + 1, fw, bh - 2, col);
  }
}

String pctStr(float v) { return v < 0 ? String("--") : String(v, v < 10 ? 1 : 0) + "%"; }

void drawTiles(bool waiting) {
  int y0 = 88, tw = 157, th = 64, g = 6;
  float cpu = waiting ? -1 : D.cpu, mem = waiting ? -1 : D.mem, dsk = waiting ? -1 : D.dsk, gt = waiting ? -1 : D.gt;
  drawTile(0, y0, tw, th, "CPU", pctStr(cpu), D.ld >= 0 && !waiting ? "load " + String(D.ld, 2) : String(""), cpu, lvlColor(cpu, 70, 90));
  drawTile(tw + g, y0, tw, th, "MEMORY", pctStr(mem), "", mem, lvlColor(mem, 80, 92));
  drawTile(0, y0 + th + g, tw, th, (String("DISK ") + D.dl).c_str(), pctStr(dsk), "", dsk, lvlColor(dsk, 85, 95));
  String tsub = (!waiting && D.gu >= 0) ? "util " + String((int)D.gu) + "%" : String("");
  String tval = gt < 0 ? String("--") : String((int)gt) + " C";
  drawTile(tw + g, y0 + th + g, tw, th, "GPU TEMP", tval, tsub, gt < 0 ? -1 : gt, lvlColor(gt, 75, 85));
  // footer
  int fy = y0 + 2 * th + g + 2;
  tft.fillRect(0, fy, W, H - fy, C_BG);
  tft.setTextColor(C_DIM, C_BG); tft.setTextDatum(TL_DATUM);
  String f = waiting ? String("serial 115200  rx:") + nAck + " err:" + nErr : String("top: ") + D.top;
  if (!waiting && D.ctxt[0]) f += String("  ") + D.ctxt;
  tft.drawString(f, 4, fy + 2, 2);
}

void redraw() {
  bool waiting = !D.have || (millis() - D.rxMs > 15000);
  drawHeader(waiting); drawBanner(waiting); drawTiles(waiting);
  lastWaiting = waiting;
}

void applyDisplay() { tft.setRotation(rot); tft.invertDisplay(inv); }

// ---- serial ----
char line[1536]; size_t li = 0;
void handleLine() {
  JsonDocument doc;
  DeserializationError e = deserializeJson(doc, line, li);
  if (e) { nErr++; Serial.printf("ERR parse %s len=%u\n", e.c_str(), (unsigned)li); return; }
  if (doc["cmd"].is<const char*>()) {   // simple commands from PC
    String c = doc["cmd"].as<String>();
    if (c == "invert") { inv = !inv; prefs.putBool("inv", inv); applyDisplay(); tft.fillScreen(C_BG); redraw(); }
    else if (c == "flip") { rot = rot == 1 ? 3 : 1; prefs.putUChar("rot", rot); applyDisplay(); tft.fillScreen(C_BG); redraw(); }
    else if (c == "info") Serial.printf("INFO %s driver=%s id=%s inv=%d rot=%d\n", FW_VERSION, USER_SETUP_INFO, probeId.c_str(), inv, rot);
    Serial.printf("ACKCMD %s\n", c.c_str()); return;
  }
  auto cp = [](char* dst, size_t n, JsonVariant v) { const char* s = v | ""; strlcpy(dst, s, n); };
  cp(D.t, sizeof D.t, doc["t"]); cp(D.d, sizeof D.d, doc["d"]); cp(D.st, sizeof D.st, doc["st"]);
  cp(D.dl, sizeof D.dl, doc["dl"]); cp(D.top, sizeof D.top, doc["top"]); cp(D.ctxt, sizeof D.ctxt, doc["ctxt"]);
  D.cpu = doc["cpu"] | -1.0f; D.mem = doc["mem"] | -1.0f; D.dsk = doc["dsk"] | -1.0f;
  D.gt = doc["gt"] | -1.0f; D.gu = doc["gu"] | -1.0f; D.ld = doc["ld"] | -1.0f;
  D.inc = doc["inc"] | 0; D.sev = doc["sev"] | 0; D.acked = doc["ack"] | 0;
  for (int i = 0; i < 3; i++) D.it[i][0] = 0;
  JsonArray a = doc["it"].as<JsonArray>(); int i = 0;
  for (JsonVariant v : a) { if (i >= 3) break; cp(D.it[i], sizeof D.it[i], v); i++; }
  D.have = true; D.rxMs = millis(); nAck++;
  redraw();
  Serial.printf("ACK %lu cpu=%.1f inc=%d\n", nAck, D.cpu, D.inc);
}

void setup() {
  Serial.setRxBufferSize(2048);
  Serial.begin(115200);
  delay(50);
  Serial.printf("\nBOOT %s driver=%s reset_reason=%d\n", FW_VERSION, USER_SETUP_INFO, (int)esp_reset_reason());
  pinMode(BOOT_BTN, INPUT_PULLUP);
  pinMode(27, OUTPUT); digitalWrite(27, HIGH);  // backlight on other CYD variants (harmless on 2.8")
  prefs.begin("cydftmon", false);
  inv = prefs.getBool("inv", false); rot = prefs.getUChar("rot", 1);
  probePanel();
  tft.init(); applyDisplay();
  bootScreen();
  Serial.println("READY send JSON lines");
  unsigned long t0 = millis();
  while (millis() - t0 < 5000) { delay(10); }
  tft.fillScreen(C_BG); redraw();
}

unsigned long lastHb = 0, btnDown = 0;
void loop() {
  while (Serial.available()) {
    int c = Serial.read();
    if (c == '\n' || c == '\r') { if (li) { line[li] = 0; handleLine(); li = 0; } }
    else if (li < sizeof(line) - 1) line[li++] = (char)c;
    else { li = 0; nErr++; Serial.println("ERR overflow"); }
  }
  bool waiting = !D.have || (millis() - D.rxMs > 15000);
  if (waiting != lastWaiting) redraw();
  // BOOT button: tap = invert, hold >1.2s = flip 180
  if (digitalRead(BOOT_BTN) == LOW) { if (!btnDown) btnDown = millis(); }
  else if (btnDown) {
    unsigned long dt = millis() - btnDown; btnDown = 0;
    if (dt > 1200) { rot = rot == 1 ? 3 : 1; prefs.putUChar("rot", rot); }
    else if (dt > 40) { inv = !inv; prefs.putBool("inv", inv); }
    applyDisplay(); tft.fillScreen(C_BG); redraw();
    Serial.printf("BTN inv=%d rot=%d\n", inv, rot);
  }
  if (millis() - lastHb > 10000) { lastHb = millis(); Serial.printf("HB up=%lus rx=%lu err=%lu waiting=%d\n", millis() / 1000, nAck, nErr, waiting); }
  delay(5);
}
