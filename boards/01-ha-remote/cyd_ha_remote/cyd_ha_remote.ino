// CYD (ESP32-2432S028R) Home Assistant touch remote
// Display: ILI9341 320x240 (HSPI), Touch: XPT2046 (VSPI), Backlight GPIO21
#include <WiFi.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <time.h>
#include <Preferences.h>
Preferences prefs;
#include "secrets.h"   // WIFI_SSID, WIFI_PASS, HA_TOKEN (never printed)

// ---------- Config ----------
static const char* HA_MDNS_HOST = "homeassistant";      // homeassistant.local
static const IPAddress HA_FALLBACK_IP(192, 168, 1, 50);  // EXAMPLE: set to your Home Assistant IP (used if mDNS fails)
static const uint16_t HA_PORT = 8123;
static const uint32_t POLL_MS = 4000;

// Touch pins (CYD)
#define XPT_IRQ  36
#define XPT_MOSI 32
#define XPT_MISO 39
#define XPT_CLK  25
#define XPT_CS   33
// Raw touch calibration (adjust if taps land off-target)
#define TS_MINX 200
#define TS_MAXX 3700
#define TS_MINY 240
#define TS_MAXY 3800

#define BL_PIN 21

TFT_eSPI tft;
SPIClass touchSpi(VSPI);
XPT2046_Touchscreen ts(XPT_CS, XPT_IRQ);

// ---------- Colours (high contrast) ----------
#define C_BG      TFT_BLACK
#define C_PANEL   0x2104   // very dark grey card
#define C_OFF     0x4208   // dark grey button
#define C_OFFTXT  TFT_WHITE
#define C_ON      0x07E0   // bright green
#define C_ONTXT   TFT_BLACK
#define C_SCENE   0x041F   // bright blue
#define C_GREEN   0x07E0
#define C_RED     0xF800
#define C_DIM     0xC618   // light grey label text
bool panelInvert = false;  // auto-set from panel ID

// ---------- Entities ----------
enum Kind { K_SWITCH, K_LIGHT, K_SCENE };
struct Btn {
  const char* entity; const char* label1; const char* label2; Kind kind;
  int16_t x, y, w, h;
  String state;     // "on", "off", "unavailable", scene timestamp...
  int8_t drawn;     // last drawn visual: -1 none, 0 off, 1 on, 2 unavail, 3 pressed
};

Btn btns[] = {
  {"switch.front_door_motion_detection", "Front Door", "Motion Det.", K_SWITCH, 4,   86, 101, 74, "", -1},
  {"light.media_room",                   "Media Room", "Light",       K_LIGHT,  110, 86, 101, 74, "", -1},
  {"light.front_door_floodlight",        "Front Door", "Floodlight",  K_LIGHT,  216, 86, 100, 74, "", -1},
  {"light.side_yard_floodlight",         "Side Yard",  "Floodlight",  K_LIGHT,  4,  164, 154, 72, "", -1},
  {"scene.media_room_dimmed",            "Media Room", "Dimmed scene",K_SCENE,  162,164, 154, 72, "", -1},
};
const int NBTN = sizeof(btns) / sizeof(btns[0]);

const char* E_TEMP = "sensor.tz3000_fllyghyj_ts0201_temperature";
const char* E_HUM  = "sensor.tz3000_fllyghyj_ts0201_humidity";
const char* E_DOOR = "sensor.front_door_last_activity";
String sTemp = "--", sHum = "--", sDoor = "";
String dTemp, dHum, dDoor; // last drawn

IPAddress haIP;
bool haOk = false, haOkDrawn = true, wifiDrawn = true;
uint32_t lastPoll = 0, lastTouch = 0, lastClock = 0;
bool wasTouched = false;
int refreshIdx = -1; uint32_t refreshAt = 0;

// ---------- HA helpers ----------
String haBase() { return String("http://") + haIP.toString() + ":" + HA_PORT; }

