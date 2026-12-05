#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <WiFi.h>
#include <Wire.h>
#include <time.h>
#include <Preferences.h>
#include <cJSON.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <USB.h>
#include <USBHIDKeyboard.h>
#include <USBHIDConsumerControl.h>
#include <SD.h>
#include <SPI.h>
#include "esp_rom_tjpgd.h"
#include "esp_rom_crc.h"
#include "font/glcdfont.h"
#include "dashboard_model.h"
#include "boot_button.h"
#include "boot_button_selftest.h"
#include "timer_touch.h"
#include "timer_touch_selftest.h"
#include "keyboard_layout.h"

#define TOUCH_MODULES_GT911
#include <TouchLib.h>

#include "photo_background.h"
#include "secrets.h"
#include "bridge_config.h"
#include <ArduinoOTA.h>
#include <WebServer.h>
#include <esp_task_wdt.h>
#include <esp_ota_ops.h>
#include <driver/gpio.h>

// Hang diagnostics (v2.2, 2026-11-23: the loop froze and even ignored the 1200-baud
// bootloader request). The loop task is watched by the task watchdog (15 s); the last
// loop stage survives the watchdog reset in RTC memory and is printed on boot and by I.
RTC_NOINIT_ATTR uint32_t dbgStage, dbgMagic;
uint32_t bootPrevStage = 0;
#define STAGE(n) (dbgStage = (n))

namespace {
USBHIDKeyboard usbKeyboard;
USBHIDConsumerControl usbConsumer;  // media/volume keys for the DECK page
USBHID usbKeyboardStatus;
bool keyboardMode=false;
constexpr int16_t SCREEN_W = 480;
constexpr int16_t SCREEN_H = 272;
constexpr int16_t SPLIT_X = 240;
constexpr uint8_t CLOCK_SCALE = 17;
constexpr int16_t CLOCK_ROW_H = SCREEN_H / 2;
constexpr int16_t CLOCK_X_OFFSET = 8;
constexpr int16_t CLOCK_EDGE_MARGIN = 1;

// v2.1 Arch terminal palette (names kept from v2 so every page re-themes at once).
constexpr uint16_t COLOR_BG = 0x0841;     // #080808 terminal black
constexpr uint16_t COLOR_PINK = 0xFAAA;   // #FF5555 alert red
constexpr uint16_t COLOR_LILAC = 0x149A;  // #1793D1 Arch blue (accent)
constexpr uint16_t COLOR_WHITE = 0xE71C;  // #E0E0E0 terminal foreground
constexpr uint16_t COLOR_MUTED = 0x7BCF;  // #7C7C7C comments
constexpr uint16_t DASHBOARD_FRAME_MS = 120;
constexpr uint8_t BACKLIGHT_PIN = 1;
constexpr uint8_t BACKLIGHT_CHANNEL = 0;
constexpr uint32_t BACKLIGHT_PWM_HZ = 5000;
constexpr uint8_t BACKLIGHT_PWM_BITS = 8;
constexpr int16_t TOUCH_W = 480;
constexpr int16_t TOUCH_H = 272;
constexpr uint8_t TOUCH_INT_PIN = 3;
constexpr uint8_t BOOT_BUTTON_PIN = 0;
BootButton bootButton;
bool touchBlockedUntilRelease = false;
TimerTouch timerTouch;
constexpr uint32_t TOUCH_POLL_MS = 5;
constexpr uint32_t TOUCH_LOST_MS = 180;
constexpr uint32_t SETTINGS_REFRESH_MS = 16;

// Arduino_GFX classic font's 0-9 glyphs. The clock renderer scales the visible
// bitmap to the available row while preserving the logical-pixel proportions.
constexpr uint8_t DIGIT_FONT[10][5] = {
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x72, 0x49, 0x49, 0x49, 0x46}, {0x21, 0x41, 0x49, 0x4D, 0x33},
    {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39},
    {0x3C, 0x4A, 0x49, 0x49, 0x31}, {0x41, 0x21, 0x11, 0x09, 0x07},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x46, 0x49, 0x49, 0x29, 0x1E},
};

constexpr char WARSAW_TZ[] = "CET-1CEST,M3.5.0,M10.5.0/3";
constexpr char NTP_1[] = "pool.ntp.org";
constexpr char NTP_2[] = "time.google.com";
constexpr char NTP_3[] = "time.cloudflare.com";

Arduino_DataBus *bus = new Arduino_ESP32QSPI(
    45 /* CS */, 47 /* SCK */, 21 /* D0 */, 48 /* D1 */, 40 /* D2 */, 39 /* D3 */);
Arduino_GFX *panel = new Arduino_NV3041A(
    bus, GFX_NOT_DEFINED /* RST */, 0 /* rotation */, true /* IPS */);
// GUITION'in resmi JC4827W543 ornekleri tam ekran Canvas kullanir. QSPI panele
// cok sayida parcali komut gondermek yerine tum 480x272 kare PSRAM'de hazirlanir.
Arduino_Canvas *canvas = new Arduino_Canvas(SCREEN_W, SCREEN_H, panel);
Arduino_GFX *gfx = canvas;
TouchLib touch(Wire, 8, 4, 0x5D);

unsigned long lastClockPaint = 0;
// 2026-11-23 (Kaan): official setting. Arduino_GFX NV3041A default = 32 MHz ("NV3041A Maximum
// supported speed"), which the S3 rounds to APB/3 = 26.7 MHz. 40 MHz left stray dots on the
// right side of the panel, even with the strongest pin drive.
int32_t qspiClockHz = 32000000;
unsigned long lastReconnectAttempt = 0;
bool wifiFallbackAttempt = false;
unsigned long lastDashboardPaint = 0;
int lastMinute = -1;
uint8_t dashboardFrame = 0;
bool timeWasValid = false;
bool clockReady = false;
bool wifiWasConnected = false;
bool displayReady = false;
bool displayDirty = false;
bool settingsMode = false;
bool settingsAdjusted = false;
bool touchWasDown = false;
bool touchReady = false;
uint8_t touchAddress = 0x5D;
uint8_t brightness = 128;
int16_t touchCandidateX = 0;
int16_t touchCandidateY = 0;
uint8_t touchStableCount = 0;
enum class TouchGesture { Block, Slider, Surface };
TouchGesture touchGesture = TouchGesture::Block;
unsigned long lastTouchPoll = 0;
unsigned long lastTouchSample = 0;
unsigned long lastSettingsPaint = 0;
bool brightnessDirty = false;
bool settingsRegionDirty = false;
uint32_t maxFullFlushUs = 0;
uint32_t maxSettingsFlushUs = 0;
char currentHour[3] = "--";
char currentMinute[3] = "--";

uint8_t brightnessCap = 255;  // night mode lowers this; the user's level is kept
uint32_t lastInteraction = 0; // touch, BOOT or web panel page choice (smart page order waits for quiet)
void applyBrightness() {
  ledcWrite(BACKLIGHT_CHANNEL, min(brightness, brightnessCap));
}

int8_t readTouchPoint(int16_t &x, int16_t &y) {
  if (!touchReady) return -1;
  const int8_t sample = touch.readSample();
  if (sample != 1 && sample != 2) return sample;
  const TP_Point point = touch.getPoint(0);
  x = point.x;
  y = point.y;
  // Reject invalid packets instead of turning them into edge taps.
  if (x < 0 || x >= TOUCH_W || y < 0 || y >= TOUCH_H) return -1;
  return sample;
}

void markDisplayDirty() {
  if (displayReady) {
    displayDirty = true;
  }
}

void drawPopupOverlay();
void flushDisplay() {
  if (!displayReady || (!displayDirty && !settingsRegionDirty)) {
    return;
  }
  if (displayDirty) drawPopupOverlay();  // notification card on top of whatever page was drawn
  const uint32_t started = micros();
  // Keep every transfer on the canvas' full-screen path. Direct partial
  // NV3041A writes displaced the slider bands on this board.
  const uint32_t stage = dbgStage; STAGE(stage | 0x100);  // 0x1xx = inside panel flush
  gfx->flush();
  STAGE(stage);
  const uint32_t elapsed = micros() - started;
  if (displayDirty) {
    maxFullFlushUs = max(maxFullFlushUs, elapsed);
  } else {
    maxSettingsFlushUs = max(maxSettingsFlushUs, elapsed);
  }
  displayDirty = false;
  settingsRegionDirty = false;
}

