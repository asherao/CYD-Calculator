// ============================================================================
//  CYD-Calculator v1.3 — a simple, standard calculator for Cheap Yellow Displays
//  v1.3: the version number is shown in the app (bottom-left of the
//  display, and in the Settings header). Real-world check complete
//  Nov 28, 2026 — flashed and run on the reference hardware.
//  v1.1: repeat-= (press = again to repeat the last operation), long-press
//  backspace = clear entry, thousands separators in the display, tap the
//  display to dim/brighten, 5 rapid taps on the display = recalibrate.
//  v1.2: calibration text centred on screen; rotation is picked on a
//  confirm screen (cycle to the rotation you want, then CONFIRM — nothing
//  changes until you do); separate Dim brightness setting in Settings.
//
//  Board:   ESP32-2432S028R (2.8" dual-USB CYD) by default; Settings carries
//           the toggles other CYD variants need (colour order, invert,
//           rotation, brightness, touch calibration).
//  IDE:     Board "ESP32 Dev Module", Partition Scheme
//           "Minimal SPIFFS (1.9MB APP with OTA)" — required if you run it
//           through CYD-Launcher (export the .bin: Sketch > Export Compiled
//           Binary) and harmless if you flash it standalone by USB.
//  Library: TFT_eSPI with the User_Setup.h from the setups/ folder next to
//           this sketch copied over libraries/TFT_eSPI/User_Setup.h.
//           ESP32 core 2.0.17 is the known-good core for the reference CYDs.
//
//  Layout (portrait 240x320, adapts to landscape): expression line + big
//  entry display on top, SET button top-right, then a standard 4x5 keypad:
//      C    <-    %    /
//      7    8     9    x
//      4    5     6    -
//      1    2     3    +
//      +/-  0     .    =
//  (ASCII labels on purpose: the TFT_eSPI fonts have no division/backspace
//  glyphs, so the keys use /, x and <- instead of fancy symbols.)
//
//  Themes: Dark (default), Light, Redshift (all-red, night friendly), Color.
//  Everything in Settings is saved to NVS and survives power cycles.
// ============================================================================

#include <SPI.h>
#include <TFT_eSPI.h>
#include <Preferences.h>
#include <esp_ota_ops.h>   // CYD-Launcher return snippet (see setup())
#include <math.h>

#define APP_VERSION "1.3"   // shown in the app; keep in step with meta.txt

// ---------------------------------------------------------------------------
//  Settings — declared BEFORE the first function definition on purpose:
//  the Arduino IDE hoists function prototypes to the top of the file, and a
//  struct defined later fails with "does not name a type".
// ---------------------------------------------------------------------------
enum ThemeMode { THEME_DARK = 0, THEME_LIGHT = 1, THEME_RED = 2, THEME_COLOR = 3 };

struct Settings {
  uint8_t theme    = THEME_DARK;
  bool    rgbOrder = false;  // false = BGR (the reference panel, matches the
                             // setups/ User_Setup TFT_BGR); true = RGB,
                             // swaps red/blue in software for RGB panels
  bool    invert   = false;  // true = tft.invertDisplay(true); panels that
                             // look like a photo negative need this flipped
  uint8_t bright   = 255;    // backlight PWM 1-255 (bright level)
  uint8_t dimBright = 64;    // backlight PWM for the tap-display dim level
  uint8_t rotation = 0;      // 0 = portrait 240x320, 1 = landscape 320x240
  float   cal[4][6]    = {}; // touch affine map per rotation
  bool    calValid[4]  = {false, false, false, false};
};

// One resolved set of colours for a theme. All values pass through
// fixColour() so the RGB/BGR setting applies to every pixel drawn.
struct Palette {
  uint16_t bg, entryText, exprText, setText, setBorder;
  uint16_t numBtn, numText;      // digits, ., +/-
  uint16_t opBtn, opText;        // <-, %, /, x, -, +
  uint16_t cBtn, cText;          // C
  uint16_t eqBtn, eqText;        // =
  uint16_t rowLine, valueText;   // settings screen
};

#define TFT_BL_PIN 21
#define TOUCH_CLK_PIN  25
#define TOUCH_MOSI_PIN 32
#define TOUCH_MISO_PIN 39
#define TOUCH_CS_PIN   33
#define TOUCH_IRQ_PIN  36

TFT_eSPI tft = TFT_eSPI();
Preferences prefs;
Settings S;                      // globals are NOT hoisted: declare above use

// Calculator state
String   entryStr  = "0";        // what the big display shows
String   exprStr   = "";         // small line: "12 +" while an op is pending
double   acc       = 0;          // accumulated left-hand value
char     pendingOp = 0;          // 0, '+', '-', 'x', '/'
bool     freshEntry = true;      // next digit starts a new number
bool     errorState = false;
char     lastOp    = 0;          // repeat-=: operation/rhs of the last =
double   lastRhs   = 0;
bool     isDim     = false;      // tap-display dim state (not persisted)
int      dispTapCount = 0;       // 5 rapid display taps = recalibrate
unsigned long dispTapLast = 0;

// UI state
bool inSettings   = false;
bool resetArmed   = false;       // Settings > Reset needs a second tap
bool rotatePick   = false;       // rotation confirm screen is showing
uint8_t pendingRot = 0;          // rotation chosen there, not yet applied

