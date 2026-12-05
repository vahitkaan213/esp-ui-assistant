// Host preview for ESP UI v2.1: compiles the firmware's real page renderers
// against a minimal software canvas and writes raw RGB565 frames.
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <ctime>
#include <algorithm>
#include <string>
using std::min; using std::max;

// ---------- Arduino shims ----------
static uint32_t fakeMillis = 1000;
static time_t fakeNow = 0;
uint32_t millis() { return fakeMillis; }
uint32_t micros() { return fakeMillis * 1000; }
time_t fake_time(time_t *t) { if (t) *t = fakeNow; return fakeNow; }
#define time(x) fake_time(x)
#define PROGMEM
#define pgm_read_byte(p) (*(const uint8_t *)(p))
#define PI 3.14159265f
template <class T, class L, class H> T constrain(T v, L lo, H hi) { return v < lo ? lo : v > hi ? hi : v; }
long map(long x, long a, long b, long c, long d) { return (x - a) * (d - c) / (b - a) + c; }
size_t strlcpy(char *d, const char *s, size_t n) { size_t l = strlen(s); if (n) { size_t c = l < n - 1 ? l : n - 1; memcpy(d, s, c); d[c] = 0; } return l; }
void delay(int) {}
uint32_t esp_random() { return 12345; }
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
#define MALLOC_CAP_DMA 8
void *heap_caps_malloc(size_t n, int) { return malloc(n); }
void heap_caps_free(void *p) { free(p); }
struct SerialStub { template <class... A> void printf(const char *, A...) {} void println(const char *) {} } Serial;
struct Preferences { void begin(const char *, bool) {} void putUInt(const char *, uint32_t) {} void putBool(const char *, bool) {}
  void putUShort(const char *, uint16_t) {} void putULong64(const char *, uint64_t) {} uint32_t getUInt(const char *, uint32_t d) { return d; }
  bool getBool(const char *, bool d) { return d; } uint16_t getUShort(const char *, uint16_t d) { return d; } uint64_t getULong64(const char *, uint64_t d) { return d; } };
// cJSON (only building commands)
struct cJSON { int dummy; };
cJSON *cJSON_CreateObject() { return new cJSON{}; }
void cJSON_AddStringToObject(cJSON *, const char *, const char *) {}
void cJSON_AddNumberToObject(cJSON *, const char *, double) {}
void cJSON_AddBoolToObject(cJSON *, const char *, bool) {}
char *cJSON_PrintUnformatted(cJSON *) { return strdup("{}"); }
void cJSON_free(void *p) { free(p); }
void cJSON_Delete(cJSON *c) { delete c; }
// USB HID
struct KeyReport { uint8_t modifiers; uint8_t reserved; uint8_t keys[6]; };
struct { void sendReport(KeyReport *) {} void releaseAll() {} } usbKeyboard;
struct { void press(uint16_t) {} void release() {} } usbConsumer;
struct { bool ready() { return true; } } usbKeyboardStatus;
bool USB = true;
enum { CONSUMER_CONTROL_SCAN_PREVIOUS = 1, CONSUMER_CONTROL_PLAY_PAUSE, CONSUMER_CONTROL_SCAN_NEXT, CONSUMER_CONTROL_MUTE,
       CONSUMER_CONTROL_VOLUME_DECREMENT, CONSUMER_CONTROL_VOLUME_INCREMENT };

#include "font/glcdfont.h"