void centerText(const char *text, int16_t centerX, int16_t y, uint8_t size,
                uint16_t color) {
  int16_t x1, y1;
  uint16_t w, h;
  gfx->setTextSize(size);
  gfx->setTextColor(color);
  gfx->getTextBounds(text, 0, y, &x1, &y1, &w, &h);
  gfx->setCursor(centerX - static_cast<int16_t>(w / 2), y);
  gfx->print(text);
}

void fitClockText(const char *text, int16_t boxY, uint16_t color) {
  int16_t x1, y1;
  uint16_t w, h;
  gfx->setTextSize(CLOCK_SCALE);
  gfx->setTextColor(color);
  gfx->getTextBounds(text, 0, 0, &x1, &y1, &w, &h);

  const int16_t cursorX = SPLIT_X + ((SCREEN_W - SPLIT_X - w) / 2) - x1 +
                          CLOCK_X_OFFSET;
  const int16_t cursorY = boxY + ((CLOCK_ROW_H - h) / 2) - y1;
  gfx->setCursor(cursorX, cursorY);
  gfx->print(text);
}

void drawEdgeFitClock(const char *text, int16_t rowTop, uint16_t color) {
  int16_t minX = 32767;
  int16_t maxX = -1;
  int16_t minY = 32767;
  int16_t maxY = -1;

  for (uint8_t index = 0; index < 2; ++index) {
    const char character = text[index];
    if (character < '0' || character > '9') {
      return;
    }
    const uint8_t digit = character - '0';
    for (uint8_t column = 0; column < 5; ++column) {
      const uint8_t bits = DIGIT_FONT[digit][column];
      for (uint8_t row = 0; row < 8; ++row) {
        if ((bits & (1U << row)) == 0) {
          continue;
        }
        const int16_t x = index * 6 + column;
        minX = min(minX, x);
        maxX = max(maxX, x);
        minY = min(minY, static_cast<int16_t>(row));
        maxY = max(maxY, static_cast<int16_t>(row));
      }
    }
  }

  const int16_t logicalW = maxX - minX + 1;
  const int16_t logicalH = maxY - minY + 1;
  const int16_t targetH = CLOCK_ROW_H - 2 * CLOCK_EDGE_MARGIN;
  const int16_t targetW =
      (targetH * logicalW + logicalH / 2) / logicalH;
  const int16_t left = SCREEN_W - CLOCK_EDGE_MARGIN - targetW;
  const int16_t top = rowTop + CLOCK_EDGE_MARGIN;

  for (uint8_t index = 0; index < 2; ++index) {
    const uint8_t digit = text[index] - '0';
    for (uint8_t column = 0; column < 5; ++column) {
      const uint8_t bits = DIGIT_FONT[digit][column];
      for (uint8_t row = 0; row < 8; ++row) {
        if ((bits & (1U << row)) == 0) {
          continue;
        }
        const int16_t logicalX = index * 6 + column - minX;
        const int16_t logicalY = row - minY;
        const int16_t x0 = left + logicalX * targetW / logicalW;
        const int16_t x1 =
            left + (logicalX + 1) * targetW / logicalW - 1;
        const int16_t y0 = top + logicalY * targetH / logicalH;
        const int16_t y1 =
            top + (logicalY + 1) * targetH / logicalH - 1;
        gfx->fillRect(x0, y0, x1 - x0 + 1, y1 - y0 + 1, color);
      }
    }
  }
}

#include "terminal_theme.h"
#include "wallpaper.h"
#include "audio_fx.h"

void renderDashboardFrame(uint8_t frame);  // terminal clock, clock_page.h
void renderCurrentPage();
bool popupAllowed();

void renderBrightnessControls() {
  // Same slider geometry as v2 (touch band y 96..166), drawn as terminal cells.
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
  settingsRegionDirty = true;
  brightnessDirty = false;
  lastSettingsPaint = millis();
}

void renderBatteryLine();  // battery.h
void renderSettings() {
  termClear();
  termText("# drag the bar", 38, 88, 1, COLOR_MUTED);
  renderBrightnessControls();
  renderBatteryLine();
  termStatusBar(8, true);
  markDisplayDirty();
}

void updateSlider(int16_t x) {
  const uint8_t next = static_cast<uint8_t>(map(constrain(x, 40, 439), 40, 439, 12, 255));
  if (next == brightness) return;
  brightness = next;
  applyBrightness(); // PWM responds immediately; rendering can be coalesced.
  brightnessDirty = true;
}

// v2.7: keys go over USB when plugged into a PC, else over Wi-Fi via the bridge (hid_link.h).
bool hidUsbReady();
bool hidReady();
bool hidTap(uint8_t mods, uint8_t key, uint16_t consumer = 0);
#include "keyboard_ui.h"
#include "dashboard_ui.h"
bool bridgeOnline() { return dashboard.online; }
#include "hid_link.h"
#include "info_page.h"
#include "deck_page.h"
#include "now_playing_page.h"
#include "lyric_art_page.h"
#include "slideshow_page.h"
#include "claude_page.h"
#include "tasks_page.h"
#include "git_page.h"
#include "cal_page.h"
#include "battery.h"

// BOOT order (v2.1 adds the Claude Code page after Lyric Art). Every page except
// clock/dashboard/keyboard keeps settingsMode set (v2 behaviour); notification
// cards are now allowed everywhere except Lyric Art (strip renderer) and the keyboard.
enum : uint8_t { PG_CLOCK, PG_SLIDES, PG_DASH, PG_NP, PG_LYRIC, PG_CLAUDE, PG_DECK, PG_INFO, PG_BRIGHT, PG_WALL, PG_KBD, PG_TASKS, PG_GIT, PG_CAL, PG_SOUND, PG_BATTERY, PG_COOK };
const char *const PAGE_NAMES[] = {"clock", "slideshow", "dashboard", "nowplaying", "lyricart", "claude",
                                  "deck", "info", "brightness", "wallpaper", "keyboard", "tasks", "git", "cal", "sound", "battery", "cook"};
// BOOT order: the tasks page (v2.2) comes right after the dashboard.
// v2.4: cal after tasks (planning pages together), git after claude (dev pages together).
// v2.4.2: one table for the BOOT button and the tab bar (terminal_theme.h TERM_ORDER).
constexpr const uint8_t (&BOOT_ORDER)[sizeof(TERM_ORDER)] = TERM_ORDER;
constexpr uint8_t EXPECTED_ORDER[] = {PG_CLOCK, PG_SLIDES, PG_DASH, PG_TASKS, PG_CAL, PG_COOK, PG_NP, PG_LYRIC, PG_CLAUDE, PG_GIT, PG_DECK, PG_INFO, PG_BRIGHT, PG_SOUND, PG_BATTERY, PG_WALL, PG_KBD};
constexpr bool sameOrder(uint8_t i = 0) { return i == sizeof(EXPECTED_ORDER) || (BOOT_ORDER[i] == EXPECTED_ORDER[i] && sameOrder(i + 1)); }
static_assert(sizeof(EXPECTED_ORDER) == sizeof(TERM_ORDER) && sameOrder(), "TERM_ORDER must match the PG_* ids");
constexpr uint8_t PAGE_COUNT = sizeof(PAGE_NAMES) / sizeof(PAGE_NAMES[0]);
static_assert(PAGE_COUNT == sizeof(TERM_WINDOWS) / sizeof(TERM_WINDOWS[0]), "status bar names");
#include "sound_page.h"
#include "battery_page.h"
#include "cook_page.h"
#include "ota_update.h"

uint8_t currentPageIndex() {
  if (keyboardMode) return PG_KBD;
  if (tasksMode) return PG_TASKS;
  if (gitMode) return PG_GIT;
  if (calMode) return PG_CAL;
  if (soundMode) return PG_SOUND;
  if (batteryMode) return PG_BATTERY;
  if (cookMode) return PG_COOK;
  if (wallpaperMode) return PG_WALL;
  if (slideshowMode) return PG_SLIDES;
  if (nowPlayingMode) return PG_NP;
  if (lyricArtMode) return PG_LYRIC;
  if (claudeMode) return PG_CLAUDE;
  if (deckMode) return PG_DECK;
  if (infoMode) return PG_INFO;
  if (settingsMode) return PG_BRIGHT;
  return dashboardPage ? PG_DASH : PG_CLOCK;
}

bool popupAllowed() { return !keyboardMode && !lyricArtMode; }
void drawPopupOverlay() { if (popupVisible && popupAllowed()) renderPopup(); }

int pageIndexOf(const char *name) {
  for (uint8_t i = 0; i < PAGE_COUNT; ++i) if (!strcmp(name, PAGE_NAMES[i])) return i;
  return -1;
}