// Keypad definition, row-major. kind: 0 number, 1 op, 2 C, 3 equals
struct KeyDef { const char* label; char action; uint8_t kind; };
const KeyDef KEYS[20] = {
  {"C",   'C', 2}, {"<-",  'B', 1}, {"%",   'P', 1}, {"/", '/', 1},
  {"7",   '7', 0}, {"8",   '8', 0}, {"9",   '9', 0}, {"x", 'x', 1},
  {"4",   '4', 0}, {"5",   '5', 0}, {"6",   '6', 0}, {"-", '-', 1},
  {"1",   '1', 0}, {"2",   '2', 0}, {"3",   '3', 0}, {"+", '+', 1},
  {"+/-", 'N', 0}, {"0",   '0', 0}, {".",   '.', 0}, {"=", '=', 3},
};

// ---------------------------------------------------------------------------
//  Settings persistence (NVS)
// ---------------------------------------------------------------------------
void saveSettings() {
  prefs.begin("cydcalc", false);
  prefs.putUChar("theme", S.theme);
  prefs.putBool("rgb", S.rgbOrder);
  prefs.putBool("inv", S.invert);
  prefs.putUChar("bright", S.bright);
  prefs.putUChar("dim", S.dimBright);
  prefs.putUChar("rot", S.rotation);
  prefs.putBytes("cal", S.cal, sizeof(S.cal));
  prefs.putBytes("calv", S.calValid, sizeof(S.calValid));
  prefs.end();
}

void loadSettings() {
  prefs.begin("cydcalc", true);
  S.theme    = prefs.getUChar("theme", S.theme) % 4;
  S.rgbOrder = prefs.getBool("rgb", S.rgbOrder);
  S.invert   = prefs.getBool("inv", S.invert);
  S.bright   = prefs.getUChar("bright", S.bright);
  S.dimBright = prefs.getUChar("dim", S.dimBright);
  S.rotation = prefs.getUChar("rot", S.rotation) & 3;
  if (S.bright < 1) S.bright = 1;
  if (S.dimBright < 5) S.dimBright = 5;
  prefs.getBytes("cal", S.cal, sizeof(S.cal));
  prefs.getBytes("calv", S.calValid, sizeof(S.calValid));
  prefs.end();
}

// ---------------------------------------------------------------------------
//  Colour helpers
// ---------------------------------------------------------------------------
// Swap red/blue channels of an RGB565 colour. The reference panel is BGR (the
// setups/ file tells TFT_eSPI so, and colours are correct untouched). A
// panel wired RGB shows reds and blues swapped with that setup — setting
// Colour order to RGB swaps them back here, in software, for every colour.
uint16_t fixColour(uint16_t c) {
  if (!S.rgbOrder) return c;
  uint16_t r = (c >> 11) & 0x1F;
  uint16_t g = (c >> 5) & 0x3F;
  uint16_t b = c & 0x1F;
  return (uint16_t)((b << 11) | (g << 5) | r);
}

