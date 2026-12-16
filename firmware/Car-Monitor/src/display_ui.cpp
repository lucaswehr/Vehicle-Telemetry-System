#include <Arduino.h>
#include <Wire.h>
#include <TFT_eSPI.h>
#include <string.h>
#include "display_ui.h"

static const uint8_t ROTATION = 0;               // 0 = portrait (320 x 480); use 2 if the picture is upside down
static const int SCREEN_W = 320, SCREEN_H = 480;
static const int HEADER_H = 40;
static const int FOOTER_H = 26;                  // status strip shown on every page
static const int BODY_TOP = HEADER_H, BODY_H = SCREEN_H - HEADER_H - FOOTER_H;
static const int FOOTER_TOP = SCREEN_H - FOOTER_H;
static const uint32_t FRAME_MS = 100;

static const uint16_t C_BG = TFT_BLACK, C_LABEL = 0x8410, C_LINE = 0x2104, C_NONE = 0x4208;
static const uint16_t C_OK = 0x07E0, C_INFO = 0x5D9F, C_WARN = 0xFD20, C_BAD = 0xF800, C_TEXT = TFT_WHITE;

static const int TOUCH_SDA = 21, TOUCH_SCL = 22, TOUCH_RST = 4, TOUCH_INT = 35;
static const uint8_t TOUCH_ADDR = 0x38;          // FT6336U

static TFT_eSPI tft;
static bool touchFound = false;
static uint8_t page = 0;
static bool pageDrawn = false;
static char shownDate[12] = "";                 // the date currently drawn in the header
static DashFooter shownFooter;
static bool footerValid = false;

// what is drawn in each row, so only changed rows are redrawn (no flicker)
struct RowCache { char value[18]; char detail[30]; Level level; bool valid; };
static RowCache cache[DASH_MAX_FIELDS];

// Touch filtering. A real tap is a point that stays on the glass for a moment and has sensible coordinates;
// electrical noise on the touch wires shows up as brief flickers, or as touches with impossible positions.
static const uint32_t TOUCH_HOLD_MS    = 15;     // a touch must be present this long before it counts (a quick tap is longer)
static const uint32_t TOUCH_GRACE_MS   = 50;     // a light touch can drop out briefly; gaps shorter than this do not end it
static const uint32_t TOUCH_RELEASE_MS = 120;    // and the glass must be clear this long before the next tap
static const uint32_t TOUCH_COOLDOWN_MS = 350;   // minimum time between page changes caused by touch
static const uint32_t TOUCH_POLL_MS    = 5;
static bool touchEnabled = true;                 // serial 't' turns the touch off if it misbehaves

// One reading: true if a valid touch is present, with its position (raw panel coordinates).
static bool readTouch(int& x, int& y) {
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(0x02);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)TOUCH_ADDR, 5) != 5) {
    while (Wire.available()) Wire.read();
    return false;
  }
  uint8_t n = Wire.read();
  uint8_t b3 = Wire.read(), b4 = Wire.read(), b5 = Wire.read(), b6 = Wire.read();
  if (n == 0 || n > 2) return false;             // 0 = nothing there; anything above 2 is a bad read
  if ((b3 >> 6) == 1) return false;              // event "lift up"
  x = ((b3 & 0x0F) << 8) | b4;
  y = ((b5 & 0x0F) << 8) | b6;
  return x < SCREEN_W + 80 && y < SCREEN_H + 80;   // a position far off the panel is noise (some margin: panel edges)
}

static uint16_t colorFor(Level lv, bool okIsGreen) {
  switch (lv) {
    case Level::OK:   return okIsGreen ? C_OK : C_TEXT;
    case Level::INFO: return C_INFO;
    case Level::WARN: return C_WARN;
    case Level::BAD:  return C_BAD;
    default:          return C_NONE;
  }
}

static bool isNumeric(const char* s) {
  if (!*s) return false;
  for (; *s; s++) if (!((*s >= '0' && *s <= '9') || *s == '.' || *s == '-' || *s == ':')) return false;
  return true;
}

static int rowH(int count) { return BODY_H / count; }