// Redraw whatever page is open without resetting its state (popup open/close).
void renderCurrentPage() {
  if (slideshowMode) renderSlideshowPage(); else if (wallpaperMode) renderWallpaperPage();
  else if (nowPlayingMode) renderNowPlayingPage(); else if (lyricArtMode) renderLyricArtPage();
  else if (claudeMode) renderClaudePage(); else if (tasksMode) renderTasksPage(); else if (gitMode) renderGitPage(); else if (calMode) renderCalPage(); else if (soundMode) renderSoundPage(); else if (batteryMode) renderBatteryPage(); else if (cookMode) renderCookPage(); else if (deckMode) renderDeckPage();
  else if (infoMode) renderInfoPage(); else if (settingsMode) renderSettings(); else renderActivePage();
}

void showPage(uint8_t page) {
  // Never let a contact started on the previous page operate the next one.
  touchBlockedUntilRelease = touchBlockedUntilRelease || touchWasDown || touchStableCount || timerTouch.active() ||
                            keyboardHeld>=0 || keyboardCandidate>=0 || keyboardBlocked;
  keyboardReset();
  timerTouch.cancel();
  touchWasDown = false;
  touchStableCount = 0;
  touchGesture = TouchGesture::Block;
  popupVisible = false;
  popupOffset = 0;
  brightnessDirty = false;
  dashboardDirty = false;
  deckFlash = -1; deckHold = -1;
  keyboardMode = slideshowMode = wallpaperMode = nowPlayingMode = lyricArtMode = deckMode = infoMode = claudeMode = tasksMode = gitMode = calMode = soundMode = batteryMode = cookMode = false;
  dashboardPage = page == PG_DASH;
  settingsMode = page != PG_CLOCK && page != PG_DASH && page != PG_KBD;
  if (page == PG_DASH) notificationPanel = false;
  if (page == PG_WALL) wallpaperError[0] = 0;
  slideshowMode = page == PG_SLIDES; nowPlayingMode = page == PG_NP; lyricArtMode = page == PG_LYRIC;
  claudeMode = page == PG_CLAUDE; deckMode = page == PG_DECK; infoMode = page == PG_INFO;
  wallpaperMode = page == PG_WALL; keyboardMode = page == PG_KBD; tasksMode = page == PG_TASKS;
  gitMode = page == PG_GIT; calMode = page == PG_CAL; soundMode = page == PG_SOUND; batteryMode = page == PG_BATTERY; cookMode = page == PG_COOK;
  if (tasksMode) { tasksSelId[0] = 0; tasksRmArmedUntil = 0; }
  renderCurrentPage();
  Serial.printf("PAGE %s\n", PAGE_NAMES[currentPageIndex()]);
}

void advancePage() {
  const uint8_t current = currentPageIndex();
  uint8_t pos = 0;
  while (pos < PAGE_COUNT && BOOT_ORDER[pos] != current) ++pos;
  showPage(BOOT_ORDER[(pos + 1) % PAGE_COUNT]);
}
static_assert(sizeof(BOOT_ORDER) == PAGE_COUNT, "boot order lists every page");

#include "clock_page.h"
bool nightNow() { return nightActive; }

void handleBootButton() {
  if (bootButton.update(digitalRead(BOOT_BUTTON_PIN) == LOW, millis())) { lastInteraction = millis(); if (cookState == CookState::Ringing) cookStopRing(); else { advancePage(); soundPlay(SND_PAGE); } }
}

// Wallpaper upload from the PC bridge. v2.7: the same steps serve USB CDC (receiveWallpaper)
// and Wi-Fi (POST /wallpaper, wifiLinkRoutes). The file is written to a temp name,
// CRC-checked, decoded once, then made active.
struct WallpaperRx { File f; char name[40]; unsigned long size, got; uint32_t crc, expected; bool ok; };
const char *WALLPAPER_TMP = "/wallpapers/.upload.tmp";

const char *wallpaperRxBegin(WallpaperRx &rx, const char *name, unsigned long size, uint32_t expected) {
  rx = WallpaperRx{}; rx.size = size; rx.expected = expected; rx.ok = false;
  if (strlen(name) >= sizeof(rx.name)) return "name";
  strlcpy(rx.name, name, sizeof(rx.name));
  for (const char *c = rx.name; *c; ++c)
    if (!isalnum(static_cast<unsigned char>(*c)) && *c != '-' && *c != '_' && *c != '.') return "name";
  const char *ext = strrchr(rx.name, '.');
  if (rx.name[0] == '.' || !ext || strcasecmp(ext, ".jpg")) return "name";
  if (size < 64 || size > 1024UL * 1024UL) return "size";
  if (!sdReady) return "no-sd";
  SD.remove(WALLPAPER_TMP);
  rx.f = SD.open(WALLPAPER_TMP, FILE_WRITE);
  if (!rx.f) return "open";
  rx.ok = true;
  return nullptr;
}
bool wallpaperRxWrite(WallpaperRx &rx, const uint8_t *data, size_t n) {
  if (!rx.ok) return false;
  if (rx.got + n > rx.size || rx.f.write(data, n) != n) { rx.ok = false; return false; }
  rx.crc = esp_rom_crc32_le(rx.crc, data, n);
  rx.got += n;
  return true;
}
// Result: "DONE <index> <last> <ms>", "DUP <index> <last> <existing>" or "ERR <why>".
String wallpaperRxFinish(WallpaperRx &rx, bool timedOut = false) {
  if (rx.f) rx.f.close();
  if (!rx.ok || timedOut || rx.got != rx.size || rx.crc != rx.expected) {
    SD.remove(WALLPAPER_TMP);
    return String("ERR ") + (timedOut || rx.got != rx.size ? "timeout" : rx.ok ? "crc" : "write");
  }
  const char *name = rx.name;
  char line[80];
  // Same picture already on the card? Keep the old file, make it active, do not add a copy.
  if (uint16_t *scratch = static_cast<uint16_t *>(heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM))) {
    refreshWallpaperHashes(scratch);
    const bool decoded = decodeWallpaper(".upload.tmp", scratch);
    const uint64_t hash = decoded ? pictureHash(scratch) : 0;
    heap_caps_free(scratch);
    const char *dup = decoded ? findDuplicateWallpaper(hash, name) : nullptr;
    if (dup) {
      SD.remove(WALLPAPER_TMP);
      const uint16_t index = wallpaperIndexOf(dup);
      selectWallpaper(index, true);
      if (wallpaperMode) wallpaperDirty = true; else if (!settingsMode) dashboardDirty = true;
      snprintf(line, sizeof(line), "DUP %u %u %s", index, wallpaperCount - 1, dup);
      return line;
    }
    if (!decoded) wallpaperError[0] = 0;  // the regular path below reports decode errors
  }
  char path[56]; snprintf(path, sizeof(path), "/wallpapers/%s", name);
  SD.remove(path);
  if (!SD.rename(WALLPAPER_TMP, path)) { SD.remove(WALLPAPER_TMP); return "ERR rename"; }
  char current[40] = "";
  if (wallpaperIndex) strlcpy(current, wallpaperNames[wallpaperIndex - 1], sizeof(current));
  scanWallpapers();
  wallpaperIndex = current[0] ? wallpaperIndexOf(current) : 0;
  const uint16_t index = wallpaperIndexOf(name);
  if (!index || !selectWallpaper(index, true)) {
    snprintf(line, sizeof(line), "ERR decode %s", wallpaperError);
    SD.remove(path); scanWallpapers();
    // The failed decode overwrote the preview buffer; restore the active picture.
    selectWallpaper(current[0] ? wallpaperIndexOf(current) : 0, false);
    wallpaperError[0] = 0;
    return line;
  }
  if (wallpaperMode) wallpaperDirty = true;
  else if (!settingsMode) dashboardDirty = true;
  snprintf(line, sizeof(line), "DONE %u %u %lu", index, wallpaperCount - 1, wallpaperLoadMs);
  return line;
}