uint16_t C565(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

Palette palette() {
  Palette p;
  switch (S.theme) {
    case THEME_LIGHT:
      p.bg = C565(242,242,244); p.entryText = C565(17,17,17);
      p.exprText = C565(138,138,142); p.setText = C565(224,123,0);
      p.setBorder = C565(216,216,220);
      p.numBtn = C565(255,255,255); p.numText = C565(17,17,17);
      p.opBtn = C565(227,227,232);  p.opText = C565(224,123,0);
      p.cBtn = C565(255,255,255);   p.cText = C565(217,48,37);
      p.eqBtn = C565(255,159,10);   p.eqText = C565(255,255,255);
      p.rowLine = C565(216,216,220); p.valueText = C565(224,123,0);
      break;
    case THEME_RED:   // Redshift: black + reds only, easy on night eyes
      p.bg = C565(0,0,0);       p.entryText = C565(255,45,26);
      p.exprText = C565(143,20,8); p.setText = C565(255,45,26);
      p.setBorder = C565(64,10,4);
      p.numBtn = C565(28,3,0);  p.numText = C565(255,45,26);
      p.opBtn = C565(38,5,0);   p.opText = C565(255,45,26);
      p.cBtn = C565(28,3,0);    p.cText = C565(255,80,64);
      p.eqBtn = C565(92,13,2);  p.eqText = C565(255,106,85);
      p.rowLine = C565(64,10,4); p.valueText = C565(255,45,26);
      break;
    case THEME_COLOR:
      p.bg = C565(14,26,46);    p.entryText = C565(255,255,255);
      p.exprText = C565(127,166,217); p.setText = C565(255,214,10);
      p.setBorder = C565(39,74,117);
      p.numBtn = C565(29,47,71);  p.numText = C565(255,255,255);
      p.opBtn = C565(39,74,117);  p.opText = C565(158,203,255);
      p.cBtn = C565(90,35,32);    p.cText = C565(255,122,110);
      p.eqBtn = C565(31,122,61);  p.eqText = C565(255,255,255);
      p.rowLine = C565(39,74,117); p.valueText = C565(255,214,10);
      break;
    default:  // THEME_DARK
      p.bg = C565(18,18,20);    p.entryText = C565(255,255,255);
      p.exprText = C565(142,142,147); p.setText = C565(255,159,10);
      p.setBorder = C565(58,58,60);
      p.numBtn = C565(44,44,46);  p.numText = C565(255,255,255);
      p.opBtn = C565(58,58,60);   p.opText = C565(255,159,10);
      p.cBtn = C565(44,44,46);    p.cText = C565(255,105,97);
      p.eqBtn = C565(255,159,10); p.eqText = C565(255,255,255);
      p.rowLine = C565(44,44,46); p.valueText = C565(255,159,10);
      break;
  }
  p.bg = fixColour(p.bg);             p.entryText = fixColour(p.entryText);
  p.exprText = fixColour(p.exprText); p.setText = fixColour(p.setText);
  p.setBorder = fixColour(p.setBorder);
  p.numBtn = fixColour(p.numBtn);     p.numText = fixColour(p.numText);
  p.opBtn = fixColour(p.opBtn);       p.opText = fixColour(p.opText);
  p.cBtn = fixColour(p.cBtn);         p.cText = fixColour(p.cText);
  p.eqBtn = fixColour(p.eqBtn);       p.eqText = fixColour(p.eqText);
  p.rowLine = fixColour(p.rowLine);   p.valueText = fixColour(p.valueText);
  return p;
}

const char* themeName(uint8_t t) {
  switch (t % 4) {
    case THEME_LIGHT: return "Light";
    case THEME_RED:   return "Redshift";
    case THEME_COLOR: return "Color";
    default:          return "Dark";
  }
}

const char* rotationName(uint8_t r) {
  switch (r & 3) {
    case 1:  return "Landscape";
    case 2:  return "Portrait flip";
    case 3:  return "Landscape flip";
    default: return "Portrait";
  }
}

// ---------------------------------------------------------------------------
//  Backlight (PWM on GPIO 21). Core 2.0.17 uses ledcSetup/ledcAttachPin;
//  core 3.x renamed it ledcAttach — keep both, like the other CYD sketches.
// ---------------------------------------------------------------------------
void setBacklight(uint8_t v) { ledcWrite(0, v); }

void initBacklight() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(TFT_BL_PIN, 5000, 8);
#else
  ledcSetup(0, 5000, 8);
  ledcAttachPin(TFT_BL_PIN, 0);
#endif
  setBacklight(S.bright);
}

// Tap-the-display dim uses its own Settings level (Dim brightness).
uint8_t dimLevel() { return S.dimBright; }
void applyBacklight() { setBacklight(isDim ? dimLevel() : S.bright); }

// ---------------------------------------------------------------------------
//  TOUCH — built-in XPT2046 driver, BIT-BANG software SPI on the touch
//  chip's own pins (CLK 25, MOSI 32, MISO 39, CS 33, IRQ 36). Hardware SPI
//  fights TFT_eSPI's display pin mux and leaves touch silently dead — this
//  is the proven pattern from CYD-Helvetictoc / CYD-Launcher. Calibration
//  is an affine map fitted from 4 corner taps, stored per rotation.
// ---------------------------------------------------------------------------
inline void touchBegin() { digitalWrite(TOUCH_CS_PIN, LOW); delayMicroseconds(2); }
inline void touchEnd()   { digitalWrite(TOUCH_CS_PIN, HIGH); }

uint16_t touchReadChannel(uint8_t cmd) {
  for (int i = 7; i >= 0; i--) {
    digitalWrite(TOUCH_MOSI_PIN, (cmd >> i) & 1);
    digitalWrite(TOUCH_CLK_PIN, HIGH); delayMicroseconds(1);
    digitalWrite(TOUCH_CLK_PIN, LOW);  delayMicroseconds(1);
  }
  uint16_t v = 0;
  for (int i = 0; i < 16; i++) {
    digitalWrite(TOUCH_CLK_PIN, HIGH); delayMicroseconds(1);
    v = (uint16_t)((v << 1) | (digitalRead(TOUCH_MISO_PIN) ? 1 : 0));
    digitalWrite(TOUCH_CLK_PIN, LOW);  delayMicroseconds(1);
  }
  return (v >> 3) & 0x0FFF;
}

int touchPressureZ() {
  touchBegin();
  uint16_t z1 = touchReadChannel(0xB0);
  uint16_t z2 = touchReadChannel(0xC0);
  touchEnd();
  return (int)z1 + 4095 - (int)z2;
}

bool touchRawSample(uint16_t &rx, uint16_t &ry) {
  touchBegin();
  uint16_t z1 = touchReadChannel(0xB0);
  uint16_t z2 = touchReadChannel(0xC0);
  int z = (int)z1 + 4095 - (int)z2;
  if (z < 350) { touchEnd(); return false; }
  rx = touchReadChannel(0xD0);
  ry = touchReadChannel(0x90);
  touchReadChannel(0x90);
  touchEnd();
  return rx > 100 && rx < 4000 && ry > 100 && ry < 4000;
}