// ---------- software canvas (Adafruit/Arduino_GFX semantics for what the pages use) ----------
struct Canvas {
  int16_t W = 480, H = 272;
  uint16_t fb[480 * 272];
  int16_t cx = 0, cy = 0; uint8_t ts = 1; uint16_t tc = 0xFFFF;
  uint16_t *getFramebuffer() { return fb; }
  int16_t width() { return W; } int16_t height() { return H; }
  void px(int x, int y, uint16_t c) { if (x >= 0 && y >= 0 && x < W && y < H) fb[y * W + x] = c; }
  void fillRect(int x, int y, int w, int h, uint16_t c) { for (int j = y; j < y + h; ++j) for (int i = x; i < x + w; ++i) px(i, j, c); }
  void fillScreen(uint16_t c) { fillRect(0, 0, W, H, c); }
  void drawFastHLine(int x, int y, int w, uint16_t c) { fillRect(x, y, w, 1, c); }
  void drawFastVLine(int x, int y, int h, uint16_t c) { fillRect(x, y, 1, h, c); }
  void drawRect(int x, int y, int w, int h, uint16_t c) { drawFastHLine(x, y, w, c); drawFastHLine(x, y + h - 1, w, c); drawFastVLine(x, y, h, c); drawFastVLine(x + w - 1, y, h, c); }
  void drawLine(int x0, int y0, int x1, int y1, uint16_t c) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) { px(x0, y0, c); if (x0 == x1 && y0 == y1) break; int e2 = 2 * e; if (e2 >= dy) { e += dy; x0 += sx; } if (e2 <= dx) { e += dx; y0 += sy; } }
  }
  void circleHelper(int x0, int y0, int r, uint8_t corners, uint16_t c) {
    int f = 1 - r, ddx = 1, ddy = -2 * r, x = 0, y = r;
    while (x < y) { if (f >= 0) { y--; ddy += 2; f += ddy; } x++; ddx += 2; f += ddx;
      if (corners & 4) { px(x0 + x, y0 + y, c); px(x0 + y, y0 + x, c); } if (corners & 2) { px(x0 + x, y0 - y, c); px(x0 + y, y0 - x, c); }
      if (corners & 8) { px(x0 - y, y0 + x, c); px(x0 - x, y0 + y, c); } if (corners & 1) { px(x0 - y, y0 - x, c); px(x0 - x, y0 - y, c); } }
  }
  void drawCircle(int x0, int y0, int r, uint16_t c) { px(x0, y0 + r, c); px(x0, y0 - r, c); px(x0 + r, y0, c); px(x0 - r, y0, c); circleHelper(x0, y0, r, 15, c); }
  void fillCircleHelper(int x0, int y0, int r, uint8_t corners, int delta, uint16_t c) {
    int f = 1 - r, ddx = 1, ddy = -2 * r, x = 0, y = r, px_ = x, py = y; delta++;
    while (x < y) { if (f >= 0) { y--; ddy += 2; f += ddy; } x++; ddx += 2; f += ddx;
      if (x < y + 1) { if (corners & 1) drawFastVLine(x0 + x, y0 - y, 2 * y + delta, c); if (corners & 2) drawFastVLine(x0 - x, y0 - y, 2 * y + delta, c); }
      if (y != py) { if (corners & 1) drawFastVLine(x0 + py, y0 - px_, 2 * px_ + delta, c); if (corners & 2) drawFastVLine(x0 - py, y0 - px_, 2 * px_ + delta, c); py = y; }
      px_ = x; }
  }
  void fillCircle(int x0, int y0, int r, uint16_t c) { drawFastVLine(x0, y0 - r, 2 * r + 1, c); fillCircleHelper(x0, y0, r, 3, 0, c); }
  void drawRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
    drawFastHLine(x + r, y, w - 2 * r, c); drawFastHLine(x + r, y + h - 1, w - 2 * r, c); drawFastVLine(x, y + r, h - 2 * r, c); drawFastVLine(x + w - 1, y + r, h - 2 * r, c);
    circleHelper(x + r, y + r, r, 1, c); circleHelper(x + w - r - 1, y + r, r, 2, c); circleHelper(x + w - r - 1, y + h - r - 1, r, 4, c); circleHelper(x + r, y + h - r - 1, r, 8, c);
  }
  void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c) { fillRect(x + r, y, w - 2 * r, h, c); fillCircleHelper(x + w - r - 1, y + r, r, 1, h - 2 * r - 1, c); fillCircleHelper(x + r, y + r, r, 2, h - 2 * r - 1, c); }
  void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    int minx = min({x0, x1, x2}), maxx = max({x0, x1, x2}), miny = min({y0, y1, y2}), maxy = max({y0, y1, y2});
    auto edge = [](int ax, int ay, int bx, int by, int x, int y) { return (bx - ax) * (y - ay) - (by - ay) * (x - ax); };
    for (int y = miny; y <= maxy; ++y) for (int x = minx; x <= maxx; ++x) {
      int a = edge(x0, y0, x1, y1, x, y), b = edge(x1, y1, x2, y2, x, y), d = edge(x2, y2, x0, y0, x, y);
      if ((a >= 0 && b >= 0 && d >= 0) || (a <= 0 && b <= 0 && d <= 0)) px(x, y, c); }
  }
  void draw16bitRGBBitmap(int x, int y, const uint16_t *b, int w, int h) { if (!b) return; for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) px(x + i, y + j, b[j * w + i]); }
  void setTextSize(uint8_t s) { ts = s; } void setTextColor(uint16_t c) { tc = c; } void setCursor(int16_t x, int16_t y) { cx = x; cy = y; }
  void drawChar(int x, int y, unsigned char ch) {
    for (int col = 0; col < 5; ++col) { uint8_t bits = font[ch * 5 + col];
      for (int row = 0; row < 8; ++row) if (bits & (1 << row)) fillRect(x + col * ts, y + row * ts, ts, ts, tc); }
  }
  void print(const char *s) { for (; *s; ++s) { if (*s == '\n') { cx = 0; cy += 8 * ts; continue; } if (cx + 6 * ts > W) { cx = 0; cy += 8 * ts; } drawChar(cx, cy, (unsigned char)*s); cx += 6 * ts; } }
  void getTextBounds(const char *s, int16_t x, int16_t y, int16_t *x1, int16_t *y1, uint16_t *w, uint16_t *h) { *x1 = x; *y1 = y; *w = strlen(s) * 6 * ts; *h = 8 * ts; }
  bool begin() { return true; } void flush() {}
};
Canvas canvasObj; Canvas *canvas = &canvasObj; Canvas *gfx = &canvasObj;

