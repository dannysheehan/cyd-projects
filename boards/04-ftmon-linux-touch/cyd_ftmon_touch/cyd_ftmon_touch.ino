// CYD #4 ftmon status display (USB serial, 115200) with touch page cycling.
// Board: 1-USB CYD with XPT2046 touch (CLK25 MOSI32 MISO39 CS33, polled - no IRQ).
// Protocol: one JSON line per update from the bridge; replies "ACK n ..." per update and "HB ..." every 10 s.
#include <TFT_eSPI.h>
#include <SPI.h>
#include <XPT2046_Touchscreen.h>
#include <ArduinoJson.h>
#include <Preferences.h>

#define FW_VERSION "cyd-ftmon-touch 1.0"

TFT_eSPI tft;
SPIClass touchSPI(VSPI);
XPT2046_Touchscreen ts(33);
Preferences prefs;

#define C_BG     TFT_BLACK
#define C_CARD   0x18E3
#define C_TEXT   TFT_WHITE
#define C_DIM    0x8C71
#define C_GREEN  0x07E0
#define C_DKGRN  0x0320
#define C_AMBER  0xFD20
#define C_RED    0xF800
#define C_BLUE   0x041F
const int W = 320, H = 240, BOOT_BTN = 0, NPAGES = 3;

bool inv = true; uint8_t rot = 1; int page = 0;

struct Data {
  bool have = false; unsigned long rxMs = 0;
  char t[8] = "--:--", d[16] = "", st[10] = "", h[20] = "", dl[12] = "/", up[20] = "";
  float cpu = -1, ct = -1, mem = -1, dsk = -1, l1 = -1, l5 = -1, l15 = -1, sw = -1;
  int nc = 0, inc = 0, sev = 0, ncrit = 0, acked = 0, nit = 0, npr = 0, nx = 0;
  int isev[6]; char it[6][56]; char iage[6][8];
  char pn[6][22]; float pc[6]; int pm[6];
  char x[5][52];
} D;
unsigned long nAck = 0, nErr = 0, nTap = 0; bool lastWaiting = true;
String probeId = "n/a";

// ---- panel ID probe (bit-banged, before TFT init) ----
#define P_SCK 14
#define P_MOSI 13
#define P_MISO 12
#define P_CS 15
#define P_DC 2
static void bbWrite(uint8_t b) { for (int i = 7; i >= 0; i--) { digitalWrite(P_MOSI, (b >> i) & 1); delayMicroseconds(1); digitalWrite(P_SCK, 1); delayMicroseconds(1); digitalWrite(P_SCK, 0); } }
static uint32_t bbRead(int n) { uint32_t v = 0; for (int i = 0; i < n; i++) { digitalWrite(P_SCK, 1); delayMicroseconds(1); v = (v << 1) | digitalRead(P_MISO); digitalWrite(P_SCK, 0); delayMicroseconds(1); } return v; }
static uint32_t bbCmdRead(uint8_t c, int bits) { digitalWrite(P_CS, 0); digitalWrite(P_DC, 0); bbWrite(c); digitalWrite(P_DC, 1); uint32_t v = bbRead(bits); digitalWrite(P_CS, 1); delayMicroseconds(5); return v; }
static void bbCmd(uint8_t c) { digitalWrite(P_CS, 0); digitalWrite(P_DC, 0); bbWrite(c); digitalWrite(P_CS, 1); }
void probePanel() {
  pinMode(P_SCK, OUTPUT); pinMode(P_MOSI, OUTPUT); pinMode(P_CS, OUTPUT); pinMode(P_DC, OUTPUT); pinMode(P_MISO, INPUT_PULLDOWN);
  digitalWrite(P_CS, 1); digitalWrite(P_SCK, 0);
  bbCmd(0x01); delay(150); bbCmd(0x11); delay(120);
  uint32_t a = bbCmdRead(0x04, 32), b = bbCmdRead(0xD3, 32), c = bbCmdRead(0x09, 33);
  const char* g = "unreadable";
  if ((b & 0xFFFF) == 0x9341) g = "ILI9341"; else if ((b & 0xFFFF) == 0x7796) g = "ST7796"; else if ((b & 0xFFFF) == 0x9488) g = "ILI9488";
  else if (((a >> 7) & 0xFFFFFF) == 0x858552 || ((a >> 8) & 0xFFFFFF) == 0x858552) g = "ST7789";
  else if (a == 0 && b == 0 && c == 0) g = "no-MISO(pulldown)";
  else if (c != 0 && c != 0xFFFFFFFF) g = "ILI9341?";
  probeId = g;
  Serial.printf("PANELID 04=%08lX D3=%08lX 09=%08lX guess=%s\n", (unsigned long)a, (unsigned long)b, (unsigned long)c, g);
  pinMode(P_MISO, INPUT);
}