bool touchRawMedian(uint16_t &rx, uint16_t &ry) {
  uint16_t xs[5], ys[5]; int got = 0;
  for (int i = 0; i < 12 && got < 5; i++) {
    uint16_t x, y;
    if (touchRawSample(x, y)) { xs[got] = x; ys[got] = y; got++; }
    delay(2);
  }
  if (got < 3) return false;
  for (int i = 0; i < got - 1; i++)
    for (int j = i + 1; j < got; j++) {
      if (xs[j] < xs[i]) { uint16_t t = xs[i]; xs[i] = xs[j]; xs[j] = t; }
      if (ys[j] < ys[i]) { uint16_t t = ys[i]; ys[i] = ys[j]; ys[j] = t; }
    }
  rx = xs[got / 2]; ry = ys[got / 2];
  return true;
}

bool touchPressed() {
  if (digitalRead(TOUCH_IRQ_PIN) == LOW) return true;
  return touchPressureZ() > 350;
}

// Calibrated screen coordinates for the current rotation.
bool readTouch(int &sx, int &sy) {
  if (!S.calValid[S.rotation & 3]) return false;
  if (!touchPressed()) return false;
  uint16_t rx, ry;
  if (!touchRawMedian(rx, ry)) return false;
  const float* c = S.cal[S.rotation & 3];
  sx = constrain((int)lroundf(c[0] * rx + c[1] * ry + c[2]), 0, tft.width() - 1);
  sy = constrain((int)lroundf(c[3] * rx + c[4] * ry + c[5]), 0, tft.height() - 1);
  return true;
}

bool solveAxis(const float r[3][2], const float s[3], float out[3]) {
  float det = r[0][0] * (r[1][1] - r[2][1]) - r[0][1] * (r[1][0] - r[2][0])
            + (r[1][0] * r[2][1] - r[2][0] * r[1][1]);
  if (fabsf(det) < 1.0f) return false;
  out[0] = (s[0] * (r[1][1] - r[2][1]) - r[0][1] * (s[1] - s[2]) + (s[1] * r[2][1] - s[2] * r[1][1])) / det;
  out[1] = (r[0][0] * (s[1] - s[2]) - s[0] * (r[1][0] - r[2][0]) + (s[2] * r[1][0] - s[1] * r[2][0])) / det;
  out[2] = (r[0][0] * (r[1][1] * s[2] - r[2][1] * s[1]) - r[0][1] * (r[1][0] * s[2] - r[2][0] * s[1])
            + s[0] * (r[1][0] * r[2][1] - r[2][0] * r[1][1])) / det;
  return true;
}

void runCalibration() {
  Palette p = palette();
  const int W = tft.width(), H = tft.height(), M = 24;
  const int cornerX[4] = {M, W - M, M, W - M};
  const int cornerY[4] = {M, M, H - M, H - M};
  float rawPts[4][2];

  for (int c = 0; c < 4; c++) {
    tft.fillScreen(p.bg);
    tft.setTextColor(p.entryText, p.bg);
    // Words centred on screen (the + markers stay in the corners)
    tft.setFreeFont(&FreeSansBold12pt7b);
    tft.setCursor((W - tft.textWidth("Touch calibration")) / 2, H / 2 - 24);
    tft.print("Touch calibration");
    tft.setFreeFont(&FreeSans9pt7b);
    tft.setCursor((W - tft.textWidth("Tap the + marker,")) / 2, H / 2 + 2);
    tft.print("Tap the + marker,");
    { String line = "corner " + String(c + 1) + " of 4";
      tft.setCursor((W - tft.textWidth(line)) / 2, H / 2 + 22);
      tft.print(line); }
    int cx = cornerX[c], cy = cornerY[c];
    uint16_t mark = fixColour(C565(255, 0, 255));
    tft.drawCircle(cx, cy, 10, mark);
    tft.drawLine(cx - 14, cy, cx + 14, cy, mark);
    tft.drawLine(cx, cy - 14, cx, cy + 14, mark);
    while (!touchPressed()) delay(10);
    uint32_t sumX = 0, sumY = 0; int n = 0;
    unsigned long t0 = millis();
    while (touchPressed() && millis() - t0 < 3000) {
      uint16_t x, y;
      if (touchRawSample(x, y)) { sumX += x; sumY += y; n++; }
      delay(5);
    }
    if (n == 0) { c--; delay(400); continue; }
    rawPts[c][0] = (float)sumX / n;
    rawPts[c][1] = (float)sumY / n;
    tft.fillCircle(cx, cy, 6, fixColour(C565(0, 200, 0)));
    while (touchPressed()) delay(10);
    delay(200);
  }

  float scr[4][2] = {{(float)cornerX[0], (float)cornerY[0]}, {(float)cornerX[1], (float)cornerY[1]},
                     {(float)cornerX[2], (float)cornerY[2]}, {(float)cornerX[3], (float)cornerY[3]}};
  const int triA[3] = {0, 1, 2};
  const int triB[3] = {1, 3, 2};
  float coef[6] = {0, 0, 0, 0, 0, 0};
  bool ok = true;
  for (int half = 0; half < 2 && ok; half++) {
    const int* tri = half ? triB : triA;
    float r[3][2], sxArr[3], syArr[3], ax[3], ay[3];
    for (int i = 0; i < 3; i++) {
      r[i][0] = rawPts[tri[i]][0]; r[i][1] = rawPts[tri[i]][1];
      sxArr[i] = scr[tri[i]][0];   syArr[i] = scr[tri[i]][1];
    }
    ok = solveAxis(r, sxArr, ax) && solveAxis(r, syArr, ay);
    if (ok) for (int i = 0; i < 3; i++) { coef[i] += ax[i] / 2; coef[3 + i] += ay[i] / 2; }
  }

  tft.fillScreen(p.bg);
  tft.setTextColor(p.entryText, p.bg);
  tft.setFreeFont(&FreeSansBold12pt7b);
  if (ok) {
    memcpy(S.cal[S.rotation & 3], coef, sizeof(coef));
    S.calValid[S.rotation & 3] = true;
    saveSettings();
    tft.setCursor((W - tft.textWidth("Calibration saved.")) / 2, H / 2);
    tft.print("Calibration saved.");
  } else {
    tft.setCursor((W - tft.textWidth("Calibration failed.")) / 2, H / 2);
    tft.print("Calibration failed.");
    tft.setFreeFont(&FreeSans9pt7b);
    tft.setCursor((W - tft.textWidth("Run it again from Settings.")) / 2, H / 2 + 28);
    tft.print("Run it again from Settings.");
  }
  delay(1000);
}