static void drawHeader(const DashPage& p) {
  tft.fillRect(0, 0, SCREEN_W, HEADER_H, C_BG);
  tft.setTextColor(C_TEXT, C_BG);
  tft.setTextDatum(ML_DATUM);
  tft.drawString(p.title, 10, HEADER_H / 2, 4);
  for (int i = 0; i < DASH_PAGES; i++) {                       // page dots (18 px apart so five fit)
    int cx = SCREEN_W - 16 - (DASH_PAGES - 1 - i) * 18;
    if (i == page) tft.fillCircle(cx, HEADER_H / 2, 5, C_TEXT);
    else           tft.drawCircle(cx, HEADER_H / 2, 5, C_LABEL);
  }
  tft.drawFastHLine(0, HEADER_H - 1, SCREEN_W, C_LINE);
  shownDate[0] = '\0';                                          // force the date to be drawn again
}

// The date sits in the header between the title and the page dots. Only redrawn when it changes.
static void drawDate(const DashInput& in, uint32_t now) {
  char d[12];
  bool known = dashDateText(in, now, d, sizeof d);
  if (strcmp(d, shownDate) == 0) return;
  strncpy(shownDate, d, sizeof shownDate);
  shownDate[sizeof shownDate - 1] = '\0';
  tft.fillRect(130, 4, 94, HEADER_H - 9, C_BG);                // stops short of the four page dots
  tft.setTextColor(known ? C_TEXT : C_NONE, C_BG);
  tft.setTextDatum(MC_DATUM);
  tft.drawString(d, 177, HEADER_H / 2, 4);
}

// The strip along the bottom: logging, OBD link, GPS, clock. Same on every page; redrawn only when it changes.
static void drawFooter(const DashInput& in, uint32_t now) {
  DashFooter f;
  dashFooter(in, now, f);
  if (footerValid && memcmp(&f, &shownFooter, sizeof f) == 0) return;
  shownFooter = f;
  footerValid = true;
  tft.fillRect(0, FOOTER_TOP, SCREEN_W, FOOTER_H, C_BG);
  tft.drawFastHLine(0, FOOTER_TOP, SCREEN_W, C_LINE);
  tft.setTextDatum(ML_DATUM);
  int y = FOOTER_TOP + FOOTER_H / 2 + 1;
  int x = 8;
  for (uint8_t i = 0; i < DASH_FOOTER_ITEMS; i++) {              // status items run left to right
    if (i == DASH_FOOTER_CLOCK || !f.item[i].text[0]) continue;  // the clock is drawn at the right; empty items take no room
    tft.setTextColor(colorFor(f.item[i].level, true), C_BG);
    if (i == 0 && f.item[i].level == Level::OK) {                 // a filled dot while it is recording
      tft.fillCircle(x + 5, y, 5, C_BAD);
      x += 14;
    }
    tft.drawString(f.item[i].text, x, y, 2);
    x += tft.textWidth(f.item[i].text, 2) + 12;
  }
  tft.setTextColor(colorFor(f.item[DASH_FOOTER_CLOCK].level, true), C_BG);       // the clock sits at the right
  tft.setTextDatum(MR_DATUM);
  tft.drawString(f.item[DASH_FOOTER_CLOCK].text, SCREEN_W - 8, y, 2);
}

static void drawStatic(const DashPage& p) {                    // labels and units, redrawn on page change
  tft.fillScreen(C_BG);
  footerValid = false;                                         // the footer was just wiped
  drawHeader(p);
  int rh = rowH(p.count);
  for (uint8_t i = 0; i < p.count; i++) {
    int top = BODY_TOP + i * rh;
    tft.setTextColor(C_LABEL, C_BG);
    tft.setTextDatum(TL_DATUM);
    tft.drawString(p.f[i].label, 10, top + 3, 2);
    tft.drawFastHLine(0, top + rh - 1, SCREEN_W, C_LINE);
    cache[i].valid = false;
  }
}