// USB CDC. Host: 'P' "<name> <size> <crc32 hex>\n", waits "UPLOAD READY", then sends
// 2 KB chunks; each is acknowledged with "UPLOAD ACK <total>".
void receiveWallpaper() {
  Serial.setTimeout(2000);
  const String header = Serial.readStringUntil('\n');
  char name[40] = ""; unsigned long size = 0, expected = 0;
  if (sscanf(header.c_str(), "%39s %lu %lx", name, &size, &expected) != 3) { Serial.println("UPLOAD ERR header"); return; }
  static WallpaperRx rx;
  if (const char *why = wallpaperRxBegin(rx, name, size, expected)) { Serial.printf("UPLOAD ERR %s\n", why); return; }
  Serial.println("UPLOAD READY");
  static uint8_t buf[2048];
  unsigned long sinceAck = 0, last = millis();
  bool timedOut = false;
  while (rx.got < size) {
    const size_t n = Serial.read(buf, min<unsigned long>(sizeof(buf), size - rx.got));
    esp_task_wdt_reset();
    if (!n) {
      if (millis() - last > 3000) { timedOut = true; break; }
      delay(1); continue;
    }
    last = millis();
    if (!wallpaperRxWrite(rx, buf, n)) break;
    sinceAck += n;
    if (sinceAck >= sizeof(buf) || rx.got == size) { Serial.printf("UPLOAD ACK %lu\n", rx.got); sinceAck = 0; }
  }
  Serial.printf("UPLOAD %s\n", wallpaperRxFinish(rx, timedOut).c_str());
}

// v2.7 Wi-Fi: POST /wallpaper?name=&size=&crc= (multipart), GET/POST /page[?name=].
// Same server as /battery (port 80); only the bridge may call them (its bearer token).
bool wifiLinkAuthorized() {
  if (bridgeAuthorized(batteryWeb.header("Authorization"))) return true;
  batteryWeb.send(401, "application/json", "{\"error\":\"token\"}");
  return false;
}
WallpaperRx wifiRx;
const char *wifiRxError = nullptr;
void wifiLinkRoutes() {
  static const char *headers[] = {"Authorization"};
  batteryWeb.collectHeaders(headers, 1);
  auto pageRoute = [] {
    if (!wifiLinkAuthorized()) return;
    if (batteryWeb.hasArg("name")) {
      const int page = pageIndexOf(batteryWeb.arg("name").c_str());
      if (page < 0) { batteryWeb.send(400, "application/json", "{\"error\":\"page\"}"); return; }
      lastInteraction = millis();
      showPage(uint8_t(page));
    }
    batteryWeb.send(200, "application/json", String("{\"page\":\"") + PAGE_NAMES[currentPageIndex()] + "\"}");
  };
  batteryWeb.on("/page", HTTP_GET, pageRoute);
  batteryWeb.on("/page", HTTP_POST, pageRoute);
  batteryWeb.on("/wallpaper", HTTP_POST, [] {
    const bool authorized = wifiLinkAuthorized();  // sends 401 itself
    if (!authorized) { if (wifiRx.f) { wifiRx.f.close(); SD.remove(WALLPAPER_TMP); } return; }
    if (wifiRxError) { batteryWeb.send(400, "application/json", String("{\"error\":\"") + wifiRxError + "\"}"); return; }
    const String result = wallpaperRxFinish(wifiRx);
    unsigned index = 0, last = 0; unsigned long ms = 0; char extra[40] = "";
    if (result.startsWith("DONE") && sscanf(result.c_str() + 5, "%u %u %lu", &index, &last, &ms) == 3)
      batteryWeb.send(200, "application/json", String("{\"index\":") + index + ",\"total\":" + last + ",\"load_ms\":" + ms + "}");
    else if (result.startsWith("DUP") && sscanf(result.c_str() + 4, "%u %u %39s", &index, &last, extra) == 3)
      batteryWeb.send(200, "application/json", String("{\"duplicate\":true,\"index\":") + index + ",\"total\":" + last + ",\"name\":\"" + extra + "\"}");
    else batteryWeb.send(400, "application/json", "{\"error\":\"" + result.substring(4) + "\"}");
    Serial.printf("UPLOAD WIFI %s\n", result.c_str());
  }, [] {
    HTTPUpload &up = batteryWeb.upload();
    esp_task_wdt_reset();
    if (up.status == UPLOAD_FILE_START) {
      wifiRxError = nullptr;
      if (!bridgeAuthorized(batteryWeb.header("Authorization"))) { wifiRxError = "token"; return; }
      wifiRxError = wallpaperRxBegin(wifiRx, batteryWeb.arg("name").c_str(), strtoul(batteryWeb.arg("size").c_str(), nullptr, 10),
                                     strtoul(batteryWeb.arg("crc").c_str(), nullptr, 16));
    } else if (up.status == UPLOAD_FILE_WRITE) {
      if (!wifiRxError && !wallpaperRxWrite(wifiRx, up.buf, up.currentSize)) wifiRxError = "write";
    } else if (up.status == UPLOAD_FILE_ABORTED) {
      wifiRxError = "aborted";
    }
    if (wifiRxError && wifiRx.f) { wifiRx.f.close(); SD.remove(WALLPAPER_TMP); }
  });
}

// "X<name>\n": delete one uploaded wallpaper. If it was active, fall back to built-in.
void deleteWallpaper() {
  Serial.setTimeout(2000);
  String name = Serial.readStringUntil('\n'); name.trim();
  if (!sdReady || name.isEmpty() || name.indexOf('/') >= 0 || name[0] == '.') { Serial.println("DELETE ERR name"); return; }
  char current[40] = "";
  if (wallpaperIndex) strlcpy(current, wallpaperNames[wallpaperIndex - 1], sizeof(current));
  if (!SD.remove(("/wallpapers/" + name).c_str())) { Serial.println("DELETE ERR missing"); return; }
  scanWallpapers();
  const uint16_t keep = name == current ? 0 : (current[0] ? wallpaperIndexOf(current) : 0);
  if (name == current) selectWallpaper(0, true); else wallpaperIndex = keep;
  if (wallpaperMode) wallpaperDirty = true; else if (!settingsMode) dashboardDirty = true;
  Serial.printf("DELETE DONE %u\n", wallpaperCount - 1);
}