// ---------------------------------------------------------------------------
//  Calculator logic — plain left-to-right, like a standard pocket calculator
// ---------------------------------------------------------------------------
String formatNumber(double v) {
  if (!isfinite(v)) return "Error";
  if (v == 0) return "0";
  char buf[32];
  if (fabs(v) < 1e15 && v == floor(v)) {
    snprintf(buf, sizeof(buf), "%lld", (long long)v);
  } else {
    snprintf(buf, sizeof(buf), "%.9g", v);
  }
  return String(buf);
}

// Display-only copy of the entry with thousands separators (12345.6 shows
// as 12,345.6). The stored entryStr never carries commas.
String displayEntry() {
  if (errorState) return entryStr;
  int dot = entryStr.indexOf('.');
  String intPart = (dot < 0) ? entryStr : entryStr.substring(0, dot);
  String fracPart = (dot < 0) ? "" : entryStr.substring(dot);   // includes '.'
  bool neg = intPart.charAt(0) == '-';
  if (neg) intPart.remove(0, 1);
  String out = "";
  int n = intPart.length();
  for (int i = 0; i < n; i++) {
    if (i > 0 && (n - i) % 3 == 0) out += ',';
    out += intPart.charAt(i);
  }
  return (neg ? "-" : "") + out + fracPart;
}

double entryValue() { return entryStr.toDouble(); }

bool applyPending(double rhs, double &out) {
  switch (pendingOp) {
    case '+': out = acc + rhs; return true;
    case '-': out = acc - rhs; return true;
    case 'x': out = acc * rhs; return true;
    case '/':
      if (rhs == 0) return false;
      out = acc / rhs; return true;
  }
  out = rhs; return true;
}

void setError() {
  errorState = true;
  entryStr = "Error";
  exprStr = "";
  pendingOp = 0;
  lastOp = 0;
  freshEntry = true;
}

void pressKey(char a) {
  if (errorState && a != 'C') return;      // only C clears an error
  if (a >= '0' && a <= '9') {
    if (freshEntry && !pendingOp) lastOp = 0;   // new entry after = ends repeat-=
    if (freshEntry || entryStr == "0") entryStr = "";
    freshEntry = false;
    if (entryStr.length() < 12) entryStr += a;
    return;
  }
  switch (a) {
    case '.':
      if (freshEntry) { if (!pendingOp) lastOp = 0; entryStr = "0"; freshEntry = false; }
      if (entryStr.indexOf('.') < 0) entryStr += '.';
      break;
    case 'C':
      entryStr = "0"; exprStr = ""; acc = 0;
      pendingOp = 0; freshEntry = true; errorState = false; lastOp = 0;
      break;
    case 'E':   // clear entry only (long-press backspace); pending op kept
      entryStr = "0"; freshEntry = true;
      break;
    case 'B':   // backspace
      if (!freshEntry && entryStr.length() > 0) {
        entryStr.remove(entryStr.length() - 1);
        if (entryStr.length() == 0 || entryStr == "-") entryStr = "0";
      }
      break;
    case 'N':   // +/-
      if (entryStr != "0" && entryStr != "Error") {
        if (entryStr.charAt(0) == '-') entryStr.remove(0, 1);
        else entryStr = "-" + entryStr;
      }
      break;
    case 'P':   // %
      entryStr = formatNumber(entryValue() / 100.0);
      freshEntry = false;
      break;
    case '+': case '-': case 'x': case '/': {
      double rhs = entryValue(), out;
      if (pendingOp && !freshEntry) {
        if (!applyPending(rhs, out)) { setError(); return; }
        acc = out;
      } else if (!pendingOp) {
        acc = rhs;
      }
      pendingOp = a;
      entryStr = formatNumber(acc);
      exprStr = formatNumber(acc) + " " + String(a);
      freshEntry = true;
      break;
    }
    case '=': {
      if (pendingOp) {
        double rhs = entryValue(), out;
        exprStr = formatNumber(acc) + " " + String(pendingOp) + " " +
                  formatNumber(rhs) + " =";
        if (!applyPending(rhs, out)) { setError(); return; }
        lastOp = pendingOp; lastRhs = rhs;      // remember for repeat-=
        entryStr = formatNumber(out);
        acc = out;
        pendingOp = 0;
        freshEntry = true;
      } else if (lastOp) {
        // Repeat-=: apply the last operation to the current result again
        acc = entryValue();
        pendingOp = lastOp;
        double out;
        exprStr = formatNumber(acc) + " " + String(lastOp) + " " +
                  formatNumber(lastRhs) + " =";
        bool ok = applyPending(lastRhs, out);
        pendingOp = 0;
        if (!ok) { setError(); return; }
        entryStr = formatNumber(out);
        acc = out;
        freshEntry = true;
      }
      break;
    }
  }
}

