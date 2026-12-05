#pragma once
// SLIDESHOW page: a random SD wallpaper every 5 minutes (cross-fade), with the
// weekday in thin stencil capitals, the date and a 12-hour clock on top,
// styled after the reference Kaan sent (2026-11-19). Tap = next picture.
// Included from main.cpp after wallpaper.h and lyric_art_page.h. Keeps
// settingsMode set like the other full-screen pages so popups stay suppressed.
// The active wallpaper (wallpaperBg) and the picker are not changed.
#include "slideshow_font.h"

constexpr uint32_t SS_INTERVAL_MS = 5UL * 60UL * 1000UL;
constexpr uint16_t SS_FADE_MS = 900;

bool slideshowMode = false;
uint16_t *ssCur = nullptr, *ssPrev = nullptr;  // prepared (darkened) pictures, PSRAM
uint16_t ssIndex = 0;                          // 1-based SD index shown, 0 = built-in photo
bool ssLoaded = false;
uint32_t ssChangedAt = 0, ssFadeStart = 0;
int ssShownMinute = -1;
bool ssDirty = false;

// Soften the picture for white text: ~85% overall, darker band behind the text.
void ssPrepare(uint16_t *buf) {
  for (int16_t y = 0; y < SCREEN_H; ++y) {
    const float d = fabsf(y - 134.0f) / 100.0f;               // 0 at text centre, 1 at band edge
    const float band = d >= 1 ? 0 : 0.5f + 0.5f * cosf(d * 3.14159265f);
    const uint16_t k = uint16_t(210 - 95 * band);            // ~82% outside, ~45% behind the text            // 256 = unchanged
    uint16_t *p = buf + y * SCREEN_W;
    for (int16_t x = 0; x < SCREEN_W; ++x) {
      const uint16_t v = p[x];
      p[x] = ((((v >> 11) * k) >> 8) << 11) | (((((v >> 5) & 63) * k) >> 8) << 5) | (((v & 31) * k) >> 8);
    }
  }
}

bool ssAlloc() {
  if (!ssCur) ssCur = static_cast<uint16_t *>(heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM));
  if (!ssPrev) ssPrev = static_cast<uint16_t *>(heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM));
  return ssCur && ssPrev;
}

// Load a random SD picture (never the same one twice in a row) and start a fade.
void ssNext(bool fade) {
  if (!ssAlloc()) return;
  const uint16_t images = wallpaperCount - 1;
  if (ssLoaded) memcpy(ssPrev, ssCur, SCREEN_W * SCREEN_H * 2);
  bool ok = false;
  if (sdReady && images > 0) {
    for (uint8_t attempt = 0; attempt < 3 && !ok; ++attempt) {
      uint16_t pick = 1 + esp_random() % images;
      if (images > 1 && pick == ssIndex) pick = 1 + pick % images;
      ok = decodeWallpaper(wallpaperNames[pick - 1], ssCur);
      if (ok) ssIndex = pick;
      Serial.printf("SLIDESHOW %u/%u %s %s\n", pick, images, wallpaperNames[pick - 1], ok ? "OK" : wallpaperError);
    }
  }
  if (!ok) {
    if (ssLoaded && ssIndex == 0) { ssChangedAt = millis(); return; }  // built-in already shown
    memcpy(ssCur, PHOTO_BACKGROUND, SCREEN_W * SCREEN_H * 2);
    ssIndex = 0;
    Serial.println("SLIDESHOW built-in");
  }
  ssPrepare(ssCur);
  ssFadeStart = fade && ssLoaded ? (millis() | 1) : 0;
  ssLoaded = true;
  ssChangedAt = millis();
  ssDirty = true;
}

inline void ssBlendPixel(uint16_t *px, uint8_t a, uint16_t color) {
  const uint16_t p = *px, pr = p >> 11, pg = (p >> 5) & 63, pb = p & 31;
  const int cr = color >> 11, cg = (color >> 5) & 63, cb = color & 31;
  *px = ((pr + (((cr - pr) * a) >> 8)) << 11) | ((pg + (((cg - pg) * a) >> 8)) << 5) | (pb + (((cb - pb) * a) >> 8));
}

// Blend one 4-bit glyph at top-left (x, y).
void ssGlyph(uint32_t offset, uint8_t w, uint8_t h, int16_t x, int16_t y, uint16_t color, uint8_t strength) {
  uint16_t *frame = canvas->getFramebuffer();
  for (uint8_t gy = 0; gy < h; ++gy) {
    const int16_t sy = y + gy;
    if (sy < 0 || sy >= SCREEN_H) continue;
    for (uint8_t gx = 0; gx < w; ++gx) {
      const int16_t sx = x + gx;
      if (sx < 0 || sx >= SCREEN_W) continue;
      const uint32_t k = uint32_t(gy) * w + gx;
      const uint8_t byte = SS_FONT_BITMAP[offset + k / 2];
      const uint8_t a = ((k & 1 ? byte & 15 : byte >> 4) * 17 * strength) >> 8;
      if (a) ssBlendPixel(frame + sy * SCREEN_W + sx, a, color);
    }
  }
}