bool haGetState(const char* entity, String& out) {
  if (WiFi.status() != WL_CONNECTED) return false;
  HTTPClient http;
  http.setTimeout(2500);
  http.setConnectTimeout(2000);
  if (!http.begin(haBase() + "/api/states/" + entity)) return false;
  http.addHeader("Authorization", String("Bearer ") + HA_TOKEN);
  int code = http.GET();
  bool ok = false;
  if (code == 200) {
    JsonDocument filter; filter["state"] = true;
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, http.getString(), DeserializationOption::Filter(filter));
    if (!err) { out = doc["state"] | "unknown"; ok = true; }
  } else if (code == 404) {
    out = "unavailable"; ok = true;
  } else {
    Serial.printf("[HA] GET %s -> %d\n", entity, code);
  }
  http.end();
  return ok;
}

bool haCall(const char* domain, const char* service, const char* entity) {
  if (WiFi.status() != WL_CONNECTED) return false;
  HTTPClient http;
  http.setTimeout(4000);
  if (!http.begin(haBase() + "/api/services/" + domain + "/" + service)) return false;
  http.addHeader("Authorization", String("Bearer ") + HA_TOKEN);
  http.addHeader("Content-Type", "application/json");
  String body = String("{\"entity_id\":\"") + entity + "\"}";
  int code = http.POST(body);
  http.end();
  Serial.printf("[HA] %s.%s(%s) -> %d\n", domain, service, entity, code);
  return code == 200;
}

void resolveHA() {
  IPAddress ip = MDNS.queryHost(HA_MDNS_HOST, 2000);
  if (ip != IPAddress(0, 0, 0, 0)) { haIP = ip; Serial.printf("[HA] mDNS resolved %s.local -> %s\n", HA_MDNS_HOST, ip.toString().c_str()); }
  else { haIP = HA_FALLBACK_IP; Serial.printf("[HA] mDNS failed, using fallback %s\n", haIP.toString().c_str()); }
}

// ---------- Time formatting ----------
static long daysFromCivil(int y, unsigned m, unsigned d) {
  y -= m <= 2; const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097L + (long)doe - 719468L;
}
// Parse "2026-11-13T07:12:03.123+00:00" -> epoch (UTC). 0 if not a timestamp.
time_t parseIso(const String& s) {
  int Y, M, D, h, m, sec; 
  if (sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6) return 0;
  long off = 0; int p = s.indexOf('+', 19); int n = s.lastIndexOf('-');
  if (n < 19) n = -1;
  int sp = p > 0 ? p : n;
  if (sp > 0 && s.length() >= (unsigned)sp + 6) {
    int oh = s.substring(sp + 1, sp + 3).toInt(), om = s.substring(sp + 4, sp + 6).toInt();
    off = (oh * 3600L + om * 60L) * (s[sp] == '-' ? -1 : 1);
  }
  return (time_t)(daysFromCivil(Y, M, D) * 86400L + h * 3600L + m * 60L + sec - off);
}
String fmtDoor(const String& st) {
  if (st == "" ) return "--";
  time_t t = parseIso(st);
  if (!t) return st.length() > 14 ? st.substring(0, 14) : st;
  time_t now = time(nullptr);
  struct tm lt; localtime_r(&t, &lt);
  char hm[8]; strftime(hm, sizeof(hm), "%H:%M", &lt);
  if (now < 1600000000) return String(hm);
  long ago = (long)(now - t);
  if (ago < 0) ago = 0;
  char buf[24];
  if (ago < 60) snprintf(buf, sizeof(buf), "just now");
  else if (ago < 3600) snprintf(buf, sizeof(buf), "%ldm ago", ago / 60);
  else if (ago < 86400) snprintf(buf, sizeof(buf), "%ldh ago %s", ago / 3600, hm);
  else { char d[12]; strftime(d, sizeof(d), "%d %b", &lt); snprintf(buf, sizeof(buf), "%s %s", d, hm); }
  return String(buf);
}