// ---------------------------------------------------------------------------
//  Drawing — calculator screen
// ---------------------------------------------------------------------------
int gridX0() { return 6; }
int gridY0() { return tft.height() / 4 + 6; }
int keyW()   { return (tft.width() - 12 - 3 * 4) / 4; }
int keyH()   { return (tft.height() - gridY0() - 6 - 4 * 4) / 5; }

void drawCentered(const char* s, int cx, int baselineY) {
  int w = tft.textWidth(s);
  tft.setCursor(cx - w / 2, baselineY);
  tft.print(s);
}

void drawDisplay() {
  Palette p = palette();
  int W = tft.width(), dispH = tft.height() / 4;
  tft.fillRect(0, 0, W, dispH, p.bg);
  // SET button, top right
  tft.drawRoundRect(W - 46, 6, 40, 20, 4, p.setBorder);
  tft.setTextColor(p.setText, p.bg);
  tft.setFreeFont(&FreeSans9pt7b);
  drawCentered("SET", W - 26, 21);
  // Expression line, top left
  tft.setTextColor(p.exprText, p.bg);
  tft.setFreeFont(&FreeSans9pt7b);
  tft.setCursor(8, 21);
  tft.print(exprStr);
  // Version number, bottom left of the display area
  tft.setCursor(8, dispH - 10);
  tft.print("v" APP_VERSION);
  // Entry, right-aligned, shrinking font as it grows (separators shown)
  String shown = displayEntry();
  tft.setTextColor(p.entryText, p.bg);
  if (shown.length() <= 9)       tft.setFreeFont(&FreeSansBold24pt7b);
  else if (shown.length() <= 12) tft.setFreeFont(&FreeSansBold18pt7b);
  else                           tft.setFreeFont(&FreeSansBold12pt7b);
  int w = tft.textWidth(shown);
  tft.setCursor(W - 10 - w, dispH - 12);
  tft.print(shown);
}

void drawKey(int idx, bool pressed) {
  Palette p = palette();
  int col = idx % 4, row = idx / 4;
  int x = gridX0() + col * (keyW() + 4);
  int y = gridY0() + row * (keyH() + 4);
  uint16_t btn, txt;
  switch (KEYS[idx].kind) {
    case 1:  btn = p.opBtn; txt = p.opText; break;
    case 2:  btn = p.cBtn;  txt = p.cText;  break;
    case 3:  btn = p.eqBtn; txt = p.eqText; break;
    default: btn = p.numBtn; txt = p.numText; break;
  }
  if (pressed) { uint16_t t = btn; btn = txt; txt = t; }
  tft.fillRoundRect(x, y, keyW(), keyH(), 7, btn);
  tft.setTextColor(txt, btn);
  tft.setFreeFont(&FreeSansBold12pt7b);
  drawCentered(KEYS[idx].label, x + keyW() / 2, y + keyH() / 2 + 7);
}

void drawCalc() {
  Palette p = palette();
  tft.fillScreen(p.bg);
  drawDisplay();
  for (int i = 0; i < 20; i++) drawKey(i, false);
}

// ---------------------------------------------------------------------------
//  Drawing + handling — settings screen. Tap a row to change it; brightness
//  row: left third -, right third +. Rows adapt to portrait/landscape.
// ---------------------------------------------------------------------------
void drawRotatePick();                   // defined below settingsTap
void rotatePickTap(int x, int y);

const char* SETTINGS_LABELS[8] = {
  "Theme", "Colour order", "Invert colours", "Brightness",
  "Dim brightness", "Rotation", "Touch", "Defaults"
};

String settingsValue(int row) {
  switch (row) {
    case 0: return themeName(S.theme);
    case 1: return S.rgbOrder ? "RGB" : "BGR";
    case 2: return S.invert ? "On" : "Off";
    case 3: return String("-  ") + String((int)S.bright) + "  +";
    case 4: return String("-  ") + String((int)S.dimBright) + "  +";
    case 5: return rotationName(S.rotation);
    case 6: return "Calibrate";
    case 7: return resetArmed ? "Tap again!" : "Reset";
  }
  return "";
}

int settingsTop() { return 40; }
int settingsRowH() { return (tft.height() - settingsTop() - 8) / 8; }