void handleSerialDiagnostics() {
  if (!Serial.available()) return;
  const char key = Serial.read();
  if (key == 'T') {
    Serial.printf("BOOT_SELFTEST %s\n", bootButtonSelfTest() ? "PASS" : "FAIL");
  } else if (key == 'G') {
    Serial.printf("TIMER_TOUCH_SELFTEST %s\n", timerTouchSelfTest() ? "PASS" : "FAIL");
  } else if (key == 'J') {
    Serial.printf("GT911_MAX_CONTACTS %d\n", touch.maxContacts());
  } else if (key == 'E') {
    Serial.printf("KEYBOARD_SELFTEST %s\n", keyboardLayoutSelfTest()?"PASS":"FAIL");
  } else if (key == 'V' && keyboardMode) {
    // HID test uses the same touch handler; host test grabs this device first.
    keyboardTouchSample(1,26,93,millis());keyboardTouchSample(1,26,93,millis());
    keyboardTouchSample(0,0,0,millis());
  } else if (key == 'B') {
    lastInteraction = millis(); advancePage(); flushDisplay();
  } else if (key == 'g') {
    // "g<name>\n": open that page directly (web panel); "g?\n" only reports it.
    Serial.setTimeout(500);
    String name = Serial.readStringUntil('\n'); name.trim();
    const int page = pageIndexOf(name.c_str());
    if (page >= 0) { lastInteraction = millis(); showPage(page); flushDisplay(); }
    else if (name == "?") Serial.printf("PAGE %s\n", PAGE_NAMES[currentPageIndex()]);
    else Serial.println("PAGE ERR");
  } else if (key == 'U' && popupAllowed()) {
    // Local rendering preview; does not create or forward a real notification.
    popup={};
    strlcpy(popup.app,"ESP UI PREVIEW",sizeof(popup.app));
    strlcpy(popup.title,"A longer notification title now fits across two readable lines",sizeof(popup.title));
    strlcpy(popup.text,"The blurred background stays visible behind this message. Smaller text leaves room for more details in the same notification popup.",sizeof(popup.text));
    popupVisible=true;popupOffset=0;popupUntil=millis()+POPUP_MS;
    renderCurrentPage();flushDisplay();
  } else if (key == 'X') {
    deleteWallpaper();
  } else if (key == 'P') {
    receiveWallpaper();
  } else if (key == 'W') {
    Serial.printf("WALLPAPER sd=%u count=%u index=%u custom=%u file=%s err=%s load_ms=%lu\n", sdReady,
      wallpaperCount - 1, wallpaperIndex, wallpaperCustom,
      wallpaperIndex ? wallpaperNames[wallpaperIndex - 1] : "built-in", wallpaperError, wallpaperLoadMs);
  } else if ((key == '>' || key == '<') && wallpaperMode) {
    stepWallpaper(key == '>' ? 1 : -1); renderWallpaperPage(); flushDisplay();
  } else if (key == 'K') {
    // "K<0-9|a|b>": press one DECK tile through the same path as a tap.
    Serial.setTimeout(500);
    char slot = 0;
    if (Serial.readBytes(&slot, 1) == 1 && deckMode) {
      const int index = slot >= '0' && slot <= '9' ? slot - '0' : slot == 'a' ? 10 : slot == 'b' ? 11 : -1;
      if (index >= 0) deckSend(index, false);
    } else Serial.println("DECK ignored");
  } else if (key == 'L' && nowPlayingMode) {
    nowPlayingTap(NP_ART_X + ART_SIZE / 2, NP_ART_Y + ART_SIZE / 2);  // same as tapping the cover
  } else if (key == '^') {
    // '^<0-3>': QSPI pin drive strength (signal-integrity test for 40 MHz).
    delay(20);
    const int level = Serial.read() - '0';
    if (level >= 0 && level <= 3) {
      for (gpio_num_t pin : {GPIO_NUM_45, GPIO_NUM_47, GPIO_NUM_21, GPIO_NUM_48, GPIO_NUM_40, GPIO_NUM_39})
        gpio_set_drive_capability(pin, gpio_drive_cap_t(level));
      markDisplayDirty();
    }
    Serial.printf("QSPI_DRIVE %d\n", level);
  } else if (key == '%') {
    // '%': toggle QSPI clock 40 <-> 26.7 MHz; '%m' (next byte) toggles strip mirroring for captures.
    delay(20);
    if (Serial.peek() == 'm') { Serial.read(); laMirror = !laMirror; Serial.printf("LA_MIRROR %u\n", laMirror); }
    else {
      qspiClockHz = qspiClockHz == 40000000 ? 32000000 : 40000000;
      static_cast<Arduino_ESP32QSPI *>(bus)->setClock(qspiClockHz);
      Serial.printf("QSPI_CLOCK %d kHz\n", static_cast<Arduino_ESP32QSPI *>(bus)->actualClockKHz());
      markDisplayDirty();
    }
  } else if (key == '#') {
    // Display pipeline benchmark: where does a full frame's time go?
    auto *qspi = static_cast<Arduino_ESP32QSPI *>(bus);
    auto avgFlush = [&](uint8_t n) { const uint32_t t0 = micros(); for (uint8_t i = 0; i < n; ++i) gfx->flush(); return (micros() - t0) / n; };
    Serial.printf("BENCH clock=%d kHz frame=%u bytes\n", qspi->actualClockKHz(), SCREEN_W * SCREEN_H * 2);
    qspi->pipelined = false; Serial.printf("BENCH flush_old_us=%lu\n", avgFlush(10));
    qspi->pipelined = true;  Serial.printf("BENCH flush_pipelined_us=%lu\n", avgFlush(10));
    const int32_t clocks[] = {32000000, 40000000, 48000000, 60000000, 80000000};
    for (const int32_t hz : clocks) {
      qspi->setClock(hz);
      Serial.printf("BENCH clock_req=%ld actual=%d kHz flush_us=%lu\n", long(hz), qspi->actualClockKHz(), avgFlush(10));
    }
    qspi->setClock(32000000);
    uint16_t *fb = canvas->getFramebuffer();
    static uint32_t scratch[2048];
    uint32_t t0 = micros();
    for (uint8_t r = 0; r < 5; ++r)
      for (uint32_t off = 0; off < uint32_t(SCREEN_W) * SCREEN_H / 2; off += 2048) {
        const uint32_t *src = reinterpret_cast<const uint32_t *>(fb) + off;
        for (uint32_t i = 0; i < 2048; ++i) { const uint32_t v = src[i]; scratch[i] = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu); }
      }
    Serial.printf("BENCH swap_psram_to_sram_us=%lu\n", (micros() - t0) / 5);
    t0 = micros();
    for (uint8_t r = 0; r < 5; ++r) { uint32_t *d = reinterpret_cast<uint32_t *>(fb); for (uint32_t i = 0; i < uint32_t(SCREEN_W) * SCREEN_H / 2; ++i) d[i] = 0x10821082u * r; }
    Serial.printf("BENCH fill_psram_frame_us=%lu\n", (micros() - t0) / 5);
    uint32_t *strip = static_cast<uint32_t *>(heap_caps_malloc(SCREEN_W * 34 * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    if (strip) {
      t0 = micros();
      for (uint8_t r = 0; r < 5; ++r) for (uint8_t k = 0; k < 8; ++k) for (uint32_t i = 0; i < SCREEN_W * 34 / 2; ++i) strip[i] = 0x10821082u * k;
      Serial.printf("BENCH fill_sram_frame_us=%lu\n", (micros() - t0) / 5);
      // Pure wire time: stream eight internal strips (no swap, no PSRAM).
      panel->startWrite(); static_cast<Arduino_TFT *>(panel)->writeAddrWindow(0, 0, SCREEN_W, SCREEN_H);
      t0 = micros();
      qspi->streamBegin();
      for (uint8_t k = 0; k < 8; ++k) qspi->streamChunk(reinterpret_cast<uint16_t *>(strip), SCREEN_W * 34 / 2), qspi->streamChunk(reinterpret_cast<uint16_t *>(strip) + SCREEN_W * 17, SCREEN_W * 34 / 2);
      qspi->streamEnd();
      Serial.printf("BENCH wire_only_sram_us=%lu\n", micros() - t0);
      panel->endWrite();
      heap_caps_free(strip);
    }
    Serial.println("BENCH_END");
    markDisplayDirty();
  } else if (key == 'H') {
    // "H<name>\n": stream one SD wallpaper file (for host-side checks/backups).
    Serial.setTimeout(2000);
    String name = Serial.readStringUntil('\n'); name.trim();
    File f = (sdReady && name.length() && name.indexOf('/') < 0) ? SD.open(("/wallpapers/" + name).c_str()) : File();
    if (!f) { Serial.println("FILE ERR"); return; }
    Serial.printf("FILE %u\n", unsigned(f.size()));
    static uint8_t fbuf[1024];
    while (f.available()) { const size_t n = f.read(fbuf, sizeof(fbuf)); Serial.write(fbuf, n); }
    f.close();
    Serial.println("\nFILE_END");
  } else if (key == 'Q') {
    // List every SD wallpaper with its picture hash (computes and caches missing ones).
    if (uint16_t *scratch = static_cast<uint16_t *>(heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM))) {
      refreshWallpaperHashes(scratch); heap_caps_free(scratch);
      for (uint16_t i = 0; i < wallpaperHashCount; ++i)
        Serial.printf("HASH %s %08lx%08lx\n", wallpaperHashes[i].name, (unsigned long)(wallpaperHashes[i].hash >> 32), (unsigned long)wallpaperHashes[i].hash);
    }
    Serial.printf("HASH_END %u\n", wallpaperHashCount);
  } else if (key == 'F') {
    showPage(PG_SLIDES); flushDisplay();
  } else if (key == 'R' && slideshowMode) {
    ssNext(true);  // next random picture, same as a tap
  } else if (key == 'Z' && lyricArtMode) {
    laDemo = !laDemo; laSlots[laCurrent].index = -2;  // style demo on/off
  } else if (key == 'j') {
    // "j<length>\n<bytes>": load a lyrics payload (text + optional glyph pack) over USB for
    // testing Lyric Art without a playing song; "j0\n" returns to the bridge's lyrics.
    Serial.setTimeout(3000);
    const size_t size = Serial.readStringUntil('\n').toInt();
    static char *buf = nullptr;
    if (!buf) buf = static_cast<char *>(heap_caps_malloc(400 * 1024, MALLOC_CAP_SPIRAM));
    size_t got = 0;
    if (buf && size && size <= 400 * 1024) {
      Serial.println("LYRICS READY");
      const uint32_t until = millis() + 20000;
      while (got < size && millis() < until) esp_task_wdt_reset(), got += Serial.readBytes(buf + got, min<size_t>(1024, size - got));
    }
    npLyricsInjected = size && got == size;
    if (npLyricsInjected) { npParseLyricsFrom(buf, size); strlcpy(npLyricsId, dashboard.mediaLyrics, sizeof(npLyricsId)); }
    else { npLyricsId[0] = 0; npParseLyrics(); }
    laSlots[laCurrent].index = -2;
    Serial.printf("LYRICS %s lines=%u glyphs=%u\n", npLyricsInjected ? "INJECTED" : "BRIDGE", npLyricsCount, npGlyphCount);
  } else if (key == 'z' && lyricArtMode) {
    laDemoMs = laDemoMs == 2600 ? 800 : 2600;  // fast demo: lines change like a fast song
    Serial.printf("LA_DEMO_MS %u\n", laDemoMs);
  } else if (key == 'A') {
    showPage(PG_LYRIC); flushDisplay();
  } else if (key == 'M') {
    showPage(PG_NP); flushDisplay();
  } else if (key == 'O') {
    showPage(PG_DECK); flushDisplay();
  } else if (key == 'Y') {
    showPage(PG_INFO); flushDisplay();
  } else if (key == 'k') {
    showPage(PG_TASKS); flushDisplay();
  } else if (key == 'u') {
    // "u<x> <y> <dx> <dy>\n": inject a tap/swipe on the tasks page (tests).
    Serial.setTimeout(500);
    const int x = Serial.parseInt(), y = Serial.parseInt(), dx = Serial.parseInt(), dy = Serial.parseInt();
    if (tasksMode) { if (abs(dx) < 13 && abs(dy) < 13) tasksTap(x, y); else tasksSwipe(x, y, dx, dy); }
    Serial.printf("TASKS sel=%s count=%u\n", tasksSelId, dashboard.taskCount);
  } else if (key == 'c') {
    showPage(PG_CLAUDE); flushDisplay();
  } else if (key == 'q') {
    showPage(PG_GIT); flushDisplay();
  } else if (key == 'w') {
    showPage(PG_SOUND); flushDisplay();
  } else if (key == 'v') {
    showPage(PG_BATTERY); flushDisplay();
  } else if (key == 'o') {
    // "o\n" open the cook page; "os<sec>" set, "og" start/pause (silent ring), "or" reset, "o?" report.
    Serial.setTimeout(300);
    String arg = Serial.readStringUntil('\n'); arg.trim();
    if (arg.startsWith("s")) { cookSetMs = constrain(arg.substring(1).toInt(), 1L, long(COOK_MAX_MS / 1000)) * 1000UL; cookReset(); }
    else if (arg == "g") { if (cookState == CookState::Running) cookPause(); else cookStart(true); }
    else if (arg == "r") cookReset();
    else if (arg != "?") { showPage(PG_COOK); flushDisplay(); }
    char t[16]; cookFormat(t, sizeof(t), cookRemainingMs());
    Serial.printf("COOK state=%u left=%s set=%lus silent=%u\n", unsigned(cookState), t, cookSetMs / 1000, cookSilent);
  } else if (key == 'n') {
    // "n?\n" report, "nv<0-100>\n" volume, "np<id>\n" play (forced; tests use nv0 first = silent).
    Serial.setTimeout(500);
    String arg = Serial.readStringUntil('\n'); arg.trim();
    if (arg.startsWith("v")) { sound.volume = constrain(arg.substring(1).toInt(), 0, 100); soundSave(); soundDirty = soundMode; }
    else if (arg.startsWith("p")) soundPlay(uint8_t(arg.substring(1).toInt()), true);
    Serial.printf("SOUND vol=%u ui=%u notify=%u night_mute=%u tone=%s played=%lu night=%u\n", sound.volume, sound.ui,
      sound.notify, sound.nightMute, SOUND_TONE_NAMES[sound.tone], (unsigned long)snd::played, nightNow());
  } else if (key == 'b') {
    Serial.setTimeout(300);
    if (Serial.peek() == 'c') { Serial.read(); batteryCalibrate(Serial.readStringUntil('\n').toInt()); }
    Serial.printf("BATTERY cal=%u present=%u mv=%u raw_mv=%u pct=%u charging=%u trend_mv=%d usb=%u adc_mv=%u\n", batCal, battery.present,
      battery.mv, battery.rawMv, battery.pct, battery.charging, battery.trendMv, bool(USB), analogReadMilliVolts(BAT_PIN));
  } else if (key == 'a') {
    showPage(PG_CAL); flushDisplay();
  } else if (key == 'D' || key == 'C' || key == 'N') {
    showPage(key == 'C' ? PG_CLOCK : PG_DASH); notificationPanel = key == 'N';
    renderActivePage(); flushDisplay();
  } else if (key == 'S') {
    Serial.printf("FRAME_RGB565 %u\n", SCREEN_W * SCREEN_H * 2);
    Serial.write(reinterpret_cast<uint8_t *>(canvas->getFramebuffer()), SCREEN_W * SCREEN_H * 2);
    Serial.println("\nFRAME_END");
  } else if (key == 'I') {
    Serial.printf("V21 night=%u cap=%u auto=%s seq=%lu idle_s=%lu claude=%s\n", nightActive, brightnessCap,
      dashboard.autoPage, (unsigned long)dashboard.autoSeq, (millis() - lastInteraction) / 1000, dashboard.claude.state);
    Serial.printf("NET action=%d state=%d len=%d decode=%d pending=%u\n", netLastActionCode, netLastStateCode, netLastStateLen, netLastDecode, dashboardCommandsPending());
    Serial.printf("HANG prev_stage=%lu now_stage=%lu qspi_khz=%d\n", (unsigned long)bootPrevStage, (unsigned long)dbgStage,
      static_cast<Arduino_ESP32QSPI *>(bus)->actualClockKHz());
    Serial.printf("FW v" FW_VERSION " ota=%u part=%s bat_mv=%u bat_pct=%u sound_vol=%u\n", otaStarted,
      esp_ota_get_running_partition() ? esp_ota_get_running_partition()->label : "?", battery.mv, battery.pct, sound.volume);
    Serial.printf("RESET reason=%d uptime_s=%lu heap=%u psram=%u\n", int(esp_reset_reason()), millis() / 1000, ESP.getFreeHeap(), ESP.getFreePsram());
    Serial.printf("DASHBOARD online=%u phone=%u tasks=%u notices=%u pomo=%lu page=%s weather=%u code=%u temp=%d popup_us=%lu popup_last_us=%lu usb_hid=%u wifi=%u ssid=%s\n",
      dashboard.online, dashboard.phoneConnected, dashboard.taskCount, dashboard.noticeCount, pomoRemaining(),
      PAGE_NAMES[currentPageIndex()],
      dashboard.weatherValid,dashboard.weatherCode,dashboard.temperature,maxPopupRenderUs,lastPopupRenderUs,bool(USB),
      WiFi.status()==WL_CONNECTED,WiFi.SSID().c_str());
    Serial.printf("WIFI ip=%s mask=%s gw=%s dns=%s bssid=%s ch=%d rssi=%d mac=%s\n",
      WiFi.localIP().toString().c_str(), WiFi.subnetMask().toString().c_str(), WiFi.gatewayIP().toString().c_str(),
      WiFi.dnsIP().toString().c_str(), WiFi.BSSIDstr().c_str(), int(WiFi.channel()), int(WiFi.RSSI()), WiFi.macAddress().c_str());
  }
}