// ---------- Drawing ----------
void drawHeader() {
  tft.fillRect(0, 0, 320, 22, C_PANEL);
  tft.setTextDatum(ML_DATUM); tft.setTextColor(TFT_WHITE, C_PANEL);
  tft.drawString("Home Assistant", 6, 11, 2);
}
void drawIndicators() {
  bool w = WiFi.status() == WL_CONNECTED;
  tft.fillRect(200, 0, 120, 22, C_PANEL);
  tft.setTextDatum(MR_DATUM); tft.setTextColor(C_OFFTXT, C_PANEL);
  tft.drawString("WiFi", 258, 11, 2);
  tft.fillCircle(266, 11, 5, w ? C_GREEN : C_RED);
  tft.drawString("HA", 302, 11, 2);
  tft.fillCircle(310, 11, 5, haOk ? C_GREEN : C_RED);
  wifiDrawn = w; haOkDrawn = haOk;
}
void drawClock() {
  time_t now = time(nullptr);
  if (now < 1600000000) return;
  struct tm lt; localtime_r(&now, &lt);
  char hm[8]; strftime(hm, sizeof(hm), "%H:%M", &lt);
  tft.setTextDatum(MC_DATUM); tft.setTextColor(C_OFFTXT, C_PANEL);
  tft.drawString(hm, 170, 11, 2);
}
void drawStatus(bool force = false) {
  // Left card: computer rack
  if (force || sTemp != dTemp || sHum != dHum) {
    tft.fillRoundRect(4, 26, 154, 56, 6, C_PANEL);
    tft.setTextDatum(TL_DATUM); tft.setTextColor(TFT_WHITE, C_PANEL);
    tft.drawString("Computer rack", 10, 29, 2);
    tft.setTextColor(TFT_WHITE, C_PANEL);
    String t = sTemp; if (t != "unavailable" && t != "unknown" && t != "--") { float f = t.toFloat(); char b[12]; snprintf(b, sizeof(b), "%.1f", f); t = b; }
    tft.drawString(t, 10, 50, 4);
    int tw = tft.textWidth(t, 4);
    tft.drawString("C", 10 + tw + 6, 50, 2);
    tft.drawCircle(10 + tw + 3, 52, 2, TFT_WHITE);
    String h = sHum; if (h != "unavailable" && h != "unknown" && h != "--") { h = String((int)round(h.toFloat())) + "%"; }
    tft.setTextDatum(TR_DATUM); tft.setTextColor(0x07FF, C_PANEL);
    tft.drawString(h, 152, 50, 4);
    dTemp = sTemp; dHum = sHum;
  }
  String door = fmtDoor(sDoor);
  if (force || door != dDoor) {
    tft.fillRoundRect(162, 26, 154, 56, 6, C_PANEL);
    tft.setTextDatum(TL_DATUM); tft.setTextColor(TFT_WHITE, C_PANEL);
    tft.drawString("Front door activity", 168, 29, 2);
    tft.setTextColor(TFT_WHITE, C_PANEL);
    tft.drawString(door, 168, 52, door.length() > 9 ? 2 : 4);
    dDoor = door;
  }
}
int visualFor(const Btn& b) {
  if (b.state == "" || b.state == "unavailable" || b.state == "unknown") return b.kind == K_SCENE && b.state == "unknown" ? 0 : 2;
  if (b.kind == K_SCENE) return 0;
  return b.state == "on" ? 1 : 0;
}
void drawBtn(Btn& b, int vis) {
  uint16_t bg, fg;
  switch (vis) {
    case 1: bg = C_ON; fg = C_ONTXT; break;
    case 2: bg = C_BG; fg = 0x7BEF; break;
    case 3: bg = TFT_WHITE; fg = TFT_BLACK; break;
    default: bg = (b.kind == K_SCENE) ? C_SCENE : C_OFF; fg = TFT_WHITE; break;
  }
  tft.fillRoundRect(b.x, b.y, b.w, b.h, 8, bg);
  if (vis == 2) tft.drawRoundRect(b.x, b.y, b.w, b.h, 8, 0x7BEF);
  tft.setTextColor(fg); tft.setTextDatum(MC_DATUM);
  int cx = b.x + b.w / 2, cy = b.y + b.h / 2;
  tft.setFreeFont(&FreeSansBold9pt7b);
  tft.drawString(b.label1, cx, cy - 22);
  tft.drawString(b.label2, cx, cy - 4);
  const char* st = vis == 2 ? "unavail" : (b.kind == K_SCENE ? "RUN" : (vis == 1 ? "ON" : "OFF"));
  tft.setFreeFont(&FreeSansBold12pt7b);
  tft.drawString(st, cx, cy + 20);
  tft.setTextFont(2);
  b.drawn = vis;
}
void drawButtons(bool force = false) {
  for (int i = 0; i < NBTN; i++) {
    int v = visualFor(btns[i]);
    if (force || v != btns[i].drawn) drawBtn(btns[i], v);
  }
}