void drawSettings() {
  Palette p = palette();
  int W = tft.width();
  tft.fillScreen(p.bg);
  tft.setTextColor(p.entryText, p.bg);
  tft.setFreeFont(&FreeSansBold12pt7b);
  tft.setCursor(10, 26); tft.print("Settings");
  tft.setTextColor(p.exprText, p.bg);
  tft.setFreeFont(&FreeSans9pt7b);
  drawCentered("v" APP_VERSION, W / 2, 24);
  tft.setTextColor(p.valueText, p.bg);
  tft.setFreeFont(&FreeSansBold9pt7b);
  drawCentered("Done", W - 30, 24);
  tft.setFreeFont(&FreeSans9pt7b);
  for (int r = 0; r < 8; r++) {
    int y = settingsTop() + r * settingsRowH();
    tft.drawLine(8, y, W - 8, y, p.rowLine);
    tft.setTextColor(p.entryText, p.bg);
    tft.setCursor(10, y + settingsRowH() / 2 + 4);
    tft.print(SETTINGS_LABELS[r]);
    tft.setTextColor(r == 7 ? p.cText : p.valueText, p.bg);
    String v = settingsValue(r);
    int w = tft.textWidth(v);
    tft.setCursor(W - 10 - w, y + settingsRowH() / 2 + 4);
    tft.print(v);
  }
}

void settingsTap(int x, int y) {
  int W = tft.width();
  if (y < 36 && x > W - 70) {          // Done
    saveSettings();
    inSettings = false;
    resetArmed = false;
    drawCalc();
    return;
  }
  int row = (y - settingsTop()) / settingsRowH();
  if (row < 0 || row > 7) return;
  if (row != 7) resetArmed = false;
  switch (row) {
    case 0:
      S.theme = (S.theme + 1) % 4;
      break;
    case 1:
      S.rgbOrder = !S.rgbOrder;
      break;
    case 2:
      S.invert = !S.invert;
      tft.invertDisplay(S.invert);
      break;
    case 3: {
      int third = W / 3;
      int v = (int)S.bright + (x < third ? -15 : (x > 2 * third ? 15 : 0));
      S.bright = (uint8_t)constrain(v, 15, 255);
      isDim = false;
      setBacklight(S.bright);
      break;
    }
    case 4: {
      int third = W / 3;
      int v = (int)S.dimBright + (x < third ? -5 : (x > 2 * third ? 5 : 0));
      S.dimBright = (uint8_t)constrain(v, 5, 255);
      isDim = true;                       // preview the dim level live
      applyBacklight();
      break;
    }
    case 5:
      // Don't rotate yet — open the pick/confirm screen first
      pendingRot = (S.rotation + 1) & 3;
      rotatePick = true;
      drawRotatePick();
      return;
    case 6:
      runCalibration();
      drawSettings();
      return;
    case 7:
      if (!resetArmed) { resetArmed = true; drawSettings(); return; }
      prefs.begin("cydcalc", false); prefs.clear(); prefs.end();
      ESP.restart();
      return;
  }
  saveSettings();
  drawSettings();
}

// ---------------------------------------------------------------------------
//  Rotation pick/confirm screen. The user cycles < > to choose HOW FAR to
//  turn (1, 2 or 3 quarter-turns from the current rotation), sees the
//  target named, and nothing changes until CONFIRM. CANCEL backs out.
// ---------------------------------------------------------------------------
void drawRotatePick() {
  Palette p = palette();
  int W = tft.width(), H = tft.height();
  tft.fillScreen(p.bg);
  tft.setTextColor(p.entryText, p.bg);
  tft.setFreeFont(&FreeSansBold12pt7b);
  tft.setCursor((W - tft.textWidth("Rotate screen?")) / 2, 44);
  tft.print("Rotate screen?");
  tft.setFreeFont(&FreeSans9pt7b);
  tft.setTextColor(p.exprText, p.bg);
  String now = String("Now: ") + rotationName(S.rotation);
  tft.setCursor((W - tft.textWidth(now)) / 2, 84);
  tft.print(now);
  // <  target  >  picker
  int steps = (pendingRot - S.rotation) & 3;
  String tgt = String(rotationName(pendingRot)) + "  (+" + String(steps) +
               (steps == 1 ? " turn)" : " turns)");
  tft.setFreeFont(&FreeSansBold12pt7b);
  tft.setTextColor(p.valueText, p.bg);
  tft.setCursor((W - tft.textWidth(tgt)) / 2, H / 2 + 6);
  tft.print(tgt);
  tft.setFreeFont(&FreeSansBold18pt7b);
  tft.setCursor(16, H / 2 + 10); tft.print("<");
  int gw = tft.textWidth(">");
  tft.setCursor(W - 16 - gw, H / 2 + 10); tft.print(">");
  tft.setFreeFont(&FreeSans9pt7b);
  tft.setTextColor(p.exprText, p.bg);
  tft.setCursor((W - tft.textWidth("Tap < > to pick, then Confirm")) / 2, H / 2 + 38);
  tft.print("Tap < > to pick, then Confirm");
  // CANCEL / CONFIRM buttons along the bottom
  int by = H - 52;
  tft.drawRoundRect(8, by, W / 2 - 12, 40, 6, p.setBorder);
  tft.setTextColor(p.entryText, p.bg);
  tft.setFreeFont(&FreeSansBold9pt7b);
  drawCentered("CANCEL", W / 4 - 2, by + 26);
  tft.fillRoundRect(W / 2 + 4, by, W / 2 - 12, 40, 6, p.eqBtn);
  tft.setTextColor(p.eqText, p.eqBtn);
  drawCentered("CONFIRM", 3 * W / 4 + 2, by + 26);
}