void finishTouch(bool cancelled) {
  if (soundMode && touchWasDown && touchGesture == TouchGesture::Slider) soundSliderDone();
  if (!cancelled && touchWasDown) {
    if (touchGesture == TouchGesture::Surface && tasksMode) {
      const int16_t dx = touchCandidateX - touchStartX, dy = touchCandidateY - touchStartY;
      if (abs(dx) < 13 && abs(dy) < 13) tasksTap(touchStartX, touchStartY);
      else if (abs(dx) > 28 || abs(dy) > 28) tasksSwipe(touchStartX, touchStartY, dx, dy);
    } else if (touchGesture == TouchGesture::Surface && wallpaperMode) {
      // Tap left/right half, or swipe: left swipe = next, right swipe = previous.
      const int16_t dx = touchCandidateX - touchStartX;
      if (abs(dx) > 28) stepWallpaper(dx < 0 ? 1 : -1);
      else if (abs(dx) < 13 && abs(touchCandidateY - touchStartY) < 13) stepWallpaper(touchStartX < SCREEN_W / 2 ? -1 : 1);
    } else if (touchGesture == TouchGesture::Surface) {
      const int16_t dx = touchCandidateX - touchStartX;
      const int16_t dy = touchCandidateY - touchStartY;
      if (abs(dx) > 28 || abs(dy) > 28) dashboardSwipe(dx, dy);
      else if (abs(dx) < 13 && abs(dy) < 13) {
        dashboardTap(touchStartX, touchStartY);
      } else if (popupVisible) { popupOffset = 0; dashboardDirty = true; }
    }
  } else if (popupVisible && popupOffset) { popupOffset = 0; dashboardDirty = true; }
  touchWasDown = false;
  touchStableCount = 0;
  touchGesture = TouchGesture::Block;
}