// ---------- firmware globals (copied from src/main.cpp) ----------
constexpr int16_t SCREEN_W = 480, SCREEN_H = 272;
constexpr uint16_t COLOR_BG = 0x0841, COLOR_PINK = 0xFAAA, COLOR_LILAC = 0x149A, COLOR_WHITE = 0xE71C, COLOR_MUTED = 0x7BCF;
constexpr uint8_t DIGIT_FONT[10][5] = {
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00}, {0x72, 0x49, 0x49, 0x49, 0x46}, {0x21, 0x41, 0x49, 0x4D, 0x33},
    {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x31}, {0x41, 0x21, 0x11, 0x09, 0x07},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x46, 0x49, 0x49, 0x29, 0x1E}};
bool keyboardMode = false, displayReady = true, displayDirty = false, settingsMode = false, clockReady = true, touchWasDown = false;
bool brightnessDirty = false, settingsRegionDirty = false;
uint8_t brightness = 128, brightnessCap = 255;
uint32_t lastInteraction = 0, lastSettingsPaint = 0;
char currentHour[3] = "14", currentMinute[3] = "37";
void applyBrightness() {}
void markDisplayDirty() { displayDirty = true; }
void centerText(const char *text, int16_t centerX, int16_t y, uint8_t size, uint16_t color) {
  int16_t x1, y1; uint16_t w, h; gfx->setTextSize(size); gfx->setTextColor(color);
  gfx->getTextBounds(text, 0, y, &x1, &y1, &w, &h); gfx->setCursor(centerX - int16_t(w / 2), y); gfx->print(text);
}
#include "timer_touch.h"
#include "dashboard_model.h"
// bridge stubs
uint16_t *fakeArt = nullptr;
bool queueDashboardCommand(const char *) { return true; }
bool dashboardCommandsPending() { return false; }
void beginDashboardBridge() {}
bool receiveDashboardState(BridgeState &) { return false; }
const uint16_t *dashboardArt(const char *id) { return id[0] ? fakeArt : nullptr; }
uint32_t dashboardArtVersion() { return 1; }
const char *dashboardLyrics(const char *, size_t &) { return nullptr; }
uint32_t dashboardLyricsVersion() { return 0; }
void renderDashboardFrame(uint8_t frame);
void renderCurrentPage();
bool popupAllowed();
#include "terminal_theme.h"
// wallpaper.h stand-in
uint16_t wallpaperIndex = 0; bool wallpaperCustom = false, wallpaperMode = false;
const uint16_t *backgroundPixels() { return termBackground(); }
void renderBrightnessControls() {
  gfx->fillRect(0, 112, SCREEN_W, 34, COLOR_BG);
  gfx->drawRect(38, 112, 404, 34, TERM_DIM);
  const int16_t fillWidth = map(brightness, 0, 255, 0, 400);
  for (int16_t x = 0; x + 8 <= fillWidth; x += 10) gfx->fillRect(40 + x, 115, 8, 28, COLOR_LILAC);
  gfx->fillRect(0, 176, SCREEN_W, 32, COLOR_BG);
  char percent[24];
  snprintf(percent, sizeof(percent), "%d%%", (brightness * 100 + 127) / 255);
  centerText(percent, SCREEN_W / 2, 180, 3, COLOR_WHITE);
  if (brightnessCap < brightness) {
    snprintf(percent, sizeof(percent), "night cap %d%%", (brightnessCap * 100 + 127) / 255);
    centerText(percent, SCREEN_W / 2, 212, 1, TERM_AMBER);
  }
}
void renderSettings() {
  termClear(); termPrompt(8, 8, "brightnessctl set", 2);
  termText("# drag the bar", 38, 88, 1, COLOR_MUTED);
  renderBrightnessControls(); termStatusBar(8, true);
}
void renderKeyboardPage() {}
#include "dashboard_ui.h"
#include "info_page.h"
#include "deck_page.h"
#include "now_playing_page.h"
bool lyricArtMode = false;
#include "claude_page.h"
#include "keyboard_layout.h"
#include "tasks_page.h"
enum : uint8_t { PG_CLOCK, PG_SLIDES, PG_DASH, PG_NP, PG_LYRIC, PG_CLAUDE, PG_DECK, PG_INFO, PG_BRIGHT, PG_WALL, PG_KBD };
uint8_t currentPageIndex() { return PG_CLOCK; }
int pageIndexOf(const char *) { return -1; }
void showPage(uint8_t) {}
bool popupAllowed() { return true; }
void renderCurrentPage() {}
#include "clock_page.h"

