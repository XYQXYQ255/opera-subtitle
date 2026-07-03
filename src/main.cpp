#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <SPI.h>
#include <vector>

// ============ DISPLAY PINS (ST7789 via HW SPI) ============
// BL → 3.3V (hardwired, no PWM)
#define TFT_CS  10
#define TFT_DC   4
#define TFT_RST  5
#define TFT_MOSI 11
#define TFT_SCLK 12
#define TFT_W  320
#define TFT_H  240

// RGB565 colors
#define C_BLACK   0x0000
#define C_WHITE   0xFFFF
#define C_GOLD    0xFD20
#define C_DGREY   0x7BEF

// ============ ST7789 COMMANDS ============
#define ST_CMD(pin, val) { digitalWrite(pin, LOW);  digitalWrite(TFT_DC, LOW);  SPI.transfer(val); digitalWrite(pin, HIGH); }
#define ST_DAT(pin, val) { digitalWrite(pin, LOW);  digitalWrite(TFT_DC, HIGH); SPI.transfer(val); digitalWrite(pin, HIGH); }
#define ST_CSL digitalWrite(TFT_CS, LOW)
#define ST_CSH digitalWrite(TFT_CS, HIGH)
#define ST_DCL digitalWrite(TFT_DC, LOW)
#define ST_DCH digitalWrite(TFT_DC, HIGH)

static void stCmd(uint8_t c) { ST_CSL; ST_DCL; SPI.transfer(c); ST_CSH; }
static void stData(uint8_t d) { ST_CSL; ST_DCH; SPI.transfer(d); ST_CSH; }
static void stData16(uint16_t d) { ST_CSL; ST_DCH; SPI.transfer16(d); ST_CSH; }

static void stWindow(int x, int y, int w, int h) {
  uint16_t xe = x + w - 1, ye = y + h - 1;
  stCmd(0x2A);
  stData(x >> 8); stData(x & 0xFF); stData(xe >> 8); stData(xe & 0xFF);
  stCmd(0x2B);
  stData(y >> 8); stData(y & 0xFF); stData(ye >> 8); stData(ye & 0xFF);
  stCmd(0x2C);
}

static void stInit() {
  pinMode(TFT_CS, OUTPUT); digitalWrite(TFT_CS, HIGH);
  pinMode(TFT_DC, OUTPUT); digitalWrite(TFT_DC, HIGH);
  pinMode(TFT_RST, OUTPUT);

  digitalWrite(TFT_RST, HIGH); delay(10);
  digitalWrite(TFT_RST, LOW);  delay(10);
  digitalWrite(TFT_RST, HIGH); delay(150);

  stCmd(0x01); delay(150);       // SWRESET
  stCmd(0x11); delay(120);       // SLPOUT
  stCmd(0x3A); stData(0x55);     // COLMOD 16-bit
  stCmd(0x36); stData(0x20);     // MADCTL: landscape (MV=1, MX=0) mirrored
  stCmd(0xB2); stData(0x0C); stData(0x0C); stData(0x00); stData(0x33); stData(0x33);
  stCmd(0xB7); stData(0x35);
  stCmd(0xBB); stData(0x19);
  stCmd(0xC0); stData(0x2C);
  stCmd(0xC2); stData(0x01);
  stCmd(0xC3); stData(0x12);
  stCmd(0xC4); stData(0x20);
  stCmd(0xC6); stData(0x0F);
  stCmd(0xD0); stData(0xA4); stData(0xA1);
  stCmd(0xE0); stData(0xD0); stData(0x04); stData(0x0D); stData(0x11); stData(0x13); stData(0x2B); stData(0x3F); stData(0x54); stData(0x4C); stData(0x18); stData(0x0D); stData(0x0B); stData(0x1F); stData(0x23);
  stCmd(0xE1); stData(0xD0); stData(0x04); stData(0x0C); stData(0x11); stData(0x13); stData(0x2C); stData(0x3F); stData(0x44); stData(0x51); stData(0x2F); stData(0x1F); stData(0x1F); stData(0x20); stData(0x23);
  stCmd(0x21);
  stCmd(0x29); delay(100);
  stCmd(0x13);
}

// ============ DRAWING PRIMITIVES ============
static void stFillRect(int x, int y, int w, int h, uint16_t c) {
  if (w <= 0 || h <= 0) return;
  stWindow(x, y, w, h);
  ST_CSL; ST_DCH;
  int n = w * h;
  for (int i = 0; i < n; i++) SPI.transfer16(c);
  ST_CSH;
}

static void stFillScreen(uint16_t c) { stFillRect(0, 0, TFT_W, TFT_H, c); }

static void stDrawRect(int x, int y, int w, int h, uint16_t c) {
  stFillRect(x, y, w, 1, c);
  stFillRect(x, y + h - 1, w, 1, c);
  stFillRect(x, y, 1, h, c);
  stFillRect(x + w - 1, y, 1, h, c);
}

static void stDrawHLine(int x, int y, int w, uint16_t c) { stFillRect(x, y, w, 1, c); }

// 1-bit bitmap
static void stDrawBitmap(int x, int y, const uint8_t* data, int w, int h, uint16_t fg, uint16_t bg) {
  stWindow(x, y, w, h);
  ST_CSL; ST_DCH;
  int bytesPerRow = (w + 7) / 8;
  for (int row = 0; row < h; row++) {
    for (int col = 0; col < w; col++) {
      uint8_t byte = data[row * bytesPerRow + col / 8];
      bool bit = byte & (0x80 >> (col & 7));
      SPI.transfer16(bit ? fg : bg);
    }
  }
  ST_CSH;
}