// ---------- Polling ----------
void pollAll() {
  bool anyOk = false; String v;
  if (haGetState(E_TEMP, v)) { anyOk = true; sTemp = v; }
  if (haGetState(E_HUM, v))  { anyOk = true; sHum = v; }
  if (haGetState(E_DOOR, v)) { anyOk = true; sDoor = v; }
  for (int i = 0; i < NBTN; i++) {
    if (haGetState(btns[i].entity, v)) {
      anyOk = true;
      if (v != btns[i].state) Serial.printf("[STATE] %s = %s\n", btns[i].entity, v.c_str());
      btns[i].state = v;
    }
  }
  static String pT, pH, pD;
  if (sTemp != pT || sHum != pH || sDoor != pD) {
    Serial.printf("[STATE] rack temp=%s hum=%s door_last=%s\n", sTemp.c_str(), sHum.c_str(), sDoor.c_str());
    pT = sTemp; pH = sHum; pD = sDoor;
  }
  if (anyOk != haOk) Serial.printf("[HA] connection %s\n", anyOk ? "OK" : "FAILED");
  haOk = anyOk;
}

void handleTap(int x, int y) {
  for (int i = 0; i < NBTN; i++) {
    Btn& b = btns[i];
    if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) {
      Serial.printf("[TOUCH] %s\n", b.entity);
      if (visualFor(b) == 2 && b.kind != K_SCENE) return; // unavailable
      drawBtn(b, 3);  // pressed flash
      bool ok;
      if (b.kind == K_SWITCH) ok = haCall("switch", "toggle", b.entity);
      else if (b.kind == K_LIGHT) ok = haCall("light", "toggle", b.entity);
      else ok = haCall("scene", "turn_on", b.entity);
      if (b.kind == K_SCENE) delay(250);
      if (ok && b.kind != K_SCENE) b.state = (b.state == "on") ? "off" : "on"; // optimistic
      drawBtn(b, visualFor(b));
      refreshIdx = i; refreshAt = millis() + 700;   // confirm real state shortly
      if (!ok) { haOk = false; }
      return;
    }
  }
}