// ---- helpers ----
uint16_t lvl(float v, float w, float c) { return v < 0 ? C_DIM : (v >= c ? C_RED : (v >= w ? C_AMBER : C_GREEN)); }
String pct(float v) { return v < 0 ? String("--") : String(v, v < 10 ? 1 : 0) + "%"; }
bool waitingNow() { return !D.have || (millis() - D.rxMs > 15000); }
uint16_t sevCol(int s) { return s >= 3 ? C_RED : (s == 2 ? C_AMBER : C_BLUE); }

void bootScreen() {
  const char* n[] = {"RED", "GREEN", "BLUE", "WHITE", "BLACK"};
  uint16_t c[] = {C_RED, C_GREEN, C_BLUE, TFT_WHITE, TFT_BLACK};
  for (int i = 0; i < 5; i++) { tft.fillRect(0, i * 34, W, 34, c[i]); tft.setTextColor(i == 3 ? TFT_BLACK : TFT_WHITE, c[i]); tft.setTextDatum(ML_DATUM); tft.drawString(n[i], 10, i * 34 + 17, 4); }
  tft.fillRect(0, 170, W, 70, C_CARD); tft.setTextColor(TFT_WHITE, C_CARD); tft.setTextDatum(TL_DATUM);
  tft.drawString(String("Driver: ") + USER_SETUP_INFO + "  ID: " + probeId, 6, 174, 2);
  tft.drawString(String(FW_VERSION) + (inv ? "  invert:ON" : "  invert:off") + "  rot:" + rot, 6, 192, 2);
  tft.drawString("Touch anywhere = next page", 6, 210, 2);
  tft.drawString("BOOT: tap=invert colours, hold=flip 180", 6, 226, 1);
  tft.fillRect(0, 0, 8, 8, TFT_YELLOW); tft.fillRect(W - 8, H - 8, 8, 8, TFT_YELLOW);
}

void header(const char* title) {
  bool w = waitingNow();
  tft.fillRect(0, 0, W, 24, C_CARD);
  tft.setTextDatum(ML_DATUM); tft.setTextColor(C_TEXT, C_CARD);
  tft.drawString(title, 6, 12, 2);
  uint16_t sc; const char* s;
  if (w) { sc = C_AMBER; s = "NO DATA"; } else if (!strcmp(D.st, "ok")) { sc = C_GREEN; s = "OK"; }
  else if (!strcmp(D.st, "stale")) { sc = C_AMBER; s = "STALE"; } else { sc = C_RED; s = D.st[0] ? D.st : "?"; }
  tft.fillRoundRect(130, 3, 62, 18, 4, sc); tft.setTextColor(TFT_BLACK, sc); tft.setTextDatum(MC_DATUM); tft.drawString(s, 161, 12, 2);
  for (int i = 0; i < NPAGES; i++) { int cx = 206 + i * 11; if (i == page) tft.fillCircle(cx, 12, 4, C_TEXT); else tft.drawCircle(cx, 12, 4, C_DIM); }
  tft.setTextColor(C_TEXT, C_CARD); tft.setTextDatum(MR_DATUM); tft.drawString(D.t, W - 6, 12, 2);
}

void tile(int x, int y, int w, int h, const char* label, const String& val, const String& sub, float barPct, uint16_t col) {
  tft.fillRect(x, y, w, h, C_CARD);
  tft.setTextColor(C_DIM, C_CARD); tft.setTextDatum(TL_DATUM); tft.drawString(label, x + 5, y + 3, 2);
  tft.setTextColor(barPct < 0 && val == "--" ? C_DIM : C_TEXT, C_CARD); tft.drawString(val, x + 5, y + 20, 4);
  if (sub.length()) { tft.setTextColor(C_DIM, C_CARD); tft.drawString(sub, x + 5, y + 46, 1); }
  int bx = x + 5, by = y + h - 12, bw = w - 10, bh = 8;
  tft.drawRect(bx, by, bw, bh, C_DIM);
  if (barPct >= 0) tft.fillRect(bx + 1, by + 1, (int)((bw - 2) * (barPct > 100 ? 100 : barPct) / 100.0f), bh - 2, col);
}