void handleTouch() {
  const unsigned long now = millis();
  if (now - lastTouchPoll < TOUCH_POLL_MS) return;
  lastTouchPoll = now;
  int16_t x = 0, y = 0;
  const int8_t sample = readTouchPoint(x, y);
  if (sample < 0) {
    // Ready=0 means the GT911 has not produced another report yet. Preserve
    // the current gesture; cancel only if reporting stops for a long time.
    if ((touchWasDown || touchStableCount || timerTouch.active()) && now - lastTouchSample > TOUCH_LOST_MS) {
      if(timerTouch.active())touchBlockedUntilRelease=true;
      finishTouch(true);
      timerTouch.cancel();
    }
    return;
  }
  lastTouchSample = now;
  if (sample > 0) lastInteraction = now;
  if (touchBlockedUntilRelease) {
    if (sample == 0) touchBlockedUntilRelease = false;
    return;
  }
  if(keyboardMode) {keyboardTouchSample(sample,x,y,now);return;}
  const bool timerEnabled = dashboardPage && !settingsMode && !popupVisible;
  if (timerTouch.active() && !timerEnabled) {
    timerTouch.cancel(); finishTouch(true);
    touchBlockedUntilRelease = sample != 0;
    return;
  }
  if (timerTouch.active() || (timerEnabled && !touchWasDown && !touchStableCount &&
      (sample==1 || sample==2) && TimerTouch::inside(x,y))) {
    if (!timerTouch.active()) finishTouch(true);
    int16_t secondX=0,secondY=0;
    if(sample==2) {const TP_Point second=touch.getPoint(1);secondX=second.x;secondY=second.y;}
    performTimerAction(timerTouch.sample(sample,x,y,secondX,secondY,now));
    return;
  }
  if (sample != 1) {
    finishTouch(sample > 1); // multi-touch cancels the gesture
    if(sample>1)touchBlockedUntilRelease=true; // do not treat a remaining finger as a new tap
    return;
  }
  if (touchWasDown) {
    touchCandidateX = x;
    touchCandidateY = y;
    // Capture the gesture at press time; keep slider dragging in settings.
    if (touchGesture == TouchGesture::Slider) { if (soundMode) soundSlider(x); else updateSlider(x); }
    if (touchGesture == TouchGesture::Surface && popupVisible && !settingsMode &&
        millis() - lastPopupPaint >= 16) {
      const int16_t offset = constrain(x - touchStartX, -460, 460);
      if (abs(offset - popupOffset) > 3) { popupOffset = offset; dashboardDirty = true; lastPopupPaint = millis(); }
    }
    return;
  }
  if (touchStableCount == 0 || abs(x - touchCandidateX) > 30 ||
      abs(y - touchCandidateY) > 30) {
    touchCandidateX = x;
    touchCandidateY = y;
    touchStableCount = 1;
    return;
  }
  touchCandidateX = x;
  touchCandidateY = y;
  touchWasDown = true;
  touchStableCount = 2;
  touchStartX = x; touchStartY = y; touchStarted = millis();
  if (cookState == CookState::Ringing) {  // v2.6: any touch silences the kitchen timer
    touchGesture = TouchGesture::Block;
    cookStopRing();
    if (popupVisible) closePopup();
    soundPlay(SND_OFF, true);
    return;
  }
  if (settingsMode && popupVisible && popupAllowed()) {
    // Notification card over a full-screen page: a tap on it closes it and does
    // nothing else; taps elsewhere still reach the page.
    touchGesture = TouchGesture::Block;
    if (y < POPUP_Y + POPUP_H + 8) { closePopup(); return; }
  }
  if (soundMode) {
    if (soundSliderHit(x, y)) { touchGesture = TouchGesture::Slider; soundSlider(x); }
    else { touchGesture = TouchGesture::Block; soundTap(x, y); }
    return;  // the page plays its own feedback sounds
  }
  if (cookMode) { touchGesture = TouchGesture::Block; cookTap(x, y); return; }  // own feedback sounds
  // v2.5 UI sound: one soft click per press on pages that react to touch.
  if (!infoMode && !lyricArtMode && !gitMode && !calMode && !batteryMode) soundPlay(SND_CLICK);
  if (slideshowMode) {
    touchGesture = TouchGesture::Block;
    ssNext(true);  // tap: next picture
  } else if (infoMode || lyricArtMode || gitMode || calMode || batteryMode) {
    touchGesture = TouchGesture::Block;  // read-only pages
  } else if (deckMode) {
    // Fire on press (second stable sample), not on release: lowest latency.
    touchGesture = TouchGesture::Block;
    deckTap(x, y);
  } else if (tasksMode) {
    touchGesture = TouchGesture::Surface;  // tap/swipe decided on release (tasks_page.h)
  } else if (claudeMode) {
    touchGesture = TouchGesture::Block;
    claudeTap(x, y);
  } else if (nowPlayingMode) {
    touchGesture = TouchGesture::Block;
    nowPlayingTap(x, y);
  } else if (!settingsMode || wallpaperMode) {
    touchGesture = TouchGesture::Surface;
  } else if (x >= 28 && x <= 451 && y >= 96 && y <= 166) {
    touchGesture = TouchGesture::Slider;
    updateSlider(x);
  } else {
    touchGesture = TouchGesture::Block;
  }
}

bool readWarsawTime(tm &local) {
  const time_t now = time(nullptr);
  if (now < 1577836800) return false;
  return localtime_r(&now, &local) != nullptr;
}

void paintClock(const tm &local) {
  strftime(currentHour, sizeof(currentHour), "%H", &local);
  strftime(currentMinute, sizeof(currentMinute), "%M", &local);
  clockReady = true;
  if (!settingsMode && !keyboardMode) renderActivePage();
}

void beginWiFiAttempt(bool fallback) {
  wifiFallbackAttempt = fallback;
  WiFi.disconnect();
  // Optional fixed address for the primary network (define WIFI_STATIC_IP etc. in secrets.h);
  // the fallback network always uses DHCP.
#ifdef WIFI_STATIC_IP
  if (!fallback) WiFi.config(WIFI_STATIC_IP, WIFI_GATEWAY, WIFI_SUBNET, WIFI_DNS);
  else
#endif
  WiFi.config(IPAddress(0, 0, 0, 0), IPAddress(0, 0, 0, 0), IPAddress(0, 0, 0, 0));
  WiFi.begin(fallback ? WIFI_FALLBACK_SSID : WIFI_SSID,
             fallback ? WIFI_FALLBACK_PASSWORD : WIFI_PASSWORD);
  lastReconnectAttempt = millis();
  Serial.printf("WiFi agina baglaniliyor: %s\n",fallback ? WIFI_FALLBACK_SSID : WIFI_SSID);
}

void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  // This manager owns retries so automatic reconnect cannot race a fallback.
  WiFi.setAutoReconnect(false);
  WiFi.persistent(false);
  beginWiFiAttempt(false);
}

void maintainWiFi() {
  const bool connected = WiFi.status() == WL_CONNECTED;
  if (connected && !wifiWasConnected) {
    Serial.printf("WiFi baglandi: %s. IP: %s, RSSI: %d dBm\n",WiFi.SSID().c_str(),
                  WiFi.localIP().toString().c_str(), WiFi.RSSI());
  } else if (!connected && wifiWasConnected) {
    Serial.println("WiFi baglantisi kesildi");
    beginWiFiAttempt(false);
  }
  wifiWasConnected = connected;

  if (connected) {
    return;
  }
  if (millis() - lastReconnectAttempt >= 12000UL) {
    beginWiFiAttempt(!wifiFallbackAttempt);
  }
}
}  // namespace