static void drawUnit(const DashPage& p, uint8_t i) {           // units can change (the city's state), so they are redrawn with the value
  int rh = rowH(p.count);
  int top = BODY_TOP + i * rh;
  tft.fillRect(SCREEN_W - 80, top + 2, 76, 18, C_BG);
  tft.setTextColor(C_LABEL, C_BG);
  tft.setTextDatum(TR_DATUM);
  tft.drawString(p.f[i].unit, SCREEN_W - 10, top + 4, 2);
}

static void drawValue(const DashPage& p, uint8_t i) {
  const DashField& f = p.f[i];
  int rh = rowH(p.count);
  int top = BODY_TOP + i * rh;
  bool big = (rh >= 69) && isNumeric(f.value);        // font 6 is 48 px tall: label (19 px) + value must fit the row
  int font = big ? 6 : 4;
  tft.fillRect(0, top + 19, SCREEN_W, rh - 20, C_BG);
  tft.setTextColor(colorFor(f.level, page == 2 || page == 4), C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.drawString(f.value, 10, top + 19 + (big ? 0 : 6), font);
  if (f.detail[0]) {                                           // a code's description, small, under the code
    tft.setTextColor(C_LABEL, C_BG);
    tft.drawString(f.detail, 10, top + 19 + 6 + 28, 2);
  }
  drawUnit(p, i);
}

void displayToggleTouch() {
  touchEnabled = !touchEnabled;
  Serial.printf("display: touch %s\n", touchEnabled ? "ON" : "OFF (serial 'n' still changes page)");
}

void displayNextPage() { page = (page + 1) % DASH_PAGES; pageDrawn = false; }

void displayInit() {
  pinMode(TOUCH_RST, OUTPUT);                                  // reset the touch chip
  digitalWrite(TOUCH_RST, LOW);  delay(10);
  digitalWrite(TOUCH_RST, HIGH); delay(100);
  pinMode(TOUCH_INT, INPUT);
  Wire.begin(TOUCH_SDA, TOUCH_SCL, 400000);
  Wire.beginTransmission(TOUCH_ADDR);
  touchFound = (Wire.endTransmission() == 0);
  Serial.printf("display: touch %s\n", touchFound ? "found" : "NOT found (page changes by serial 'n' only)");
  tft.init();
  tft.setRotation(ROTATION);
  tft.fillScreen(C_BG);
}

void displayTick(const DashInput& in, uint32_t now) {
  static uint32_t lastFrame = 0, lastTap = 0, lastPoll = 0;
  static uint32_t downSince = 0, clearSince = 0;
  static bool pressing = false, armed = true, counted = false;

  if (touchFound && touchEnabled && now - lastPoll >= TOUCH_POLL_MS) {
    lastPoll = now;
    int x = 0, y = 0;
    if (readTouch(x, y)) {
      if (!pressing) { pressing = true; downSince = now; counted = false; }
      clearSince = now;
      if (armed && !counted && now - downSince >= TOUCH_HOLD_MS && now - lastTap >= TOUCH_COOLDOWN_MS) {
        counted = true;
        armed = false;                                       // not again until the glass has been clear for a while
        lastTap = now;
        Serial.printf("touch: tap at x=%d y=%d -> next page\n", x, y);
        displayNextPage();
      }
    } else {
      if (pressing && now - clearSince > TOUCH_GRACE_MS) pressing = false;
      if (!armed && now - clearSince >= TOUCH_RELEASE_MS) armed = true;
    }
  }

  if (now - lastFrame < FRAME_MS) return;
  lastFrame = now;

  DashPage p;
  dashBuild(in, now, page, p);
  if (!pageDrawn) { drawStatic(p); pageDrawn = true; }
  drawDate(in, now);
  drawFooter(in, now);
  for (uint8_t i = 0; i < p.count; i++) {
    RowCache& c = cache[i];
    if (!c.valid || c.level != p.f[i].level || strcmp(c.value, p.f[i].value) != 0 || strcmp(c.detail, p.f[i].detail) != 0) {
      drawValue(p, i);
      strncpy(c.value, p.f[i].value, sizeof c.value);
      strncpy(c.detail, p.f[i].detail, sizeof c.detail);
      c.detail[sizeof c.detail - 1] = '\0';
      c.level = p.f[i].level;
      c.valid = true;
    }
  }
}