// ============ 5x7 FONT (6x8 cell) ============
static const uint8_t font5x7[96][5] PROGMEM = {
  {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},
  {0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},
  {0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},{0x00,0x1C,0x22,0x41,0x00},
  {0x00,0x41,0x22,0x1C,0x00},{0x08,0x2A,0x1C,0x2A,0x08},{0x08,0x08,0x3E,0x08,0x08},
  {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},
  {0x20,0x10,0x08,0x04,0x02},{0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},
  {0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},
  {0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
  {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},
  {0x00,0x56,0x36,0x00,0x00},{0x00,0x08,0x14,0x22,0x41},{0x14,0x14,0x14,0x14,0x14},
  {0x41,0x22,0x14,0x08,0x00},{0x02,0x01,0x51,0x09,0x06},{0x32,0x49,0x79,0x41,0x3E},
  {0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
  {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x01,0x01},
  {0x3E,0x41,0x41,0x51,0x32},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
  {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
  {0x7F,0x02,0x04,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
  {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
  {0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
  {0x1F,0x20,0x40,0x20,0x1F},{0x7F,0x20,0x18,0x20,0x7F},{0x63,0x14,0x08,0x14,0x63},
  {0x03,0x04,0x78,0x04,0x03},{0x61,0x51,0x49,0x45,0x43},{0x00,0x00,0x7F,0x41,0x41},
  {0x02,0x04,0x08,0x10,0x20},{0x41,0x41,0x7F,0x00,0x00},{0x04,0x02,0x01,0x02,0x04},
  {0x40,0x40,0x40,0x40,0x40},{0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},
  {0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},
  {0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x08,0x14,0x54,0x54,0x3C},
  {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},
  {0x00,0x7F,0x10,0x28,0x44},{0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},
  {0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},{0x7C,0x14,0x14,0x14,0x08},
  {0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
  {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},
  {0x3C,0x40,0x30,0x40,0x3C},{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},
  {0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},{0x00,0x00,0x7F,0x00,0x00},
  {0x00,0x41,0x36,0x08,0x00},{0x08,0x04,0x08,0x10,0x08},
};

static int stTextWidth(const String& s, int sz) { return s.length() * 6 * sz; }

static void stDrawChar(int x, int y, char c, uint16_t fg, int sz) {
  if (c < 32 || c > 127) c = '?';
  const uint8_t* g = font5x7[c - 32];
  for (int col = 0; col < 5; col++) {
    uint8_t line = pgm_read_byte(&g[col]);
    for (int row = 0; row < 8; row++) {
      if (line & (1 << row)) {
        if (sz == 1) { stFillRect(x + col, y + row, 1, 1, fg); }
        else { stFillRect(x + col * sz, y + row * sz, sz, sz, fg); }
      }
    }
  }
}

static void stDrawString(int x, int y, const String& s, uint16_t fg, int sz) {
  int cx = x;
  for (int i = 0; i < (int)s.length(); i++) {
    stDrawChar(cx, y, s[i], fg, sz);
    cx += 6 * sz;
  }
}

// ============ APP CONFIG ============
const char* AP_SSID = "OperaSubtitle";
const char* AP_PASS = "12345678";
const int DEFAULT_INTERVAL = 5;
const int MIN_INTERVAL = 2;
const int MAX_INTERVAL = 30;

// ============ STATE ============
WebServer server(80);
JsonDocument doc;
String playName = "";
std::vector<String> cnSubs;
std::vector<String> enSubs;
int subIndex = 0, totalSubs = 0;
bool autoMode = false;
int autoInterval = DEFAULT_INTERVAL;
unsigned long lastAutoTick = 0;
int brightness = 255;
bool showEnglish = true, displayOn = true;

// ============ FWD ============
extern const char INDEX_HTML[] PROGMEM;
void renderLocal();
void loadPlay(const String& path);
String stateJson();

// ============ BASE64 DECODE ============
static int b64idx(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62; if (c == '/') return 63;
  return -1;
}
int b64decode(const String& in, uint8_t* out, int maxLen) {
  int oi = 0, bits = 0, val = 0;
  for (int i = 0; i < (int)in.length() && oi < maxLen; i++) {
    int idx = b64idx(in[i]); if (idx < 0) continue;
    val = (val << 6) | idx; bits += 6;
    if (bits >= 8) { bits -= 8; out[oi++] = (val >> bits) & 0xFF; }
  }
  return oi;
}

// ============ DISPLAY FUNCTIONS ============
void renderLocal() {
  // Clear non-Chinese areas: title, English, progress
  // Chinese bitmap area (y=22..169) preserved — rendered by browser via /api/display
  stFillRect(0, 0, TFT_W, 20, C_BLACK);            // title
  stFillRect(0, 170, TFT_W, 42, C_BLACK);           // English zone
  stFillRect(0, 212, TFT_W, TFT_H - 212, C_BLACK);  // progress

  // Top bar: mode + progress (ASCII only, 5x7 font)
  {
    String top = autoMode ? "AUTO " + String(autoInterval) + "s" : "MANUAL";
    top += "  " + String(subIndex + 1) + "/" + String(totalSubs);
    int w = stTextWidth(top, 1);
    int x = (TFT_W - w) / 2;
    if (x < 0) x = 0;
    stDrawString(x, 6, top, C_WHITE, 1);
  }

  // Separator
  stDrawHLine(10, 20, TFT_W - 20, C_DGREY);

  // English subtitle (word wrap, size 1)
  if (showEnglish && subIndex >= 0 && subIndex < totalSubs && enSubs[subIndex].length() > 0) {
    const int maxW = TFT_W - 10;
    String en = enSubs[subIndex];

    std::vector<String> words;
    String w = "";
    for (int i = 0; i < (int)en.length(); i++) {
      if (en[i] == ' ') { if (w.length()) { words.push_back(w); w = ""; } }
      else { w += en[i]; }
    }
    if (w.length()) words.push_back(w);

    int cy = 170;
    String line = "";
    for (size_t i = 0; i < words.size(); i++) {
      String probe = line.length() ? line + " " + words[i] : words[i];
      if (stTextWidth(probe, 1) > maxW && line.length() > 0) {
        int lx = (TFT_W - stTextWidth(line, 1)) / 2;
        if (lx < 0) lx = 0;
        stDrawString(lx, cy, line, C_WHITE, 1);
        cy += 10;
        line = words[i];
      } else {
        line = probe;
      }
    }
    if (line.length()) {
      int lx = (TFT_W - stTextWidth(line, 1)) / 2;
      if (lx < 0) lx = 0;
      stDrawString(lx, cy, line, C_WHITE, 1);
    }
  }

  // Progress bar (bottom)
  if (totalSubs > 0) {
    int barW = TFT_W - 40;
    stDrawRect(20, 215, barW, 6, C_DGREY);
    int fw = (int)((float)barW * (subIndex + 1) / totalSubs);
    stFillRect(21, 216, fw, 4, C_GOLD);

    String prog = (autoMode ? "AUTO " + String(autoInterval) + "s  " : "MANUAL  ") +
                  String(subIndex + 1) + "/" + String(totalSubs);
    int pw = stTextWidth(prog, 1);
    int px = (TFT_W - pw) / 2; if (px < 0) px = 0;
    stDrawString(px, 227, prog, C_WHITE, 1);
  }
}

void updateBacklight() {
  // BL hardwired to 3.3V — brightness/displayOn are tracked for UI only
}

// ============ PLAY LOADING ============
void loadPlay(const String& path) {
  File f = LittleFS.open(path, "r");
  if (!f) return;
  String content = f.readString();
  f.close();
  DeserializationError err = deserializeJson(doc, content);
  if (err) { Serial.println("JSON error: " + String(err.c_str())); return; }
  playName = doc["name"] | "未命名";
  cnSubs.clear(); enSubs.clear();
  JsonArray subs = doc["subs"].as<JsonArray>();
  for (JsonObject sub : subs) {
    cnSubs.push_back(sub["cn"] | "");
    enSubs.push_back(sub["en"] | "");
  }
  totalSubs = cnSubs.size(); subIndex = 0; autoMode = false;
  renderLocal();
  Serial.println("Loaded: " + playName + " (" + String(totalSubs) + " subs)");
}

// ============ JSON ============
String stateJson() {
  JsonDocument d;
  d["playName"] = playName; d["subIndex"] = subIndex; d["totalSubs"] = totalSubs;
  d["autoMode"] = autoMode; d["interval"] = autoInterval;
  d["brightness"] = brightness; d["showEnglish"] = showEnglish; d["displayOn"] = displayOn;
  if (subIndex >= 0 && subIndex < totalSubs) {
    d["cn"] = cnSubs[subIndex]; d["en"] = enSubs[subIndex];
  } else { d["cn"] = ""; d["en"] = ""; }
  String out; serializeJson(d, out); return out;
}

// ============ HTTP HANDLERS ============
void handleRoot() { server.send_P(200, "text/html", INDEX_HTML); }
void handleAPIState() { server.send(200, "application/json", stateJson()); }

void handleAPIControl() {
  if (server.method() != HTTP_POST) { server.send(405, "text/plain", "Method Not Allowed"); return; }
  for (int i = 0; i < server.args(); i++) {
    String key = server.argName(i), val = server.arg(i);
    if (key == "next" && totalSubs > 0) { subIndex = (subIndex + 1) % totalSubs; }
    else if (key == "prev" && totalSubs > 0) { subIndex = (subIndex - 1 + totalSubs) % totalSubs; }
    else if (key == "goto") { int idx = val.toInt(); if (idx >= 0 && idx < totalSubs) subIndex = idx; }
    else if (key == "auto") { autoMode = (val == "1"); if (autoMode) lastAutoTick = millis(); }
    else if (key == "interval") { autoInterval = constrain(val.toInt(), MIN_INTERVAL, MAX_INTERVAL); }
    else if (key == "brightness") { brightness = constrain(val.toInt(), 0, 255); updateBacklight(); }
    else if (key == "english") { showEnglish = (val == "1"); }
    else if (key == "display") { displayOn = (val == "1"); updateBacklight(); }
  }
  renderLocal();
  server.send(200, "application/json", "{\"ok\":1}");
}

void handleAPIFiles() {
  JsonDocument d; JsonArray arr = d["files"].to<JsonArray>();
  File root = LittleFS.open("/"); File entry = root.openNextFile();
  while (entry) { String name = String(entry.name()); if (name.endsWith(".json")) arr.add(name); entry = root.openNextFile(); }
  String out; serializeJson(d, out); server.send(200, "application/json", out);
}

void handleAPILoad() {
  if (server.method() != HTTP_POST) { server.send(405, "text/plain", "Method Not Allowed"); return; }
  String file = server.arg("file");
  if (file.length() > 0 && LittleFS.exists("/" + file)) {
    loadPlay("/" + file);
    server.send(200, "application/json", "{\"ok\":1,\"name\":\"" + playName + "\",\"total\":" + String(totalSubs) + "}");
  } else { server.send(404, "application/json", "{\"ok\":0,\"error\":\"file not found\"}"); }
}

void handleAPIUpload() {
  if (server.method() != HTTP_POST) { server.send(405, "text/plain", "Method Not Allowed"); return; }
  String filename = server.arg("filename"), content = server.arg("content");
  if (filename.length() == 0 || content.length() == 0) { server.send(400, "application/json", "{\"ok\":0,\"error\":\"missing filename or content\"}"); return; }
  if (!filename.endsWith(".json")) filename += ".json";
  if (!filename.startsWith("/")) filename = "/" + filename;
  JsonDocument testDoc; if (deserializeJson(testDoc, content)) { server.send(400, "application/json", "{\"ok\":0,\"error\":\"invalid JSON\"}"); return; }
  File f = LittleFS.open(filename, "w"); if (!f) { server.send(500, "application/json", "{\"ok\":0,\"error\":\"cannot write file\"}"); return; }
  f.print(content); f.close();
  server.send(200, "application/json", "{\"ok\":1,\"file\":\"" + filename + "\"}");
}

void handleAPIDelete() {
  if (server.method() != HTTP_POST) { server.send(405, "text/plain", "Method Not Allowed"); return; }
  String file = server.arg("file");
  if (file.length() > 0 && LittleFS.exists("/" + file)) { LittleFS.remove("/" + file); server.send(200, "application/json", "{\"ok\":1}"); }
  else { server.send(404, "application/json", "{\"ok\":0,\"error\":\"file not found\"}"); }
}

void handleAPIDisplay() {
  if (server.method() != HTTP_POST) { server.send(405, "text/plain", "Method Not Allowed"); return; }
  String b64 = server.arg("bmp");
  if (b64.length() < 100) { server.send(400, "application/json", "{\"ok\":0,\"error\":\"bitmap too small\"}"); return; }
  static uint8_t buf[9600];
  int len = b64decode(b64, buf, sizeof(buf));
  if (len < 100) { server.send(400, "application/json", "{\"ok\":0,\"error\":\"decode failed\"}"); return; }
  int bmpW = buf[0] | (buf[1] << 8), bmpH = buf[2] | (buf[3] << 8);
  if (bmpW <= 0 || bmpW > TFT_W || bmpH <= 0 || bmpH > TFT_H) { server.send(400, "application/json", "{\"ok\":0,\"error\":\"bad dimensions\"}"); return; }
  stFillRect(0, 22, TFT_W, 148, C_BLACK);
  stDrawBitmap((TFT_W - bmpW) / 2, 22, buf + 4, bmpW, bmpH, C_WHITE, C_BLACK);
  server.send(200, "application/json", "{\"ok\":1}");
}

// ============ HTML PAGE ============
const char INDEX_HTML[] PROGMEM = R"=====(<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1.0,user-scalable=no">
<title>戏曲字幕控制台</title>
<style>
*{margin:0;padding:0;box-sizing:border-box}
:root{--bg:#0f0f0e;--surface:#1a1816;--elevated:#24211d;--border:#332e28;--text:#e8e4dd;--dim:#9e9588;--muted:#6b6258;--accent:#c0392b;--gold:#d4a017;--radius:12px;--radius-sm:8px}
body{font-family:system-ui,sans-serif;background:var(--bg);color:var(--text);min-height:100dvh;padding:8px;max-width:800px;margin:0 auto}
.topbar{display:flex;align-items:center;justify-content:space-between;padding:10px 14px;background:var(--surface);border:1px solid var(--border);border-radius:var(--radius);margin-bottom:8px;gap:8px;flex-wrap:wrap}
.brand{display:flex;align-items:center;gap:8px}
.brand .icon{width:34px;height:34px;border-radius:8px;background:linear-gradient(135deg,#c0392b,#d4a017);display:flex;align-items:center;justify-content:center;font-size:18px}
.brand h1{font-size:14px;font-weight:600}
.brand span{font-size:10px;color:var(--dim);display:block}
.status{display:flex;align-items:center;gap:6px;font-size:11px;padding:4px 10px;border-radius:14px;font-weight:500}
.status.on{background:rgba(92,184,120,.12);color:#5cb878}
.status.off{background:rgba(224,85,85,.12);color:#e05555}
.status .dot{width:7px;height:7px;border-radius:50%}
.status.on .dot{background:#5cb878}.status.off .dot{background:#e05555}
.tab-bar{display:flex;gap:4px;margin-bottom:8px;background:var(--surface);border:1px solid var(--border);border-radius:var(--radius);padding:4px;overflow-x:auto}
.tab-btn{flex:1;min-width:70px;padding:8px 6px;border:none;border-radius:8px;background:transparent;color:var(--dim);font-size:11px;font-weight:600;cursor:pointer;transition:all .2s;font-family:inherit;white-space:nowrap}
.tab-btn.active{background:var(--accent);color:#fff}
.tab-btn:hover:not(.active){color:var(--text)}
.panel{background:var(--surface);border:1px solid var(--border);border-radius:var(--radius);padding:14px;margin-bottom:8px}
.panel h3{font-size:11px;font-weight:600;color:var(--dim);margin-bottom:10px;text-transform:uppercase;letter-spacing:.5px}
.tab-content{display:none}
.tab-content.active{display:block}
.sub-preview{background:#000;border-radius:var(--radius-sm);padding:20px 16px;text-align:center;margin-bottom:10px;border:2px solid var(--border);min-height:140px;display:flex;flex-direction:column;justify-content:center}
.sub-preview .cn-text{font-size:26px;font-weight:700;color:#fff;line-height:1.6;letter-spacing:2px}
.sub-preview .en-text{font-size:13px;color:#aaa;margin-top:8px;line-height:1.4}
.sub-preview .sub-placeholder{color:var(--muted);font-size:14px}
.play-info{display:flex;align-items:center;justify-content:space-between;padding:8px 12px;background:var(--elevated);border-radius:var(--radius-sm);margin-bottom:10px;flex-wrap:wrap;gap:6px}
.play-info .pi-name{font-weight:600;font-size:13px}
.play-info .pi-progress{font-size:11px;color:var(--dim)}
.play-info .pi-badge{padding:2px 8px;border-radius:10px;font-size:10px;font-weight:600}
.play-info .pi-badge.auto{background:rgba(212,160,23,.15);color:var(--gold)}
.play-info .pi-badge.manual{background:rgba(110,110,110,.15);color:var(--muted)}
.prog-wrap{display:flex;align-items:center;gap:8px;margin-bottom:10px}
.prog-bar{flex:1;height:4px;background:var(--border);border-radius:2px;overflow:hidden}
.prog-fill{height:100%;background:var(--gold);border-radius:2px;transition:width .3s}
.prog-num{font-size:11px;font-weight:600;font-variant-numeric:tabular-nums;width:50px;text-align:right}
.ctrl-row{display:flex;gap:8px;margin-bottom:8px}
.ctrl-row.center{justify-content:center}
.jump-row{display:flex;align-items:center;gap:6px;justify-content:center}
.file-item{display:flex;align-items:center;justify-content:space-between;padding:8px 12px;background:var(--elevated);border-radius:var(--radius-sm);margin-top:4px;border:1px solid transparent;cursor:pointer;transition:all .2s}
.file-item:hover{border-color:var(--border)}
.file-item.active{border-color:var(--gold);background:rgba(212,160,23,.06)}
.file-item .fi-name{font-size:13px;font-weight:600}
.file-item .fi-info{font-size:10px;color:var(--dim)}
.upload-area{border:2px dashed var(--border);border-radius:var(--radius-sm);padding:20px;text-align:center;margin-top:8px;cursor:pointer;transition:border-color .2s}
.upload-area:hover{border-color:var(--gold)}
.upload-area textarea{width:100%;height:120px;background:var(--surface);border:1px solid var(--border);border-radius:4px;color:var(--text);font-size:11px;font-family:monospace;padding:8px;margin-top:8px;resize:vertical}
.upload-area input[type=file]{display:none}
.set-row{display:flex;align-items:center;gap:8px;padding:8px 10px;background:var(--elevated);border-radius:var(--radius-sm);margin-top:6px}
.set-row label{font-size:11px;font-weight:600;width:90px;flex-shrink:0}
.set-row input[type=range]{flex:1}
.set-row .set-val{width:50px;text-align:right;font-size:12px;font-weight:600;font-variant-numeric:tabular-nums}
.set-row select{padding:4px 8px;background:var(--surface);border:1px solid var(--border);border-radius:4px;color:var(--text);font-size:11px;font-family:inherit}
.btn{padding:8px 16px;border-radius:8px;border:none;font-size:12px;font-weight:600;cursor:pointer;transition:all .2s;font-family:inherit;display:inline-flex;align-items:center;gap:5px}
.btn-accent{background:var(--accent);color:#fff}.btn-accent:hover{opacity:.9}
.btn-accent:disabled{opacity:.4;cursor:not-allowed}
.btn-gold{background:var(--gold);color:#000}.btn-gold:hover{opacity:.9}
.btn-outline{background:transparent;border:1px solid var(--border);color:var(--text)}
.btn-outline:hover{background:rgba(255,255,255,.04)}
.btn-sm{padding:5px 10px;font-size:10px;border-radius:6px}
.btn-lg{padding:14px 32px;font-size:18px;border-radius:var(--radius)}
.btn-row{display:flex;gap:6px;flex-wrap:wrap;margin-top:10px}
.toast{position:fixed;top:12px;left:50%;transform:translateX(-50%);padding:8px 18px;border-radius:20px;font-size:12px;font-weight:600;background:var(--elevated);color:var(--text);z-index:999;border:1px solid var(--border);pointer-events:none;opacity:0;transition:opacity .3s}
.toast.show{opacity:1}
.toast.ok{border-color:#5cb878;color:#5cb878}
.toast.err{border-color:#e05555;color:#e05555}
</style>
</head>
<body>
<div class="topbar">
<div class="brand"><div class="icon">🎭</div><div><h1>戏曲字幕控制台</h1><span>棱镜投影 · TFT字幕 · WiFi遥控</span></div></div>
<div class="status off" id="connStatus"><span class="dot"></span><span id="connText">未连接</span></div>
</div>
<div class="tab-bar">
<button class="tab-btn active" data-tab="ctrl">🎬 演出控制</button>
<button class="tab-btn" data-tab="scripts">📜 剧本管理</button>
<button class="tab-btn" data-tab="settings">⚙️ 设置</button>
</div>
<div class="tab-content active" id="tab-ctrl">
<div class="panel">
<div class="play-info">
<span class="pi-name" id="playName">未加载剧本</span>
<span class="pi-badge manual" id="modeBadge">手动</span>
<span class="pi-progress" id="subProgress">-/-</span>
</div>
<div class="sub-preview" id="subPreview"><div class="sub-placeholder">请先选择剧本</div></div>
<div class="prog-wrap"><div class="prog-bar"><div class="prog-fill" id="progFill" style="width:0%"></div></div><span class="prog-num" id="progNum">0/0</span></div>
<div class="ctrl-row center">
<button class="btn btn-outline btn-lg" onclick="sendCmd('prev')">◀</button>
<button class="btn btn-accent btn-lg" onclick="toggleAuto()" id="btnAuto">▶ 自动</button>
<button class="btn btn-outline btn-lg" onclick="sendCmd('next')">▶</button>
</div>
<div class="jump-row">
<span style="font-size:11px;color:var(--dim)">跳转到第</span>
<input type="number" id="jumpNum" min="1" value="1" style="width:50px;padding:4px 8px;background:var(--surface);border:1px solid var(--border);border-radius:4px;color:var(--text);font-size:12px;text-align:center;font-family:inherit">
<span style="font-size:11px;color:var(--dim)">句</span>
<button class="btn btn-outline btn-sm" onclick="sendCmd('goto',''+($('#jumpNum').value-1))">跳转</button>
</div>
</div>
</div>
<div class="tab-content" id="tab-scripts">
<div class="panel"><h3>📜 已存剧本</h3><div id="fileList"><div style="color:var(--dim);font-size:12px;padding:10px">加载中...</div></div></div>
<div class="panel"><h3>📤 上传新剧本</h3>
<div class="upload-area" id="uploadArea" onclick="$('#fileInput').click()">
<div style="font-size:24px;margin-bottom:4px">📁</div><div style="font-size:12px">点击选择 JSON 文件或粘贴内容</div>
<input type="file" id="fileInput" accept=".json" onchange="uploadFile(this)">
<textarea id="jsonPaste" placeholder="或直接粘贴 JSON 内容..." onclick="event.stopPropagation()"></textarea>
<button class="btn btn-gold btn-sm" style="margin-top:8px" onclick="event.stopPropagation();uploadPaste()">上传粘贴内容</button>
</div></div>
</div>
<div class="tab-content" id="tab-settings">
<div class="panel"><h3>⚙️ 显示设置</h3>
<div class="set-row"><label>屏幕亮度</label><input type="range" id="brightness" min="10" max="255" value="255" oninput="sendCmd('brightness',this.value);$('#brightVal').textContent=this.value"><span class="set-val" id="brightVal">255</span></div>
<div class="set-row"><label>自动间隔</label><input type="range" id="interval" min="2" max="30" value="5" oninput="$('#intVal').textContent=this.value+'s'"><span class="set-val" id="intVal">5s</span><button class="btn btn-outline btn-sm" onclick="sendCmd('interval',$('#interval').value)">应用</button></div>
<div class="set-row"><label>英文翻译</label><select id="showEnglish" onchange="sendCmd('english',this.value)"><option value="1">显示</option><option value="0">隐藏</option></select></div>
<div class="set-row"><label>屏幕开关</label><select id="displayOn" onchange="sendCmd('display',this.value)"><option value="1">开启</option><option value="0">关闭</option></select></div>
<div class="btn-row"><button class="btn btn-outline btn-sm" onclick="saveConfig()">💾 保存配置</button></div>
</div>
</div>
<div class="toast" id="toast"></div>
<canvas id="renderCanvas" width="300" height="148" style="display:none"></canvas>
<script>
const $=s=>document.querySelector(s),$$=s=>document.querySelectorAll(s);
let toastTimer,pollTimer;
let state={playName:'',subIndex:0,totalSubs:0,autoMode:false,interval:5,brightness:255,showEnglish:true,displayOn:true,cn:'',en:''};
let lastSentCn='';
function toast(msg,type){
const el=$('#toast');el.textContent=msg;el.className='toast show '+(type||'');
clearTimeout(toastTimer);toastTimer=setTimeout(()=>el.classList.remove('show'),2000);
}
async function sendCmd(key,val){
try{
const body=new URLSearchParams();body.append(key,val||'1');
await fetch('/api/control',{method:'POST',body});
if(key==='next'||key==='prev'||key==='goto'){pollState();}
else if(key==='brightness')state.brightness=parseInt(val);
else if(key==='interval')state.interval=parseInt(val);
else if(key==='english')state.showEnglish=val==='1';
else if(key==='display')state.displayOn=val==='1';
}catch(e){}
}
async function toggleAuto(){
if(!state.autoMode)await sendCmd('auto','1');
else await sendCmd('auto','0');
}
function renderCnBitmap(text){
const c=$('#renderCanvas'),ctx=c.getContext('2d');
ctx.fillStyle='#000';ctx.fillRect(0,0,c.width,c.height);
ctx.fillStyle='#fff';ctx.textBaseline='top';
// Auto-wrap Chinese to fit canvas width
function wrapText(txt,fs){
ctx.font='bold '+fs+'px "PingFang SC","Microsoft YaHei","Noto Sans SC",sans-serif';
const maxW=c.width-10;
let lines=[],line='';
for(let i=0;i<txt.length;i++){
let ch=txt[i];
if(ch==='\n'){if(line)lines.push(line);line='';continue}
let probe=line+ch;
if(ctx.measureText(probe).width>maxW&&line.length>0){lines.push(line);line=ch}
else{line=probe}
}
if(line)lines.push(line);
return lines;
}
const sizes=[52,44,38,32,28];
let bestLines=null,bestSize=28;
for(let fs of sizes){
let lines=wrapText(text,fs);
if(lines.length*(fs+4)<=c.height-8){bestLines=lines;bestSize=fs;break}
}
if(!bestLines){bestLines=wrapText(text,bestSize)}
ctx.font='bold '+bestSize+'px "PingFang SC","Microsoft YaHei","Noto Sans SC",sans-serif';
let lh=bestSize+4,totalH=bestLines.length*lh;
let y=Math.floor((c.height-totalH)/2);
for(let l of bestLines){
let m=ctx.measureText(l);
ctx.fillText(l,Math.floor((c.width-m.width)/2),y);
y+=lh;
}
const imgData=ctx.getImageData(0,0,c.width,c.height);
const bytes=[c.width&0xFF,(c.width>>8)&0xFF,c.height&0xFF,(c.height>>8)&0xFF];
for(let py=0;py<c.height;py++){
for(let px=0;px<c.width;px+=8){
let b=0;
for(let bit=0;bit<8;bit++){
if(px+bit<c.width){
const i=((py*c.width)+(px+bit))*4;
b|=(imgData.data[i]>128?(0x80>>bit):0);
}
}
bytes.push(b);
}
}
let b64='';
for(let i=0;i<bytes.length;i+=3){
const a=bytes[i],b2=i+1<bytes.length?bytes[i+1]:0,c2=i+2<bytes.length?bytes[i+2]:0;
b64+='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'[a>>2];
b64+='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'[((a&3)<<4)|(b2>>4)];
b64+='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'[((b2&15)<<2)|(c2>>6)];
b64+='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'[c2&63];
}
return b64;
}
async function sendBitmap(text){
if(text===lastSentCn)return;lastSentCn=text;
const b64=renderCnBitmap(text);
try{await fetch('/api/display',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'bmp='+encodeURIComponent(b64)});}
catch(e){}
}
async function pollState(){
try{
const r=await fetch('/api/state');const d=await r.json();
const prevCn=state.cn;state=d;updateUI();
$('#connStatus').className='status on';$('#connText').textContent='已连接';
if(state.cn&&state.cn!==prevCn)sendBitmap(state.cn);
}catch(e){$('#connStatus').className='status off';$('#connText').textContent='未连接';}
}
function updateUI(){
$('#playName').textContent=state.playName||'未加载剧本';
$('#subProgress').textContent=(state.subIndex+1)+'/'+state.totalSubs;
$('#modeBadge').textContent=state.autoMode?'自动 '+state.interval+'s':'手动';
$('#modeBadge').className='pi-badge '+(state.autoMode?'auto':'manual');
$('#btnAuto').textContent=state.autoMode?'⏸ 暂停自动':'▶ 自动';
$('#progNum').textContent=(state.subIndex+1)+'/'+state.totalSubs;
$('#brightVal').textContent=state.brightness;$('#intVal').textContent=state.interval+'s';
$('#showEnglish').value=state.showEnglish?'1':'0';
$('#displayOn').value=state.displayOn?'1':'0';
$('#brightness').value=state.brightness;$('#interval').value=state.interval;
const pct=state.totalSubs>0?(state.subIndex/state.totalSubs*100):0;
$('#progFill').style.width=pct+'%';$('#jumpNum').max=state.totalSubs;
if(state.cn){
$('#subPreview').innerHTML='<div class="cn-text">'+escHtml(state.cn)+'</div>'+
(state.showEnglish&&state.en?'<div class="en-text">'+escHtml(state.en)+'</div>':'');
sendBitmap(state.cn);
}else{$('#subPreview').innerHTML='<div class="sub-placeholder">请先选择剧本</div>'}
}
function escHtml(s){return s.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');}
async function loadFiles(){
try{
const r=await fetch('/api/files');const d=await r.json();const list=$('#fileList');
if(!d.files||d.files.length===0){list.innerHTML='<div style="color:var(--dim);font-size:12px;padding:10px">暂无剧本，请上传</div>';return}
list.innerHTML=d.files.map(f=>'<div class="file-item'+(f===state.playName||('/'+f)===state.playName?' active':'')+'" onclick="loadPlay(\''+f+'\')"><span class="fi-name">'+f.replace('.json','')+'</span><button class="btn btn-outline btn-sm" onclick="event.stopPropagation();deleteFile(\''+f+'\')">🗑</button></div>').join('');
}catch(e){}
}
async function loadPlay(file){
try{
const r=await fetch('/api/load',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'file='+encodeURIComponent(file)});
const d=await r.json();if(d.ok)toast('已加载: '+d.name+' ('+d.total+'句)','ok');
lastSentCn='';pollState();loadFiles();
}catch(e){toast('加载失败','err')}
}
async function deleteFile(file){
if(!confirm('删除 '+file+' ?'))return;
try{await fetch('/api/delete',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'file='+encodeURIComponent(file)});loadFiles();toast('已删除');}catch(e){toast('删除失败','err')}
}
function uploadFile(input){
const file=input.files[0];if(!file)return;const reader=new FileReader();
reader.onload=async()=>{
try{const body=new URLSearchParams();body.append('filename',file.name);body.append('content',reader.result);
const r=await fetch('/api/upload',{method:'POST',body});const d=await r.json();
if(d.ok){toast('上传成功','ok');loadFiles();$('#jsonPaste').value='';}else toast(d.error||'上传失败','err');}catch(e){toast('上传失败','err')}
};reader.readAsText(file);
}
async function uploadPaste(){
const content=$('#jsonPaste').value.trim();if(!content){toast('请粘贴JSON内容','err');return}
const name=prompt('剧本文件名（不含扩展名）:','new-play');if(!name)return;
try{const body=new URLSearchParams();body.append('filename',name+'.json');body.append('content',content);
const r=await fetch('/api/upload',{method:'POST',body});const d=await r.json();
if(d.ok){toast('上传成功','ok');loadFiles();$('#jsonPaste').value='';}else toast(d.error||'上传失败','err');}catch(e){toast('上传失败','err')}
}
function saveConfig(){const cfg={brightness:state.brightness,interval:state.interval,showEnglish:state.showEnglish};localStorage.setItem('operaConfig',JSON.stringify(cfg));toast('配置已保存到浏览器','ok')}
function loadConfig(){
try{const cfg=JSON.parse(localStorage.getItem('operaConfig'));
if(cfg){if(cfg.interval){$('#interval').value=cfg.interval;$('#intVal').textContent=cfg.interval+'s';sendCmd('interval',cfg.interval);}
if(cfg.brightness){$('#brightness').value=cfg.brightness;$('#brightVal').textContent=cfg.brightness;sendCmd('brightness',cfg.brightness);}
if(cfg.showEnglish!==undefined){$('#showEnglish').value=cfg.showEnglish?'1':'0';sendCmd('english',cfg.showEnglish?'1':'0');}}}catch(e){}
}
$$('.tab-btn').forEach(btn=>{btn.addEventListener('click',()=>{$$('.tab-btn').forEach(b=>b.classList.remove('active'));btn.classList.add('active');$$('.tab-content').forEach(c=>c.classList.remove('active'));$('#tab-'+btn.dataset.tab).classList.add('active');if(btn.dataset.tab==='scripts')loadFiles();})});
document.addEventListener('keydown',e=>{if(e.key==='ArrowRight'||e.key===' '){e.preventDefault();sendCmd('next');}if(e.key==='ArrowLeft'){e.preventDefault();sendCmd('prev');}if(e.key==='a'&&!e.ctrlKey&&!e.metaKey){e.preventDefault();toggleAuto();}});
async function init(){loadConfig();await pollState();updateUI();loadFiles();pollTimer=setInterval(pollState,800);}
init();
</script>
</body>
</html>
)=====";

// ============ SETUP ============
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== Opera Subtitle ESP32-S3 ===");

  // LittleFS
  if (!LittleFS.begin(true)) { Serial.println("LittleFS mount failed"); }
  else { Serial.println("LittleFS: OK"); }

  // SPI for ST7789
  SPI.begin(TFT_SCLK, -1, TFT_MOSI, TFT_CS);
  Serial.println("SPI: SCK=" + String(TFT_SCLK) + " MOSI=" + String(TFT_MOSI));

  // Init ST7789
  stInit();
  stFillScreen(C_BLACK);
  stDrawString(100, 90, "Opera Subtitle", C_WHITE, 2);
  stDrawString(100, 120, "OperaSubtitle", C_WHITE, 2);
  stDrawString(70, 180, "OperaSubtitle / 12345678", C_WHITE, 1);
  Serial.println("Display: ST7789 320x240 HW SPI OK");

  // Backlight: hardwired to 3.3V (no PWM control)
  Serial.println("Backlight: 3.3V (hardwired)");

  // WiFi AP
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.print("AP SSID: "); Serial.println(AP_SSID);
  Serial.print("AP IP:   "); Serial.println(WiFi.softAPIP());

  // HTTP Routes
  server.on("/", handleRoot);
  server.on("/api/state", handleAPIState);
  server.on("/api/control", handleAPIControl);
  server.on("/api/display", handleAPIDisplay);
  server.on("/api/files", handleAPIFiles);
  server.on("/api/load", handleAPILoad);
  server.on("/api/upload", handleAPIUpload);
  server.on("/api/delete", handleAPIDelete);
  server.begin();
  Serial.println("HTTP :80 -> http://192.168.4.1");

  // Auto-load first play from LittleFS, or built-in fallback
  bool loaded = false;
  File root = LittleFS.open("/");
  File entry = root.openNextFile();
  while (entry) {
    String name = String(entry.name());
    if (name.endsWith(".json")) { loadPlay("/" + name); loaded = true; break; }
    entry = root.openNextFile();
  }

  if (!loaded) {
    const char* builtin = R"=====(
{
  "name": "贵妃醉酒·海岛冰轮",
  "subs": [
    {"cn":"海岛冰轮初转腾","en":"The icy moon rises over the sea isle"},
    {"cn":"见玉兔","en":"Behold the jade hare"},
    {"cn":"玉兔又早东升","en":"The jade hare ascends the eastern sky"},
    {"cn":"那冰轮离海岛","en":"The icy moon leaves the sea isle"},
    {"cn":"乾坤分外明","en":"Heaven and earth are brightly lit"},
    {"cn":"皓月当空","en":"The bright moon hangs overhead"},
    {"cn":"恰便似嫦娥离月宫","en":"Just like Chang'e descending from her moon palace"},
    {"cn":"奴似嫦娥离月宫","en":"I am like Chang'e leaving the moon palace"},
    {"cn":"好一似嫦娥下九重","en":"As if Chang'e descends from the ninth heaven"},
    {"cn":"清清冷落在广寒宫","en":"Cold and lonely in the vast Moon Palace"},
    {"cn":"玉石桥斜倚把栏杆靠","en":"Leaning against the jade bridge railing"},
    {"cn":"鸳鸯来戏水","en":"Mandarin ducks play in the water"},
    {"cn":"金色鲤鱼在水面朝","en":"Golden carp leap toward the water's surface"},
    {"cn":"长空雁","en":"Wild geese cross the vast sky"},
    {"cn":"雁儿飞","en":"The geese fly on"},
    {"cn":"闻奴的声音落花荫","en":"Hearing my voice, they land among the flowers"}
  ]
}
)=====";
    DeserializationError err = deserializeJson(doc, builtin);
    if (!err) {
      playName = doc["name"] | "未命名";
      cnSubs.clear(); enSubs.clear();
      JsonArray subs = doc["subs"].as<JsonArray>();
      for (JsonObject sub : subs) {
        cnSubs.push_back(sub["cn"] | "");
        enSubs.push_back(sub["en"] | "");
      }
      totalSubs = cnSubs.size(); subIndex = 0;
      Serial.println("Loaded built-in: " + playName + " (" + String(totalSubs) + " subs)");
    }
  }

  stFillScreen(C_BLACK);  // clear splash before first render
  renderLocal();
  Serial.println("Ready.");
}

// ============ LOOP ============
void loop() {
  server.handleClient();
  if (autoMode && totalSubs > 0) {
    unsigned long now = millis();
    if (now - lastAutoTick >= (unsigned long)(autoInterval * 1000)) {
      lastAutoTick = now;
      subIndex = (subIndex + 1) % totalSubs;
      renderLocal();
    }
  }
}