void drawColourTest() {
  tft.invertDisplay(panelInvert);
  const uint16_t cols[5] = {TFT_RED, TFT_GREEN, TFT_BLUE, TFT_WHITE, TFT_BLACK};
  const char* names[5] = {"RED", "GREEN", "BLUE", "WHITE", "BLACK"};
  for (int i = 0; i < 5; i++) {
    tft.fillRect(0, i * 48, 320, 48, cols[i]);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(i == 3 ? TFT_BLACK : TFT_WHITE, cols[i]);
    tft.drawString(names[i], 8, i * 48 + 24, 4);
  }
  tft.setTextDatum(MR_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(panelInvert ? "ST7789 BGR inv ON" : "ST7789 BGR inv OFF", 312, 4 * 48 + 14, 2);
  tft.drawString("Tap if colours wrong", 312, 4 * 48 + 34, 2);
  Serial.printf("[TFT] colour test: driver=ST7789 BGR invert=%s\n", panelInvert ? "ON" : "OFF");
}

void displayTest() {
  uint8_t d1 = tft.readcommand8(0x04, 1), d2 = tft.readcommand8(0x04, 2), d3 = tft.readcommand8(0x04, 3);
  Serial.printf("[TFT] RDDID(0x04)=%02X %02X %02X\n", d1, d2, d3);
  prefs.begin("cyd", false);
  panelInvert = prefs.getBool("invert", false);
  drawColourTest();
  // 5 s window: tap to flip inversion (saved for next boots); each tap extends window
  uint32_t until = millis() + 5000;
  bool was = false;
  while ((int32_t)(until - millis()) > 0) {
    bool t = ts.tirqTouched() && ts.touched();
    if (t && !was) {
      panelInvert = !panelInvert;
      prefs.putBool("invert", panelInvert);
      drawColourTest();
      until = millis() + 5000;
    }
    was = t;
    delay(30);
  }
  prefs.end();
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n[BOOT] CYD HA remote");
  pinMode(BL_PIN, OUTPUT); digitalWrite(BL_PIN, HIGH);
  delay(100);
  tft.init();
  tft.setRotation(1);
  tft.fillScreen(TFT_BLACK);
  touchSpi.begin(XPT_CLK, XPT_MISO, XPT_MOSI, XPT_CS);
  ts.begin(touchSpi);
  ts.setRotation(1);
  displayTest();
  tft.fillScreen(C_BG);

  drawHeader();
  tft.setTextDatum(MC_DATUM); tft.setTextColor(TFT_WHITE, C_BG);
  tft.drawString("Connecting to WiFi...", 160, 130, 4);

  WiFi.mode(WIFI_STA);
  WiFi.setHostname("cyd-ha-remote");
  WiFi.onEvent([](WiFiEvent_t e, WiFiEventInfo_t info) {
    if (e == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) Serial.printf("[WIFI] disconnected reason=%d\n", info.wifi_sta_disconnected.reason);
    else if (e == ARDUINO_EVENT_WIFI_STA_CONNECTED) Serial.println("[WIFI] associated");
  });
  int n = WiFi.scanNetworks();
  Serial.printf("[WIFI] scan found %d networks\n", n);
  for (int i = 0; i < n; i++) if (WiFi.SSID(i) == WIFI_SSID) Serial.printf("[WIFI] target seen ch=%d rssi=%d auth=%d\n", WiFi.channel(i), WiFi.RSSI(i), (int)WiFi.encryptionType(i));
  WiFi.scanDelete();
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) { delay(250); Serial.print("."); }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("[WIFI] connected IP=%s RSSI=%d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
  } else {
    Serial.println("[WIFI] connect FAILED (will keep retrying)");
  }
  configTzTime("AEST-10", "pool.ntp.org", "time.google.com");
  MDNS.begin("cyd-ha-remote");
  resolveHA();

  tft.fillRect(0, 22, 320, 218, C_BG);
  pollAll();
  drawStatus(true);
  drawButtons(true);
  drawIndicators();
  drawClock();
  lastPoll = millis();
}

void loop() {
  // Touch with debounce (act on press edge)
  bool touched = ts.tirqTouched() && ts.touched();
  if (touched && !wasTouched && millis() - lastTouch > 300) {
    TS_Point p = ts.getPoint();
    int x = constrain(map(p.x, TS_MINX, TS_MAXX, 0, 320), 0, 319);
    int y = constrain(map(p.y, TS_MINY, TS_MAXY, 0, 240), 0, 239);
    Serial.printf("[TOUCH] raw=(%d,%d,z%d) -> (%d,%d)\n", p.x, p.y, p.z, x, y);
    lastTouch = millis();
    handleTap(x, y);
  }
  wasTouched = touched;

  if (refreshIdx >= 0 && (int32_t)(millis() - refreshAt) >= 0) {
    String v;
    if (haGetState(btns[refreshIdx].entity, v)) { btns[refreshIdx].state = v; haOk = true; Serial.printf("[STATE] %s = %s\n", btns[refreshIdx].entity, v.c_str()); }
    refreshIdx = -1;
    drawButtons();
  }

  if (millis() - lastPoll > POLL_MS && !touched) {
    static uint32_t lastRe = 0;
    if (WiFi.status() != WL_CONNECTED && millis() - lastRe > 15000) { lastRe = millis(); WiFi.disconnect(); WiFi.begin(WIFI_SSID, WIFI_PASS); }
    pollAll();
    drawStatus();
    drawButtons();
    lastPoll = millis();
  }
  if (millis() - lastClock > 1000) {
    if ((WiFi.status() == WL_CONNECTED) != wifiDrawn || haOk != haOkDrawn) drawIndicators();
    static int lastMin = -1; time_t now = time(nullptr); struct tm lt; localtime_r(&now, &lt);
    if (lt.tm_min != lastMin) { drawClock(); lastMin = lt.tm_min; drawStatus(); }
    lastClock = millis();
  }
  delay(10);
}
