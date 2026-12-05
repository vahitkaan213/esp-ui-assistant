#pragma once
// ESP UI v2.1 "Arch terminal" theme. Hardcoded on purpose (Kaan 2026-11-22):
// no theme picker, every page is a black terminal with Arch blue accents and a
// tmux-style status bar. Included from main.cpp before wallpaper.h.

constexpr uint16_t TERM_BG = COLOR_BG;     // #080808
constexpr uint16_t TERM_BAR = 0x10A2;      // #101410 status bar
constexpr uint16_t TERM_ARCH = COLOR_LILAC;// #1793D1 Arch blue
constexpr uint16_t TERM_GREEN = 0x57CF;    // #50FA78 prompt / ok
constexpr uint16_t TERM_AMBER = 0xFD80;    // #FFB000 night clock / warnings
constexpr uint16_t TERM_RED = COLOR_PINK;  // #FF5555 errors / hot
constexpr uint16_t TERM_DIM = 0x31A6;      // #303430 borders, empty bars
constexpr int16_t TERM_BAR_H = 12;
constexpr int16_t TERM_BAR_Y = 0;  // v2.2 (Kaan 2026-11-23): tab bar on top of every page

// One plain terminal background for every page (replaces the photo wallpaper).
uint16_t *termBgPixels = nullptr;
const uint16_t *termBackground() {
  if (!termBgPixels) {
    termBgPixels = static_cast<uint16_t *>(heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM));
    if (termBgPixels) for (uint32_t i = 0; i < uint32_t(SCREEN_W) * SCREEN_H; ++i) termBgPixels[i] = TERM_BG;
  }
  return termBgPixels;
}
void termClear() {
  if (const uint16_t *bg = termBackground()) memcpy(canvas->getFramebuffer(), bg, SCREEN_W * SCREEN_H * 2);
  else gfx->fillScreen(TERM_BG);
}

int16_t termText(const char *text, int16_t x, int16_t y, uint8_t scale, uint16_t color) {
  gfx->setTextSize(scale); gfx->setTextColor(color); gfx->setCursor(x, y); gfx->print(text);
  return x + int16_t(strlen(text)) * 6 * scale;
}

// Arch's default bash prompt (v2.2: no longer drawn on pages, Kaan 2026-11-23): "[kaan@archlinux ~]$ <cmd>". Returns the x after the text.
int16_t termPrompt(int16_t x, int16_t y, const char *cmd, uint8_t scale = 1, const char *dir = "~") {
  x = termText("[", x, y, scale, COLOR_WHITE);
  x = termText("kaan@archlinux", x, y, scale, TERM_GREEN);
  x = termText(" ", x, y, scale, COLOR_WHITE);
  x = termText(dir, x, y, scale, TERM_ARCH);
  x = termText("]$ ", x, y, scale, COLOR_WHITE);
  return termText(cmd, x, y, scale, COLOR_WHITE);
}

bool termBlink() { return (millis() / 530) & 1; }
void termCursor(int16_t x, int16_t y, uint8_t scale) {
  if (!termBlink()) gfx->fillRect(x, y, 5 * scale, 8 * scale, COLOR_WHITE);
}

// Box with the title cut into its top border, like btop/htop panels.
void termBox(int16_t x, int16_t y, int16_t w, int16_t h, const char *title, uint16_t edge = TERM_DIM,
             uint16_t titleColor = TERM_ARCH) {
  gfx->drawRect(x, y, w, h, edge);
  if (title && title[0]) {
    const int16_t tw = int16_t(strlen(title)) * 6;
    gfx->fillRect(x + 8, y - 3, tw + 6, 8, TERM_BG);
    termText(title, x + 11, y - 3, 1, titleColor);
  }
}

// Text progress bar "[#####.....]" drawn as cells; value 0..1000.
void termBar(int16_t x, int16_t y, int16_t cells, uint16_t value, uint8_t scale, uint16_t color) {
  x = termText("[", x, y, scale, COLOR_WHITE);
  const int16_t filled = int16_t(uint32_t(min<uint16_t>(value, 1000)) * cells / 1000);
  for (int16_t i = 0; i < cells; ++i) x = termText(i < filled ? "#" : ".", x, y, scale, i < filled ? color : TERM_DIM);
  termText("]", x, y, scale, COLOR_WHITE);
}

// tmux status bar. Names match PAGE_NAMES order (short forms).
const char *const TERM_WINDOWS[] = {"clk", "img", "dash", "np", "lyr", "cc", "deck", "top", "bri", "wal", "kbd", "todo", "git", "cal", "snd", "bat", "cook"};
// v2.4.2 (Kaan 2026-11-23: "acilis siralamasi bozuldu"): the bar lists the windows in
// BOOT order and numbers them by BOOT position, so each press moves the highlight one
// step to the right. Values are page ids (main.cpp PG_*); main.cpp uses this very
// table as BOOT_ORDER, so the bar and the button can never disagree again.
constexpr uint8_t TERM_ORDER[] = {0 /*clk*/, 1 /*img*/, 2 /*dash*/, 11 /*todo*/, 13 /*cal*/, 16 /*cook*/, 3 /*np*/, 4 /*lyr*/,
                                  5 /*cc*/, 12 /*git*/, 6 /*deck*/, 7 /*top*/, 8 /*bri*/, 14 /*snd*/, 15 /*bat*/, 9 /*wal*/, 10 /*kbd*/};
int16_t termBatteryCell(int16_t right);  // battery.h (v2.5)
bool bridgeOnline();  // defined in main.cpp after dashboard_ui.h (pages included earlier use it)
void termStatusBar(uint8_t active, bool online) {
  gfx->fillRect(0, TERM_BAR_Y, SCREEN_W, TERM_BAR_H, TERM_BAR);
  int16_t x = 4;  // v2.2: no "[arch]" label
  char cell[12];
  // v2.4: 14 windows no longer fit as "N:name"; only the active window keeps its number.
  for (uint8_t pos = 0; pos < sizeof(TERM_ORDER); ++pos) {
    const uint8_t i = TERM_ORDER[pos];
    if (i == active) snprintf(cell, sizeof(cell), "%u:%s", pos, TERM_WINDOWS[i]);
    else strlcpy(cell, TERM_WINDOWS[i], sizeof(cell));
    const int16_t w = int16_t(strlen(cell)) * 6;
    if (i == active) gfx->fillRect(x - 2, TERM_BAR_Y, w + 3, TERM_BAR_H, TERM_ARCH);
    termText(cell, x, TERM_BAR_Y + 2, 1, i == active ? TERM_BG : COLOR_MUTED);
    x += w + 3;  // v2.6: 3 px gaps so 17 windows + battery fit
  }
  char right[16] = "--:--";
  tm local{};
  const time_t now = time(nullptr);
  if (now >= 1577836800 && localtime_r(&now, &local)) strftime(right, sizeof(right), "%H:%M", &local);
  const int16_t rx = SCREEN_W - 2 - 5 * 6;
  termText(right, rx, TERM_BAR_Y + 2, 1, COLOR_WHITE);
  // Bridge link: green dot online, red x offline (stale data is never shown as fresh).
  if (online) gfx->fillRect(rx - 9, TERM_BAR_Y + 4, 4, 4, TERM_GREEN);
  else termText("x", rx - 10, TERM_BAR_Y + 2, 1, TERM_RED);
  termBatteryCell(rx - 14);  // v2.5: battery left of the link dot
}