void pageOverview() {
  bool w = waitingNow();
  header(D.h[0] ? D.h : "ftmon");
  int y = 26, h = 44;
  if (w) {
    tft.fillRect(0, y, W, h, C_AMBER); tft.setTextColor(TFT_BLACK, C_AMBER); tft.setTextDatum(MC_DATUM);
    tft.drawString("Waiting for ftmon...", W / 2, y + 15, 4); tft.drawString("bridge: cyd-ftmon-bridge.service", W / 2, y + 35, 1);
  } else if (D.inc <= 0) {
    tft.fillRect(0, y, W, h, C_DKGRN); tft.setTextColor(TFT_WHITE, C_DKGRN); tft.setTextDatum(MC_DATUM);
    tft.drawString(D.acked > 0 ? "All clear (" + String(D.acked) + " acked)" : String("All clear"), W / 2, y + h / 2, 4);
  } else {
    bool crit = D.ncrit > 0; uint16_t bc = crit ? C_RED : C_AMBER, fc = crit ? TFT_WHITE : TFT_BLACK;
    tft.fillRect(0, y, W, h, bc); tft.setTextColor(fc, bc); tft.setTextDatum(TL_DATUM);
    String hd = crit ? String(D.ncrit) + " CRITICAL" : String(D.inc) + (D.inc == 1 ? " warning" : " warnings");
    if (crit && D.inc > D.ncrit) hd += " +" + String(D.inc - D.ncrit) + " warn";
    tft.drawString(hd, 6, y + 2, 4);
    if (D.nit > 0) tft.drawString(D.it[0], 6, y + 27, 2);
  }
  int tw = 104, th = 79, g = 4, y1 = 74, y2 = y1 + th + g;
  float cpu = w ? -1 : D.cpu, ct = w ? -1 : D.ct, mem = w ? -1 : D.mem, dsk = w ? -1 : D.dsk, sw = w ? -1 : D.sw, l1 = w ? -1 : D.l1;
  tile(0, y1, tw, th, "CPU", pct(cpu), D.nc ? String(D.nc) + " cores" : String(""), cpu, lvl(cpu, 70, 90));
  tile(tw + g, y1, tw, th, "CPU TEMP", ct < 0 ? String("--") : String((int)ct) + " C", "", ct < 0 ? -1 : (ct - 30) * 100 / 70, lvl(ct, 75, 90));
  tile(2 * (tw + g), y1, tw, th, "MEMORY", pct(mem), "", mem, lvl(mem, 80, 92));
  tile(0, y2, tw, th, (String("DISK ") + D.dl).c_str(), pct(dsk), "", dsk, lvl(dsk, 85, 95));
  float lp = (l1 >= 0 && D.nc > 0) ? l1 * 100 / D.nc : -1;
  tile(tw + g, y2, tw, th, "LOAD", l1 < 0 ? String("--") : String(l1, 2), l1 < 0 ? String("") : String(D.l5, 2) + " / " + String(D.l15, 2), lp, lvl(lp, 70, 100));
  tile(2 * (tw + g), y2, tw, th, "SWAP", pct(sw), "", sw, lvl(sw, 50, 80));
}

void pageProcs() {
  header("Top processes");
  tft.fillRect(0, 24, W, H - 24, C_BG);
  tft.setTextColor(C_DIM, C_BG); tft.setTextDatum(TL_DATUM); tft.drawString("process", 6, 28, 2);
  tft.setTextDatum(TR_DATUM); tft.drawString("CPU", 236, 28, 2); tft.drawString("RSS MB", W - 6, 28, 2);
  tft.drawFastHLine(0, 45, W, C_CARD);
  for (int i = 0; i < D.npr && i < 6; i++) {
    int y = 48 + i * 21;
    tft.setTextColor(C_TEXT, C_BG); tft.setTextDatum(TL_DATUM); tft.drawString(D.pn[i], 6, y, 2);
    tft.setTextColor(lvl(D.pc[i], 50, 90), C_BG); tft.setTextDatum(TR_DATUM); tft.drawString(String(D.pc[i], 1) + "%", 236, y, 2);
    tft.setTextColor(C_TEXT, C_BG); tft.drawString(String(D.pm[i]), W - 6, y, 2);
  }
  if (waitingNow() || D.npr == 0) { tft.setTextColor(C_DIM, C_BG); tft.setTextDatum(TL_DATUM); tft.drawString(waitingNow() ? "Waiting for ftmon..." : "no process data", 6, 60, 2); }
  int y0 = 176; tft.drawFastHLine(0, y0 - 3, W, C_CARD);
  tft.setTextDatum(TL_DATUM); tft.setTextColor(C_DIM, C_BG);
  tft.drawString(String("up ") + D.up + "   " + D.d, 6, y0, 2);
  for (int i = 0; i < D.nx && i < 3; i++) { tft.setTextColor(C_TEXT, C_BG); tft.drawString(D.x[i], 6, y0 + 16 + i * 15, 2); }
}