void rotatePickTap(int x, int y) {
  int W = tft.width(), H = tft.height();
  if (y > H - 60) {                        // bottom buttons
    if (x < W / 2) {                       // CANCEL — nothing changes
      rotatePick = false;
      drawSettings();
      return;
    }
    // CONFIRM — apply the picked rotation now
    rotatePick = false;
    S.rotation = pendingRot & 3;
    tft.setRotation(S.rotation);
    saveSettings();
    if (!S.calValid[S.rotation]) runCalibration();
    drawSettings();
    return;
  }
  if (y > H / 2 - 30 && y < H / 2 + 30) {  // picker band: < left, > right
    if (x < W / 3)      pendingRot = (pendingRot + 3) & 3;
    else if (x > 2 * W / 3) pendingRot = (pendingRot + 1) & 3;
    drawRotatePick();
  }
}

// ---------------------------------------------------------------------------
//  Tap handling — calculator screen
// ---------------------------------------------------------------------------
void calcTap(int x, int y) {
  int W = tft.width();
  if (y < 30 && x > W - 52) {          // SET
    inSettings = true;
    drawSettings();
    return;
  }
  if (y < gridY0()) {
    // Display area (not the keys, so fast typing never triggers this):
    // a tap toggles dim/bright; 5 rapid taps start touch recalibration.
    unsigned long now = millis();
    if (now - dispTapLast < 700) dispTapCount++; else dispTapCount = 1;
    dispTapLast = now;
    if (dispTapCount >= 5) {
      dispTapCount = 0;
      runCalibration();
      drawCalc();
      return;
    }
    isDim = !isDim;
    applyBacklight();
    return;
  }
  int col = (x - gridX0()) / (keyW() + 4);
  int row = (y - gridY0()) / (keyH() + 4);
  if (col < 0 || col > 3 || row < 0 || row > 4) return;
  // Reject taps that land in the 4px gaps between keys
  int lx = (x - gridX0()) % (keyW() + 4);
  int ly = (y - gridY0()) % (keyH() + 4);
  if (lx > keyW() || ly > keyH()) return;
  int idx = row * 4 + col;
  if (KEYS[idx].action == 'B') {
    // Backspace: a tap deletes one digit; holding 600ms clears the entry
    drawKey(idx, true);
    unsigned long t0 = millis();
    while (touchPressed() && millis() - t0 < 600) delay(10);
    pressKey(touchPressed() ? 'E' : 'B');
    drawDisplay();
    drawKey(idx, false);
    return;
  }
  drawKey(idx, true);                  // press flash
  delay(70);
  drawKey(idx, false);
  pressKey(KEYS[idx].action);
  drawDisplay();
}

// ---------------------------------------------------------------------------
void setup() {
  // ---- CYD-Launcher return snippet — paste block, keep it FIRST in setup()
  // What this does: this app was launched from CYD-Launcher, which copied
  // it into one of the ESP32's two OTA slots and booted it. The OTHER slot
  // still holds the Launcher. These lines point the NEXT boot back at that
  // other slot, so a power cycle or reset returns to the Launcher — while
  // THIS boot keeps running the calculator normally.
  // The 0xE9 check is the first byte of every real app image: if the other
  // slot is empty (app flashed standalone by USB), the snippet does
  // nothing and is safe to leave in. Do NOT use this app's own OTA update
  // while running under the Launcher — it would overwrite the Launcher.
  const esp_partition_t *run  = esp_ota_get_running_partition();
  const esp_partition_t *prev = esp_ota_get_next_update_partition(run);
  if (prev) {
    uint8_t magic = 0;
    esp_partition_read(prev, 0, &magic, 1);
    if (magic == 0xE9) esp_ota_set_boot_partition(prev);
  }
  // ---- end CYD-Launcher return snippet -----------------------------------

  loadSettings();

  tft.init();
  tft.setRotation(S.rotation);
  // The reference 2.8R panel shows a photo negative until this is called with
  // the value saved in Settings (default Off/false). Other CYD variants
  // that look negative flip it in Settings > Invert colours.
  tft.invertDisplay(S.invert);
  initBacklight();

  pinMode(TOUCH_CS_PIN, OUTPUT);
  digitalWrite(TOUCH_CS_PIN, HIGH);
  pinMode(TOUCH_CLK_PIN, OUTPUT);
  digitalWrite(TOUCH_CLK_PIN, LOW);
  pinMode(TOUCH_MOSI_PIN, OUTPUT);
  pinMode(TOUCH_MISO_PIN, INPUT);
  pinMode(TOUCH_IRQ_PIN, INPUT);

  if (!S.calValid[S.rotation & 3]) runCalibration();
  drawCalc();
}

void loop() {
  int x, y;
  if (readTouch(x, y)) {
    if (rotatePick) rotatePickTap(x, y);
    else if (inSettings) settingsTap(x, y);
    else calcTap(x, y);
    while (touchPressed()) delay(10);  // one action per press
    delay(30);
  }
  delay(5);
}