void setup() {
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  bootButton.begin(digitalRead(BOOT_BUTTON_PIN) == LOW, millis());
  batteryBootGuard();  // v2.5: still-flat cell after a protective sleep -> sleep again
  if (dbgMagic == 0x5EEDBEEF) bootPrevStage = dbgStage;
  dbgMagic = 0x5EEDBEEF; dbgStage = 0;
  Serial.setRxBufferSize(8192);  // wallpaper uploads arrive in 2 KB acknowledged chunks
  Serial.begin(115200);
  usbKeyboard.begin();usbConsumer.begin();USB.begin();
  delay(250);
  Serial.println("\nJC4827W543 Warsaw Pixel Clock basliyor (v" FW_VERSION ")");
  Serial.printf("Chip: %s, Flash: %u bytes (%.2f MiB), PSRAM: %u bytes (%.2f MiB)\n",
                ESP.getChipModel(), ESP.getFlashChipSize(),
                ESP.getFlashChipSize() / (1024.0f * 1024.0f),
                ESP.getPsramSize(), ESP.getPsramSize() / (1024.0f * 1024.0f));

  const uint32_t freePsramBefore = ESP.getFreePsram();
  displayReady = gfx->begin();
  // NV3041A over QSPI: APB/2 = 40 MHz (the library default 32 MHz really runs at 26.7 MHz).
  // Measured 2026-11-19: full frame 20.3 ms -> 13.7 ms. Serial '%' toggles 40 / 26.7 MHz.
  if (displayReady) static_cast<Arduino_ESP32QSPI *>(bus)->setClock(qspiClockHz);
  if (!displayReady) {
    Serial.println("Ekran baslatilamadi");
    return;
  }
  Serial.printf("Canvas hazir: %dx%d, PSRAM kullanimi: %u bytes\n", gfx->width(),
                gfx->height(), freePsramBefore - ESP.getFreePsram());
  ledcSetup(BACKLIGHT_CHANNEL, BACKLIGHT_PWM_HZ, BACKLIGHT_PWM_BITS);
  ledcAttachPin(BACKLIGHT_PIN, BACKLIGHT_CHANNEL);
  applyBrightness();
  pinMode(TOUCH_INT_PIN, INPUT_PULLUP);
  pinMode(38, OUTPUT);
  digitalWrite(38, LOW);
  delay(200);
  digitalWrite(38, HIGH);
  delay(200);
  // TouchLib's GT911 implementation returns 0 after its software-reset path;
  // the controller is nevertheless initialized and ready to read points.
  touch.init();
  Wire.setClock(400000);
  Wire.setTimeOut(10);
  Wire.beginTransmission(touchAddress);
  touchReady = Wire.endTransmission() == 0;
  Serial.printf("Touch poll: %lu ms, I2C: 400 kHz, UI refresh cap: %lu ms\n",
                TOUCH_POLL_MS, SETTINGS_REFRESH_MS);
  Serial.printf("Touch GT911: %s (0x%02X)\n", touchReady ? "hazir" : "bulunamadi",
                touchAddress);
  beginWallpapers();  // before the first frame so the saved wallpaper shows at boot
  gfx->fillScreen(COLOR_BG);
  markDisplayDirty();
  renderDashboardFrame(0);
  lastDashboardPaint = millis();

  beginSound();
  beginCook();
  connectWiFi();
  configTzTime(WARSAW_TZ, NTP_1, NTP_2, NTP_3);
  beginDashboardUI();
  flushDisplay();
  Serial.printf("BOOT reset=%d prev_stage=%lu\n", int(esp_reset_reason()), (unsigned long)bootPrevStage);
  esp_task_wdt_init(15, true);  // reconfigures the IDF default (5 s, no panic)
  esp_task_wdt_add(nullptr);     // setup() and loop() share this task
}

void loop() {
  esp_task_wdt_reset();
  STAGE(1); maintainWiFi();
  STAGE(2); handleBootButton();
  STAGE(3); handleTouch();
  STAGE(4); updateDashboard();
  STAGE(5); nightLoop();
  STAGE(6); autoPageLoop();
  STAGE(7); handleSerialDiagnostics();
  STAGE(8); keyboardLoop();
  STAGE(40); otaLoop();
  STAGE(41); batteryLoop();
  STAGE(42); batteryWebLoop();
  STAGE(43); cookLoop();
  STAGE(10 + currentPageIndex());  // 10.. = page render/flush

  // v2.4: the tab bar on the keyboard/wallpaper pages shows the clock and bridge link,
  // so redraw them when the minute or the link changes.
  {
    static uint32_t barKey = 0;
    const uint32_t key = (uint32_t(time(nullptr) / 60) * 2 + dashboard.online) * 128 + battery.pct + battery.charging * 101;
    if ((keyboardMode || wallpaperMode || soundMode || cookMode) && key != barKey) {
      barKey = key;
      if (keyboardMode) keyboardDirty = true; else if (wallpaperMode) wallpaperDirty = true; else if (cookMode) cookDirty = true; else soundDirty = true;
    }
  }
  if(keyboardMode) {
    if(keyboardDirty)renderKeyboardPage();
    flushDisplay();delay(1);return;
  }

  if (wallpaperMode) {
    if (wallpaperDirty) renderWallpaperPage();
    flushDisplay();
    delay(1);
    return;
  }

  if (slideshowMode) {
    slideshowLoop();
    flushDisplay();
    delay(1);
    return;
  }

  if (lyricArtMode) {
    if (!lyricArtLoop()) delay(1);  // frames go straight to the panel (strip renderer)
    return;
  }

  if (nowPlayingMode) {
    nowPlayingLoop();
    flushDisplay();
    delay(1);
    return;
  }

  if (tasksMode) {
    tasksLoop();
    flushDisplay();
    delay(1);
    return;
  }

  if (claudeMode) {
    claudeLoop();
    flushDisplay();
    delay(1);
    return;
  }

  if (gitMode || calMode) {
    if (gitMode) gitLoop(); else calLoop();
    flushDisplay();
    delay(1);
    return;
  }

  if (batteryMode) {
    static uint32_t lastBatteryPaint = 0;
    if (batteryPageDirty && millis() - lastBatteryPaint >= 1000) { lastBatteryPaint = millis(); renderBatteryPage(); }
    flushDisplay();
    delay(1);
    return;
  }

  if (cookMode) {
    static uint32_t lastCookPaint = 0;
    if (cookDirty && millis() - lastCookPaint >= 200) { lastCookPaint = millis(); renderCookPage(); }
    flushDisplay();
    delay(1);
    return;
  }

  if (soundMode) {
    static bool shownNight = false;
    if (nightNow() != shownNight) { shownNight = nightNow(); soundDirty = true; }
    if (soundDirty && millis() - lastSettingsPaint >= SETTINGS_REFRESH_MS) { lastSettingsPaint = millis(); renderSoundPage(); }
    flushDisplay();
    delay(1);
    return;
  }

  if (deckMode) {
    deckHoldLoop(touchWasDown);
    if (deckFlash >= 0 && static_cast<int32_t>(millis() - deckFlashUntil) >= 0) { deckFlash = -1; deckDirty = true; }
    static bool deckUsb = false;
    if (hidReady() != deckUsb) { deckUsb = hidReady(); deckDirty = true; }
    if (deckDirty) renderDeckPage();
    flushDisplay();
    delay(1);
    return;
  }

  if (infoMode) {
    // Redraw on new bridge data, and at least every 2 s for the header clock.
    static unsigned long lastInfoPaint = 0;
    if (infoNeedsPaint || millis() - lastInfoPaint >= 2000) { lastInfoPaint = millis(); renderInfoPage(); }
    flushDisplay();
    delay(1);
    return;
  }

  if (settingsMode) {
    static uint32_t batteryShown = 0;  // v2.5: battery line on the brightness page
    const uint32_t batteryKey = battery.mv / 10 + battery.charging * 100000u + battery.present * 200000u;
    if (currentPageIndex() == PG_BRIGHT && batteryKey != batteryShown && !brightnessDirty) { batteryShown = batteryKey; renderSettings(); }
    if (brightnessDirty && millis() - lastSettingsPaint >= SETTINGS_REFRESH_MS)
      renderBrightnessControls();
    flushDisplay();
    static unsigned long lastPerfReport = 0;
    if (millis() - lastPerfReport >= 10000) {
      lastPerfReport = millis();
      Serial.printf("UI max transfer: full=%lu us, slider=%lu us\n",
                    maxFullFlushUs, maxSettingsFlushUs);
    }
    delay(1);
    return;
  }

  const unsigned long now = millis();

  if (now - lastClockPaint >= 200UL) {
    lastClockPaint = now;
    tm warsawTime{};
    const bool valid = readWarsawTime(warsawTime);

    if (valid && warsawTime.tm_min != lastMinute) {
      lastMinute = warsawTime.tm_min;
      paintClock(warsawTime);
    } else if (!dashboardPage && termBlink() != clockBlinkShown) {
      dashboardDirty = true;  // terminal clock: blinking colon and cursor
    }

    if (valid != timeWasValid) {
      if (valid) {
        char serialTime[48];
        strftime(serialTime, sizeof(serialTime), "%Y-%m-%d %H:%M:%S %Z", &warsawTime);
        Serial.printf("NTP senkronize. Warsaw: %s\n", serialTime);
      } else {
        Serial.println("NTP zamani gecersiz");
        clockReady = false;
        renderActivePage();
      }
      timeWasValid = valid;
    }
  }

  if (dashboardDirty) renderActivePage();
  flushDisplay();
  delay(1);
}