void pageAlerts() {
  header("Alerts");
  tft.fillRect(0, 24, W, H - 24, C_BG);
  tft.setTextDatum(TL_DATUM);
  if (waitingNow()) { tft.setTextColor(C_AMBER, C_BG); tft.drawString("Waiting for ftmon...", 6, 40, 4); return; }
  if (D.inc <= 0) {
    tft.fillRoundRect(6, 40, W - 12, 50, 6, C_DKGRN); tft.setTextColor(TFT_WHITE, C_DKGRN); tft.setTextDatum(MC_DATUM);
    tft.drawString("No open incidents", W / 2, 65, 4);
  } else {
    tft.setTextColor(C_TEXT, C_BG); tft.drawString(String(D.inc) + " open, " + D.ncrit + " critical", 6, 28, 2);
    for (int i = 0; i < D.nit && i < 6; i++) {
      int y = 46 + i * 30; uint16_t c = sevCol(D.isev[i]);
      tft.fillRect(0, y, 6, 26, c); tft.fillRect(8, y, W - 8, 26, C_CARD);
      tft.setTextColor(c, C_CARD); tft.setTextDatum(TL_DATUM); tft.drawString(D.isev[i] >= 3 ? "CRIT" : (D.isev[i] == 2 ? "WARN" : "INFO"), 12, y + 5, 2);
      tft.setTextColor(C_TEXT, C_CARD); tft.drawString(D.it[i], 52, y + 5, 2);
      tft.setTextColor(C_DIM, C_CARD); tft.setTextDatum(TR_DATUM); tft.drawString(D.iage[i], W - 4, y + 5, 1);
    }
    if (D.inc > D.nit) { tft.setTextColor(C_DIM, C_BG); tft.setTextDatum(TL_DATUM); tft.drawString("+" + String(D.inc - D.nit) + " more", 6, 228, 1); }
  }
  if (D.acked > 0) { tft.setTextColor(C_DIM, C_BG); tft.setTextDatum(TR_DATUM); tft.drawString(String(D.acked) + " acked", W - 6, 228, 1); }
}

void redraw() {
  if (page == 0) pageOverview(); else if (page == 1) pageProcs(); else pageAlerts();
  lastWaiting = waitingNow();
}
void fullRedraw() { tft.fillScreen(C_BG); redraw(); }
void applyDisplay() { tft.setRotation(rot); tft.invertDisplay(inv); ts.setRotation(rot); }