// ---------- scenes ----------
void save(const char *name) {
  if (popupVisible) renderPopup();
  char path[256]; snprintf(path, sizeof(path), "out/%s.rgb565", name);
  FILE *f = fopen(path, "wb"); fwrite(canvas->fb, 2, 480 * 272, f); fclose(f);
  popupVisible = false;
}
void setText(char *d, size_t n, const char *s) { strlcpy(d, s, n); }

int main() {
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1); tzset();
  fakeNow = 1795354620;  // 2026-11-22 14:37 Warsaw
  tm lt{}; localtime_r(&fakeNow, &lt); snprintf(currentHour, 3, "%02d", lt.tm_hour); snprintf(currentMinute, 3, "%02d", lt.tm_min);
  // Bridge state as the live bridge reported it this session (numbers rounded).
  BridgeState &d = dashboard;
  d.online = true; d.weatherValid = true; d.temperature = 3; d.weatherCode = 3; d.weatherDay = true; d.weatherUpdated = fakeNow - 300;
  d.nightEnabled = true; d.nightStart = 1380; d.nightEnd = 420; d.nightLevel = 10;
  const char *tasks[][2] = {{"Vistula P_01 retry (30 min session)", "0"}, {"Reas sources: read 24 pages", "0"}, {"Flash ESP UI v2.1", "0"}, {"Mete iptables report", "1"}};
  for (int i = 0; i < 4; ++i) { auto &t = d.tasks[i]; setText(t.label, sizeof(t.label), tasks[i][0]); t.done = tasks[i][1][0] == '1'; }
  d.taskCount = 4;
  const char *notes[][3] = {{"WHATSAPP", "Mete", "Report looks good, thanks!"}, {"GMAIL", "Vistula University", "Platon: new grade posted"}, {"DISCORD", "#esp32", "anyone tried QSPI at 40 MHz?"}};
  for (int i = 0; i < 3; ++i) { auto &n = d.notices[i]; setText(n.app, sizeof(n.app), notes[i][0]); setText(n.title, sizeof(n.title), notes[i][1]); setText(n.text, sizeof(n.text), notes[i][2]); }
  d.noticeCount = 3;
  pomo.remaining = 1124;
  setText(d.mediaTitle, sizeof(d.mediaTitle), "Howl"); setText(d.mediaArtist, sizeof(d.mediaArtist), "Mei Semones");
  setText(d.mediaPlayer, sizeof(d.mediaPlayer), "SPOTIFY"); setText(d.mediaArt, sizeof(d.mediaArt), "a1");
  d.mediaAvailable = true; d.mediaPlaying = true; d.mediaAccent = -1; d.mediaPositionMs = 83000; d.mediaLengthMs = 214000; d.receivedMs = fakeMillis;
  auto &st = d.system; st.valid = true; st.cpu = 23; st.cpuTemp = 58; st.gpu = 71; st.gpuTemp = 66; st.gpuMhz = 2410; st.power = 74; st.fan = 1840;
  st.ramUsed = 9830; st.ramTotal = 15800; st.netDown = 4200; st.netUp = 180;
  for (int i = 0; i < SYSTEM_HISTORY; ++i) { st.cpuHist[i] = 15 + (i * 37 % 23); st.gpuHist[i] = 55 + (i * 53 % 40); }
  auto &c = d.claude; c.valid = true; setText(c.state, sizeof(c.state), "working"); c.sessions = 1;
  c.todayTokens = 267546; c.todayOutput = 71175; c.windowTokens = 267546; c.messagesToday = 45; c.rate = 900; c.age = 2;
  setText(c.model, sizeof(c.model), "opus-5-5"); setText(c.project, sizeof(c.project), "Obsidian 1");
  const uint8_t ch[24] = {0, 0, 0, 0, 12, 30, 18, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 22, 41, 68, 100};
  memcpy(c.hist, ch, 24); c.histMax = 71175;
  // Fake cover: dusk gradient (the real cover comes from the bridge).
  fakeArt = (uint16_t *)malloc(ART_SIZE * ART_SIZE * 2);
  for (int y = 0; y < ART_SIZE; ++y) for (int x = 0; x < ART_SIZE; ++x) {
    int r = 8 + y * 18 / ART_SIZE, g = 10 + x * 20 / ART_SIZE, b = 14 + (ART_SIZE - y) * 14 / ART_SIZE;
    fakeArt[y * ART_SIZE + x] = (r << 11) | (g << 5) | b; }

  fakeMillis = 400; renderDashboardFrame(0); save("01_clock");
  dashboardPage = true; notificationPanel = false; renderSecondPage(); save("02_dashboard_todo");
  notificationPanel = true; renderSecondPage(); save("03_dashboard_notifications"); dashboardPage = false;
  nowPlayingMode = true; renderNowPlayingPage(); save("04_nowplaying"); nowPlayingMode = false;
  claudeMode = true; renderClaudePage(); save("05_claude_working");
  setText(c.state, sizeof(c.state), "waiting"); c.age = 40; renderClaudePage(); save("06_claude_waiting"); claudeMode = false;
  deckMode = true; renderDeckPage(); save("07_deck");
  deckHold = 11; deckHoldStart = fakeMillis - 350; renderDeckPage(); save("08_deck_lock_hold"); deckHold = -1; deckMode = false;
  infoMode = true; renderInfoPage(); save("09a_info");
  renderInfoPage();
  popup = d.notices[0]; popupVisible = true; save("09_info_with_notification"); infoMode = false;
  settingsMode = true; renderSettings(); save("10_brightness"); settingsMode = false;
  // Night: 01:12, amber clock, capped backlight.
  fakeNow = 1795306320; localtime_r(&fakeNow, &lt); snprintf(currentHour, 3, "%02d", lt.tm_hour); snprintf(currentMinute, 3, "%02d", lt.tm_min);
  nightActive = true; d.weatherUpdated = fakeNow - 4000; fakeMillis = 400; renderDashboardFrame(0); save("11_clock_night_stale_weather");
  // v2.3 Eisenhower board with Kaan's tasks from his reference screenshot (pri 3..0 = columns).
  nightActive = false; fakeNow = 1795354620; fakeMillis = 400;
  const char *board[][3] = {
    {"cickodan belgeni al (tirkt belge cikti)", "3", "0"}, {"c# basla", "3", "1"}, {"nasil yapicagin islere odaklaknalabilecegini arastir", "3", "1"},
    {"Build uniqe Skills", "2", "1"}, {"Reklam Icin yutube kanali ac", "2", "1"}, {"Find Accunts To fix", "2", "1"},
    {"midsa hesap ac yilmasindan once nvidia hisse al", "2", "0"}, {"incogni kullan", "2", "1"},
    {"sirketlere basvur", "1", "0"}, {"Handle linkedin accunt(progile photo )", "1", "1"}, {"bitwarden kur", "1", "1"}, {"google dan datani al", "1", "1"},
    {"matematik calis", "0", "0"}, {"git landing page", "0", "1"}, {"Handle instagram accunt", "0", "0"}, {"portfolionu duzelt", "0", "0"}};
  d.taskCount = 16;
  for (int i = 0; i < 16; ++i) { auto &t = d.tasks[i]; snprintf(t.id, sizeof(t.id), "t%d", i); setText(t.label, sizeof(t.label), board[i][0]);
    t.pri = board[i][1][0] - '0'; t.done = board[i][2][0] == '1'; }
  popupVisible = false; tasksMode = true;
  renderTasksPage(); save("12_tasks_board");
  strcpy(tasksSelId, "t6"); renderTasksPage(); save("13_tasks_selected");
  tasksRmArmedUntil = fakeMillis + 1000; renderTasksPage(); save("14_tasks_rm_armed"); tasksRmArmedUntil = 0; tasksSelId[0] = 0;
  tasksAdding = true; tasksAddCol = 1; strcpy(tasksInput, "yeni gorev"); renderTasksPage(); save("15_tasks_add"); tasksAdding = false;
  return 0;
}