// Weekday in stencil capitals, centred, letter spacing shrinks to fit 440 px.
void ssDrawDay(const char *text, int16_t top) {
  uint16_t sum = 0; uint8_t n = 0;
  for (const char *p = text; *p; ++p, ++n) if (*p >= 'A' && *p <= 'Z') sum += SS_DAY_GLYPHS[*p - 'A'].advance;
  if (!n) return;
  const int16_t gap = n > 1 ? min<int16_t>(26, max<int16_t>(8, (400 - sum) / (n - 1))) : 0;
  int16_t pen = (SCREEN_W - (sum + gap * (n - 1))) / 2;
  for (uint8_t pass = 0; pass < 2; ++pass) {  // soft shadow, then white
    int16_t x = pen;
    for (const char *p = text; *p; ++p) {
      if (*p < 'A' || *p > 'Z') continue;
      const SsDayGlyph &g = SS_DAY_GLYPHS[*p - 'A'];
      if (g.w) ssGlyph(g.offset, g.w, g.h, x + g.x + (pass ? 0 : 2), top + g.x + (pass ? 0 : 2), pass ? COLOR_WHITE : 0x0000, pass ? 255 : 150);
      x += g.advance + gap;
    }
  }
}

const SsGlyph *ssSmall(char c) {
  for (const SsGlyph &g : SS_SMALL_GLYPHS) if (g.ch == c) return &g;
  return &SS_SMALL_GLYPHS[0];  // space
}

// Small caps line with +2 px tracking, centred on `cy` (cap centre).
void ssDrawSmall(const char *text, int16_t capTop) {
  constexpr int16_t TRACK = 2;
  int16_t w = 0;
  for (const char *p = text; *p; ++p) w += ssSmall(*p)->advance + TRACK;
  w -= TRACK;
  const int16_t base = capTop - ssSmall('H')->y;  // y offsets are relative to the ascent line
  for (uint8_t pass = 0; pass < 2; ++pass) {
    int16_t x = (SCREEN_W - w) / 2;
    for (const char *p = text; *p; ++p) {
      const SsGlyph *g = ssSmall(*p);
      if (g->w) ssGlyph(g->offset, g->w, g->h, x + g->x + (pass ? 0 : 1), base + g->y + (pass ? 0 : 1), pass ? COLOR_WHITE : 0x0000, pass ? 255 : 120);
      x += g->advance + TRACK;
    }
  }
}

void renderSlideshowPage() {
  if (!ssLoaded) ssNext(false);
  uint16_t *frame = canvas->getFramebuffer();
  if (!ssCur) {
    termClear();
    termText("no pictures on the sd card", 8, 40, 2, COLOR_MUTED);
  } else if (ssFadeStart) {
    const int32_t elapsed = int32_t(millis() - ssFadeStart);
    const uint32_t t = elapsed < 0 ? 0 : uint32_t(elapsed);  // start is millis()|1, may be 1 ms ahead
    const uint16_t a = t >= SS_FADE_MS ? 256 : uint16_t(t * 256 / SS_FADE_MS);
    static uint16_t fadeFrames = 0; ++fadeFrames;
    if (a >= 256) {
      ssFadeStart = 0; memcpy(frame, ssCur, SCREEN_W * SCREEN_H * 2);
      Serial.printf("SLIDESHOW fade %u frames %lu ms\n", fadeFrames, t); fadeFrames = 0;
    }
    else for (uint32_t i = 0; i < uint32_t(SCREEN_W) * SCREEN_H; ++i) {
      const uint16_t p = ssPrev[i], q = ssCur[i];
      const int pr = p >> 11, pg = (p >> 5) & 63, pb = p & 31;
      frame[i] = ((pr + (((int(q >> 11) - pr) * a) >> 8)) << 11) | ((pg + (((int((q >> 5) & 63) - pg) * a) >> 8)) << 5) |
                 (pb + (((int(q & 31) - pb) * a) >> 8));
    }
  } else {
    memcpy(frame, ssCur, SCREEN_W * SCREEN_H * 2);
  }

  static const char *const DAYS[] = {"SUNDAY", "MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY", "SATURDAY"};
  static const char *const MONTHS[] = {"JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE", "JULY",
                                       "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"};
  tm local{};
  const time_t now = time(nullptr);
  if (now >= 1577836800 && localtime_r(&now, &local)) {
    char line[40];
    ssDrawDay(DAYS[local.tm_wday], 92);
    snprintf(line, sizeof(line), "%d %s, %d.", local.tm_mday, MONTHS[local.tm_mon], local.tm_year + 1900);
    ssDrawSmall(line, 148);
    const int h12 = local.tm_hour % 12 ? local.tm_hour % 12 : 12;
    snprintf(line, sizeof(line), "- %d:%02d %s -", h12, local.tm_min, local.tm_hour < 12 ? "AM" : "PM");
    ssDrawSmall(line, 178);
    ssShownMinute = local.tm_min;
  } else {
    ssDrawSmall("WAITING FOR TIME", 160);
    ssShownMinute = -1;
  }
  termStatusBar(1, dashboard.online);
  ssDirty = false;
  markDisplayDirty();
}

void slideshowLoop() {
  if (!ssLoaded || millis() - ssChangedAt >= SS_INTERVAL_MS) ssNext(true);
  tm local{};
  const time_t now = time(nullptr);
  const int minute = now >= 1577836800 && localtime_r(&now, &local) ? local.tm_min : -1;
  if (ssDirty || ssFadeStart || minute != ssShownMinute) renderSlideshowPage();
}