// ---- serial ----
char line[2560]; size_t li = 0;
static void cp(char* dst, size_t n, JsonVariantConst v) { const char* s = v | ""; strlcpy(dst, s, n); }
void handleLine() {
  JsonDocument doc;
  if (deserializeJson(doc, line, li)) { nErr++; Serial.printf("ERR parse len=%u\n", (unsigned)li); return; }
  if (doc["cmd"].is<const char*>()) {
    String c = doc["cmd"].as<String>();
    if (c == "invert") { inv = !inv; prefs.putBool("inv", inv); applyDisplay(); fullRedraw(); }
    else if (c == "flip") { rot = rot == 1 ? 3 : 1; prefs.putUChar("rot", rot); applyDisplay(); fullRedraw(); }
    else if (c == "next") { page = (page + 1) % NPAGES; fullRedraw(); }
    Serial.printf("ACKCMD %s %s driver=%s id=%s inv=%d rot=%d page=%d\n", c.c_str(), FW_VERSION, USER_SETUP_INFO, probeId.c_str(), inv, rot, page);
    return;
  }
  cp(D.t, sizeof D.t, doc["t"]); cp(D.d, sizeof D.d, doc["d"]); cp(D.st, sizeof D.st, doc["st"]); cp(D.h, sizeof D.h, doc["h"]);
  cp(D.dl, sizeof D.dl, doc["dl"]); cp(D.up, sizeof D.up, doc["up"]);
  D.cpu = doc["cpu"] | -1.0f; D.ct = doc["ct"] | -1.0f; D.mem = doc["mem"] | -1.0f; D.dsk = doc["dsk"] | -1.0f; D.sw = doc["sw"] | -1.0f;
  D.l1 = doc["l1"] | -1.0f; D.l5 = doc["l5"] | -1.0f; D.l15 = doc["l15"] | -1.0f; D.nc = doc["nc"] | 0;
  D.inc = doc["inc"] | 0; D.sev = doc["sev"] | 0; D.ncrit = doc["ncrit"] | 0; D.acked = doc["ack"] | 0;
  D.nit = 0; for (JsonArrayConst a : doc["it"].as<JsonArrayConst>()) { if (D.nit >= 6) break; D.isev[D.nit] = a[0] | 0; cp(D.it[D.nit], sizeof D.it[0], a[1]); cp(D.iage[D.nit], sizeof D.iage[0], a[2]); D.nit++; }
  D.npr = 0; for (JsonArrayConst a : doc["pr"].as<JsonArrayConst>()) { if (D.npr >= 6) break; cp(D.pn[D.npr], sizeof D.pn[0], a[0]); D.pc[D.npr] = a[1] | 0.0f; D.pm[D.npr] = a[2] | 0; D.npr++; }
  D.nx = 0; for (JsonVariantConst v : doc["x"].as<JsonArrayConst>()) { if (D.nx >= 5) break; cp(D.x[D.nx], sizeof D.x[0], v); D.nx++; }
  D.have = true; D.rxMs = millis(); nAck++;
  redraw();
  Serial.printf("ACK %lu cpu=%.1f ct=%.0f inc=%d page=%d\n", nAck, D.cpu, D.ct, D.inc, page);
}
void pollSerial() {
  while (Serial.available()) {
    int c = Serial.read();
    if (c == '\n' || c == '\r') { if (li) { line[li] = 0; handleLine(); li = 0; } }
    else if (li < sizeof(line) - 1) line[li++] = (char)c;
    else { li = 0; nErr++; Serial.println("ERR overflow"); }
  }
}

// ---- touch: polled, debounced any-tap ----
int tDown = 0, tUp = 0; bool tLatched = false; unsigned long lastTap = 0, lastPoll = 0;
void pollTouch() {
  if (millis() - lastPoll < 25) return; lastPoll = millis();
  bool t = ts.touched();
  if (t) { tUp = 0; if (++tDown >= 2 && !tLatched) {
      tLatched = true;
      if (millis() - lastTap > 350) {
        TS_Point p = ts.getPoint(); lastTap = millis(); nTap++;
        page = (page + 1) % NPAGES; fullRedraw();
        Serial.printf("TOUCH x=%d y=%d z=%d -> page %d\n", p.x, p.y, p.z, page);
      } } }
  else { tDown = 0; if (++tUp >= 3) tLatched = false; }
}

void setup() {
  Serial.setRxBufferSize(4096);
  Serial.begin(115200); delay(50);
  Serial.printf("\nBOOT %s driver=%s reset_reason=%d\n", FW_VERSION, USER_SETUP_INFO, (int)esp_reset_reason());
  pinMode(BOOT_BTN, INPUT_PULLUP);
  prefs.begin("cydftmon", false); inv = prefs.getBool("inv", true); rot = prefs.getUChar("rot", 1);
  probePanel();
  tft.init();
  touchSPI.begin(25, 39, 32, 33); ts.begin(touchSPI);
  applyDisplay(); bootScreen();
  Serial.println("READY send JSON lines");
  unsigned long t0 = millis(); while (millis() - t0 < 4000) delay(10);
  fullRedraw();
}

unsigned long lastHb = 0, btnDown = 0;
void loop() {
  pollSerial();
  pollTouch();
  if (waitingNow() != lastWaiting) fullRedraw();
  if (digitalRead(BOOT_BTN) == LOW) { if (!btnDown) btnDown = millis(); }
  else if (btnDown) {
    unsigned long dt = millis() - btnDown; btnDown = 0;
    if (dt > 1200) { rot = rot == 1 ? 3 : 1; prefs.putUChar("rot", rot); } else if (dt > 40) { inv = !inv; prefs.putBool("inv", inv); }
    applyDisplay(); fullRedraw(); Serial.printf("BTN inv=%d rot=%d\n", inv, rot);
  }
  if (millis() - lastHb > 10000) { lastHb = millis(); Serial.printf("HB up=%lus rx=%lu err=%lu taps=%lu page=%d waiting=%d driver=%s\n", millis() / 1000, nAck, nErr, nTap, page, waitingNow(), USER_SETUP_INFO); }
  delay(5);
}
