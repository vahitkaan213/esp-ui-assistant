#pragma once
// LYRIC ART page: full-screen kinetic typography for the current song's synced
// lyrics. Every word is rendered once into an anti-aliased alpha mask (Noto Sans
// Black atlas, include/lyric_font.h); each frame the masks are moved,
// scaled and faded with an affine sampler and blended onto an accent gradient.
// Each line gets one of six entry/exit styles: drop from the top, rise from the
// bottom, sweep from the left, zoom, scatter, slide from the right. Text always
// stays horizontal (Kaan 2026-11-19: no rotated/vertical words).
// Included from main.cpp after now_playing_page.h (shares its parsed lyrics).
#include "lyric_font.h"

bool lyricArtMode = false;
bool laDemo = false;  // serial 'Z': cycle built-in lines through all six styles
uint16_t laDemoMs = 2600;  // serial 'z': fast demo (800 ms per line, like a fast song)
const char *const LA_DEMO[] = {"Lights go down", "Falling from the sky tonight", "Sweeping in from the left",
                               "Bigger than the night", "Scattered all around me", "Sliding in from the right"};

// ---------- word masks and line layout ----------
constexpr uint8_t LA_MAX_WORDS = 18;
constexpr size_t LA_ARENA = 112 * 1024;  // mask pixels per line slot (PSRAM)
struct LaWord { uint8_t *mask; uint16_t w; float hx, hy; bool key; uint16_t span[LYRIC_FONT_HEIGHT][2]; };  // span: first/last non-zero column per mask row (first > last = empty)
struct LaLine {
  LaWord words[LA_MAX_WORDS];
  uint8_t count = 0;
  float scale = 1;     // layout scale applied to the native 64 px masks
  uint8_t style = 0;
  uint32_t start = 0;  // millis() when the entry began
  uint32_t exitStart = 0;
  uint16_t exitMs = 420;  // exit duration, fitted to the time until the next lyric line
  float speed = 1;        // entry time scale (>1 = faster), fitted the same way
  int16_t index = -2;  // lyrics line index it shows (-1 intro)
  bool dots = false;   // empty lyric line: three bouncing dots
  uint8_t *arena = nullptr;
};
LaLine laSlots[2];
uint8_t laCurrent = 0;  // slot of the line being shown; the other one exits

// ---------- text: ASCII from the built-in atlas, other code points from the song's glyph pack ----------
// Lyrics are UTF-8; Japanese (and other wide scripts) come with a per-song glyph pack
// rendered by the bridge (Kaan 2026-11-19: Japanese songs showed only '. . .').
uint32_t laNextCp(const char *&p, const char *end) {
  const uint8_t c = uint8_t(*p++);
  if (c < 0x80) return c;
  const int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
  if (extra < 0 || p + extra > end) return '?';
  uint32_t cp = c & (0x3F >> extra);
  for (int k = 0; k < extra; ++k) {
    if ((uint8_t(*p) & 0xC0) != 0x80) return '?';
    cp = (cp << 6) | (uint8_t(*p++) & 0x3F);
  }
  return cp;
}

const LyricGlyph &laAscii(uint32_t cp) { return LYRIC_FONT_GLYPHS[(cp >= 32 && cp <= 126 ? cp : '?') - 32]; }

uint16_t laMeasure(const char *text, size_t n) {
  uint16_t w = 0;
  for (const char *p = text, *end = text + n; p < end;) {
    const uint32_t cp = laNextCp(p, end);
    const NpGlyph *g = cp >= 0x80 ? npFindGlyph(cp) : nullptr;
    w += g ? g->advance : laAscii(cp).advance;
  }
  return w;
}

// Rasterise text[0..n) into an 8-bit alpha mask w x LYRIC_FONT_HEIGHT.
void laRender(uint8_t *mask, uint16_t w, const char *text, size_t n) {
  memset(mask, 0, size_t(w) * LYRIC_FONT_HEIGHT);
  int16_t pen = 0;
  auto plot = [&](int16_t mx, int16_t my, uint8_t a) {
    if (mx < 0 || mx >= w || my < 0 || my >= LYRIC_FONT_HEIGHT) return;
    uint8_t &dst = mask[my * w + mx];
    if (a > dst) dst = a;
  };
  for (const char *p = text, *end = text + n; p < end;) {
    const uint32_t cp = laNextCp(p, end);
    if (const NpGlyph *g = cp >= 0x80 ? npFindGlyph(cp) : nullptr) {
      const uint8_t *bits = npGlyphBits + g->offset;
      for (uint8_t y = 0; y < g->h; ++y)
        for (uint8_t x = 0; x < g->w; ++x) {
          const uint32_t k = uint32_t(y) * g->w + x;
          plot(pen + g->x + x, g->y0 + y, (k & 1 ? bits[k / 2] & 15 : bits[k / 2] >> 4) * 17);
        }
      pen += g->advance;
      continue;
    }
    const LyricGlyph &g = laAscii(cp);
    for (uint8_t y = 0; y < g.h; ++y)
      for (uint8_t x = 0; x < g.w; ++x) {
        const uint32_t k = uint32_t(y) * g.w + x;
        const uint8_t byte = LYRIC_FONT_BITMAP[g.offset + k / 2];
        plot(pen + g.x + x, g.y + y, (k & 1 ? byte & 15 : byte >> 4) * 17);
      }
    pen += g.advance;
  }
}

// Japanese has no spaces: wide runs are cut into chunks of up to 4 characters (each one an
// animated "word", joined without a gap). Characters that may not start a line stay with
// the chunk before them.
bool laNoLineStart(uint32_t cp) {
  static const uint16_t list[] = {0x3001, 0x3002, 0xFF0C, 0xFF0E, 0xFF01, 0xFF1F, 0x300D, 0x300F, 0xFF09, 0x30FC, 0x301C,
                                  0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x308E,
                                  0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0x30EE, 0x30F5, 0x30F6};
  for (uint16_t c : list) if (c == cp) return true;
  return false;
}

uint32_t laHash(const char *s) { uint32_t h = 2166136261u; while (*s) h = (h ^ uint8_t(*s++)) * 16777619u; return h; }

// Lay the text out centred at (0,0) in rows no wider than maxW (screen px),
// picking the largest scale that fits maxH; render one mask per word.
void laBuild(LaLine &line, const char *text, int16_t index, uint8_t style) {
  if (!line.arena) line.arena = static_cast<uint8_t *>(heap_caps_malloc(LA_ARENA, MALLOC_CAP_SPIRAM));
  line.count = 0; line.index = index; line.style = style; line.start = millis() | 1; line.exitStart = 0;
  if (!line.arena) return;
  // Split into words (spaces) and chunks of wide characters (see laNoLineStart).
  const char *starts[LA_MAX_WORDS]; uint8_t lens[LA_MAX_WORDS]; uint16_t widths[LA_MAX_WORDS];
  bool glue[LA_MAX_WORDS];  // joined to the previous token without a space
  uint8_t n = 0;
  const char *end = text + strlen(text);
  bool spaced = true, prevWide = false;
  for (const char *p = text; *p && n < LA_MAX_WORDS;) {
    if (*p == ' ') { ++p; spaced = true; continue; }
    const char *s = p;
    const bool wide = uint8_t(*p) >= 0x80;
    if (wide) {
      uint8_t chars = 0;
      while (p < end && uint8_t(*p) >= 0x80) {
        const char *q = p; const uint32_t cp = laNextCp(q, end);
        if (chars >= 4 && !laNoLineStart(cp)) break;
        p = q; ++chars;
      }
    } else {
      while (*p && *p != ' ' && uint8_t(*p) < 0x80) ++p;
    }
    starts[n] = s; lens[n] = min<size_t>(p - s, 40); widths[n] = max<uint16_t>(1, laMeasure(s, lens[n]));
    glue[n] = n > 0 && !spaced && (wide || prevWide);
    prevWide = wide; spaced = false; ++n;
  }
  if (!n) return;
  const float maxW = 452, maxH = 236;
  const float space = LYRIC_FONT_GLYPHS[0].advance, rowH = LYRIC_FONT_HEIGHT * 0.86f;
  uint8_t rowOf[LA_MAX_WORDS]; float rowW[LA_MAX_WORDS]; uint8_t rows = 1;
  float scale = 1.7f;
  for (; scale > 0.42f; scale -= 0.05f) {  // greedy wrap at this scale
    rows = 1; float x = 0; bool fits = true;
    for (uint8_t i = 0; i < n; ++i) {
      const float w = widths[i] * scale, gap = x > 0 && !glue[i] ? space * scale : 0;
      if (x > 0 && x + gap + w > maxW) { rowW[rows - 1] = x; ++rows; x = 0; }
      if (w > maxW) fits = false;
      x += (x > 0 && !glue[i] ? space * scale : 0) + w; rowOf[i] = rows - 1;
    }
    rowW[rows - 1] = x;
    if (fits && rows * rowH * scale <= maxH && rows <= 4) break;
  }
  line.scale = scale;
  // Key word (longest) gets the accent colour.
  uint8_t key = 0; for (uint8_t i = 1; i < n; ++i) if (widths[i] > widths[key]) key = i;
  size_t used = 0; float x = 0; uint8_t row = 0;
  const float top = -rows * rowH * scale / 2 + rowH * scale / 2;
  for (uint8_t i = 0; i < n; ++i) {
    if (rowOf[i] != row) { row = rowOf[i]; x = 0; }
    if (x > 0 && !glue[i]) x += space * scale;
    const size_t bytes = size_t(widths[i]) * LYRIC_FONT_HEIGHT;
    if (used + bytes > LA_ARENA) break;
    LaWord &w = line.words[line.count++];
    w.mask = line.arena + used; used += bytes; w.w = widths[i]; w.key = i == key && n > 1;
    laRender(w.mask, w.w, starts[i], lens[i]);
    for (int16_t row = 0; row < LYRIC_FONT_HEIGHT; ++row) {
      const uint8_t *m = w.mask + row * w.w;
      int16_t a = 0, b = int16_t(w.w) - 1;
      while (a <= b && !m[a]) ++a;
      while (b >= a && !m[b]) --b;
      w.span[row][0] = a > b ? 1 : a; w.span[row][1] = a > b ? 0 : b;
    }
    const float left = -rowW[row] / 2 + x;
    w.hx = left + widths[i] * scale / 2; w.hy = top + row * rowH * scale;
    x += widths[i] * scale;
  }
}

#pragma GCC push_options
#pragma GCC optimize("O3")  // hot pixel loops; the Arduino default is -Os (measured 2026-11-19)

// RGB565 blend with one multiply: spread to 0000 0ggg ggg0 0000 rrrr r000 000b bbbb, a = 0..32.
static inline uint16_t laBlend(uint16_t bgPixel, uint32_t fgSpread, uint32_t a) {
  const uint32_t bg = (bgPixel | (uint32_t(bgPixel) << 16)) & 0x07E0F81Fu;
  const uint32_t res = (bg + (((fgSpread - bg) * a) >> 5)) & 0x07E0F81Fu;
  return uint16_t(res | (res >> 16));
}
// Strips are rendered directly in the panel's byte order (big-endian RGB565), so no
// separate swap pass is needed before DMA; only partially covered pixels convert.
static inline uint16_t laBE(uint16_t c) { return uint16_t((c >> 8) | (c << 8)); }
void laSwap(uint16_t *buf, uint32_t n);

// ---------- affine sampler ----------
// Target: rows [laY0, laY1) stored at laDst (480 px per row). Full frame by default;
// the strip renderer points it at a 17-row internal-RAM strip.
uint16_t *laDst = nullptr;
int16_t laY0 = 0, laY1 = SCREEN_H;
uint32_t laProf[6];    // profiling, accumulated us: logic, fill, ops, swap, wait, overlay
uint32_t laPixels = 0;  // mask pixels visited

// Draw `mask` (w x 64) centred at (cx,cy), rotated `angle` rad, scaled, faded.
void laDrawMask(const uint8_t *mask, uint16_t w, float cx, float cy, float angle, float scale, uint8_t alpha, uint16_t color,
                const uint16_t (*span)[2] = nullptr) {
  if (alpha < 4 || scale < 0.02f) return;
  const int16_t h = LYRIC_FONT_HEIGHT;
  const float c = cosf(angle), s = sinf(angle);
  const float ex = (fabsf(c) * w + fabsf(s) * h) * scale / 2 + 1, ey = (fabsf(s) * w + fabsf(c) * h) * scale / 2 + 1;
  const int16_t x0 = max(0, int(cx - ex)), x1 = min(SCREEN_W - 1, int(cx + ex));
  const int16_t y0 = max(max(int(laY0), int(TERM_BAR_H)), int(cy - ey)), y1 = min(laY1 - 1, int(cy + ey));  // never over the tab bar
  if (x0 > x1 || y0 > y1) return;
  // Inverse map in 16.16 fixed point: u = ( c*dx + s*dy)/scale + w/2, v = (-s*dx + c*dy)/scale + h/2.
  const int32_t du = int32_t(c / scale * 65536), dv = int32_t(-s / scale * 65536);
  const uint16_t colorBE = laBE(color);
  const uint32_t fg = (color | (uint32_t(color) << 16)) & 0x07E0F81Fu;
  uint16_t *frame = (laDst ? laDst : canvas->getFramebuffer()) - int32_t(laY0) * SCREEN_W;
  if (angle == 0) {  // upright fast path (all styles): one mask row per screen row, no per-pixel bounds test
    const int32_t step = int32_t(65536 / scale);
    const float left = cx - w * scale / 2, topY = cy - h * scale / 2;
    const int16_t xa = max(0, int(ceilf(left))), xb = min(SCREEN_W - 1, int(ceilf(left + w * scale)) - 1);
    if (xa > xb) return;
    const int32_t u0 = int32_t((xa - left) / scale * 65536);
    for (int16_t y = max(int(y0), int(ceilf(topY))); y <= y1; ++y) {
      const int32_t iv = int32_t((y - topY) / scale);
      if (iv >= h) break;
      const uint8_t *row = mask + iv * w;
      int16_t xs = xa, xe = min<int32_t>(xb, xa + ((int32_t(w) << 16) - 1 - u0) / step);  // last x inside the mask
      int32_t u = u0;
      if (span) {  // only the columns that hold ink in this mask row
        const int32_t s0 = span[iv][0], s1 = span[iv][1];
        if (s0 > s1) continue;
        if ((s0 << 16) > u0) { const int16_t d = int16_t(((s0 << 16) - u0 + step - 1) / step); xs = xa + d; u = u0 + d * step; }
        xe = min<int32_t>(xe, xa + (((s1 + 1) << 16) - 1 - u0) / step);
      }
      if (xs > xe) continue;
      laPixels += xe - xs + 1;
      uint16_t *px = frame + y * SCREEN_W + xs;
      for (int16_t x = xs; x <= xe; ++x, ++px, u += step) {
        const uint32_t m = row[u >> 16];
        if (!m) continue;
        const uint32_t a = (m * alpha + 1024) >> 11;  // 0..32
        if (a) *px = a >= 32 ? colorBE : laBE(laBlend(laBE(*px), fg, a));
      }
    }
    return;
  }
  for (int16_t y = y0; y <= y1; ++y) {
    const float dx = x0 - cx, dy = y - cy;
    int32_t u = int32_t(((c * dx + s * dy) / scale + w / 2.0f) * 65536);
    int32_t v = int32_t(((-s * dx + c * dy) / scale + h / 2.0f) * 65536);
    uint16_t *px = frame + y * SCREEN_W + x0;
    for (int16_t x = x0; x <= x1; ++x, ++px, u += du, v += dv) {
      const int32_t iu = u >> 16, iv = v >> 16;
      if (uint32_t(iu) >= w || uint32_t(iv) >= uint32_t(h)) continue;
      const uint32_t a = (mask[iv * w + iu] * alpha + 1024) >> 11;
      if (a) *px = a >= 32 ? colorBE : laBE(laBlend(laBE(*px), fg, a));
    }
  }
}

#pragma GCC pop_options

// ---------- easing and styles ----------
float laClamp(float t) { return t < 0 ? 0 : t > 1 ? 1 : t; }
float laOutCubic(float t) { t = laClamp(t); return 1 - (1 - t) * (1 - t) * (1 - t); }
float laInCubic(float t) { t = laClamp(t); return t * t * t; }
float laInOut(float t) { t = laClamp(t); return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2; }
float laOutBack(float t) { t = laClamp(t); const float k = 1.70158f; return 1 + (k + 1) * powf(t - 1, 3) + k * powf(t - 1, 2); }
constexpr float LA_PI = 3.14159265f;

struct LaXf { float dx = 0, dy = 0, angle = 0, scale = 1, alpha = 1; };

// Group (whole line) and word transforms for entry progress `ms` since start.
void laEntry(const LaLine &L, uint8_t i, float ms, LaXf &g, LaXf &w) {
  const uint32_t seed = (i + 1) * 2654435761u + uint32_t(L.index + 2) * 40503u;
  const float stagger = i * 70.0f;
  switch (L.style) {
    case 0: {  // DROP: words fall from above with a bounce
      const float t = (ms - stagger) / 650;
      w.dy = -230 * (1 - laOutBack(t));
      w.alpha = laClamp(t * 3); break;
    }
    case 1: {  // RISE: words rise from below
      const float t = (ms - stagger) / 600;
      w.dy = 200 * (1 - laOutCubic(t)); w.scale = 0.7f + 0.3f * laOutCubic(t); w.alpha = laClamp(t * 2.5f); break;
    }
    case 2: {  // SWEEP: words slide in from the left one after another, slight stretch settles
      const float t = (ms - stagger) / 600;
      w.dx = -420 * (1 - laOutCubic(t)); w.scale = 1 + 0.12f * (1 - laOutCubic(t)); w.alpha = laClamp(t * 2.5f); break;
    }
    case 3: {  // ZOOM: from huge and transparent to place
      const float t = ms / 650;
      g.scale = 1 + 2.2f * (1 - laOutCubic(t)); g.alpha = laClamp(t * 1.6f); break;
    }
    case 4: {  // SCATTER: each word flies in from a random direction
      const float t = (ms - i * 45.0f) / 750, a = (seed % 628) / 100.0f;
      w.dx = cosf(a) * 380 * (1 - laOutCubic(t)); w.dy = sinf(a) * 260 * (1 - laOutCubic(t));
      w.alpha = laClamp(t * 2); break;
    }
    default: {  // SLIDE: words come in from the right, word by word, with a small overshoot
      const float t = (ms - stagger) / 550;
      w.dx = 300 * (1 - laOutBack(t)); w.alpha = laClamp(t * 3); break;
    }
  }
}

// Extra transform for the exit progress e (0..1) of the previous line.
void laExit(const LaLine &L, uint8_t i, float e, LaXf &g, LaXf &w) {
  const float k = laInCubic(e);
  switch (L.style) {
    case 0: w.dy += 300 * k; break;                                                  // fall away
    case 1: w.dy -= 240 * k; break;                                                  // keep rising
    case 2: w.dx += (420 + i * 40) * k; break;                                       // sweep on to the right
    case 3: g.scale *= 1 - 0.75f * k; break;                                         // shrink away
    case 4: w.dx += (int(i % 3) - 1) * 300 * k; w.dy += (i & 1 ? 200 : -200) * k; break;  // explode
    default: g.dx -= 320 * k; break;                                                 // slide off left
  }
  g.alpha *= 1 - laClamp(e * 1.3f);
}

// ---------- page ----------
uint16_t laGradient[SCREEN_H];
uint32_t laGradientKey = UINT32_MAX;

// One frame's word draws, computed once and replayed for every strip.
struct LaOp { const uint8_t *mask; uint16_t w; float cx, cy, angle, scale; uint8_t alpha; uint16_t color; const uint16_t (*span)[2]; };
LaOp laOps[LA_MAX_WORDS * 4];
uint8_t laOpCount = 0;
void laAddOp(const uint8_t *mask, uint16_t w, float cx, float cy, float angle, float scale, uint8_t alpha, uint16_t color, const uint16_t (*span)[2]) {
  if (alpha < 4 || scale < 0.02f || laOpCount >= sizeof(laOps) / sizeof(laOps[0])) return;
  laOps[laOpCount++] = {mask, w, cx, cy, angle, scale, alpha, color, span};
}

// ---------- background and strip renderer ----------
// The frame is never built in PSRAM: 16 strips of 17 rows are rendered in internal
// RAM (5x faster than PSRAM) and sent with DMA; strip k+1 is rendered while strip k is
// on the wire, so drawing hides behind the transfer (Kaan 2026-11-19: aim for 60 fps).
constexpr int16_t LA_STRIP_H = 17;                       // 480*17*2 = 16320 B per transfer
constexpr int16_t LA_TOP_ROWS = 30, LA_FOOT_Y = SCREEN_H - 16;  // overlay rows (text)
uint16_t *laStrip[3] = {nullptr, nullptr, nullptr};
bool laMirror = false;       // serial '%m': also copy strips into the canvas for 'S' captures
uint32_t laOverlayKey = 0;   // overlay rows in the canvas are redrawn only when this changes
struct LaDot { int16_t x, y; uint8_t r; uint16_t color; };
LaDot laDots[22];

void laBackground(uint16_t accent, uint32_t now) {
  if (laGradientKey != accent) {
    for (int16_t y = 0; y < SCREEN_H; ++y) laGradient[y] = npScale(accent, uint16_t(70 - 58 * y / SCREEN_H));
    laGradientKey = accent;
    laOverlayKey = 0;
  }
  for (uint8_t i = 0; i < 22; ++i) {  // slow drifting dots
    const uint32_t seed = i * 2654435761u;
    LaDot &d = laDots[i];
    d.x = (seed % SCREEN_W + int16_t(sinf(now / 2300.0f + i) * 18)) % SCREEN_W;
    d.y = SCREEN_H - int16_t((now / (25 + i % 7) + (seed >> 8)) % (SCREEN_H + 20)) + 10;
    d.r = 1 + i % 3;
    d.color = npScale(accent, 70 + (i % 4) * 25);
  }
}

// Top hint and footer use the normal GFX text code, drawn into the canvas rows only
// when their content changes; strips copy those rows instead of the plain gradient.
void laOverlay(bool media, uint16_t accent) {
  char footer[96] = "";
  int32_t progress = -1;
  bool noLyrics = false;
  if (media) {
    if (dashboard.mediaArtist[0]) snprintf(footer, sizeof(footer), "%s  -  %s", dashboard.mediaTitle, dashboard.mediaArtist);
    else strlcpy(footer, dashboard.mediaTitle, sizeof(footer));
    footer[72] = 0;
    if (dashboard.mediaLengthMs) progress = int32_t(nowPlayingPosition()) * SCREEN_W / int32_t(dashboard.mediaLengthMs);
    noLyrics = (!dashboard.mediaLyrics[0] || npLyricsKind == 'N') && !laDemo;  // 'N': only a title glyph pack
  }
  // v2.4: the tab bar (with its clock and link dot) lives in the top overlay rows.
  const time_t nowT = time(nullptr);
  const uint32_t barKey = uint32_t(nowT / 60) * 2 + dashboard.online;
  const uint32_t key = (laHash(footer) ^ uint32_t(progress + 7) * 2654435761u ^ (uint32_t(accent) << 3) ^ noLyrics ^ barKey * 40503u) | 1;
  if (key == laOverlayKey && !laMirror) return;
  laOverlayKey = key;
  uint16_t *fb = canvas->getFramebuffer();
  for (int16_t y = 0; y < SCREEN_H; ++y) {
    if (y == LA_TOP_ROWS) y = LA_FOOT_Y;
    uint32_t *row = reinterpret_cast<uint32_t *>(fb + y * SCREEN_W);
    const uint32_t c = laGradient[y] * 0x00010001u;
    for (int16_t x = 0; x < SCREEN_W / 2; ++x) row[x] = c;
  }
  if (media) {
    uiText(footer, 10, SCREEN_H - 14, 1, npScale(accent, 200));
    if (progress >= 0) gfx->fillRect(0, SCREEN_H - 3, progress, 3, accent);
    if (noLyrics) centerText("NO LYRICS", SCREEN_W / 2, 18, 1, npScale(accent, 200));
  }
  termStatusBar(4, dashboard.online);
  laSwap(fb, LA_TOP_ROWS * SCREEN_W);  // kept in panel byte order; strips copy them as-is
  laSwap(fb + LA_FOOT_Y * SCREEN_W, (SCREEN_H - LA_FOOT_Y) * SCREEN_W);
}

#pragma GCC push_options
#pragma GCC optimize("O3")
// Background rows + dots for rows [y0, y1) into `buf`.
void laFillRows(uint16_t *buf, int16_t y0, int16_t y1) {
  const uint16_t *fb = canvas->getFramebuffer();
  for (int16_t y = y0; y < y1; ++y) {
    uint16_t *row = buf + (y - y0) * SCREEN_W;
    if (y < LA_TOP_ROWS || y >= LA_FOOT_Y) { memcpy(row, fb + y * SCREEN_W, SCREEN_W * 2); continue; }
    uint32_t *r32 = reinterpret_cast<uint32_t *>(row);
    const uint32_t c = laBE(laGradient[y]) * 0x00010001u;
    for (int16_t x = 0; x < SCREEN_W / 2; ++x) r32[x] = c;
  }
  for (const LaDot &d : laDots) {
    if (d.y + d.r < y0 || d.y - d.r >= y1 || d.y - d.r < TERM_BAR_H) continue;  // keep off the tab bar
    const uint16_t color = laBE(d.color);
    for (int16_t dy = -d.r; dy <= d.r; ++dy) {
      const int16_t y = d.y + dy;
      if (y < y0 || y >= y1) continue;
      const int16_t half = int16_t(sqrtf(float(d.r * d.r - dy * dy)) + 0.5f);
      for (int16_t x = max(0, d.x - half); x <= min(SCREEN_W - 1, d.x + half); ++x) buf[(y - y0) * SCREEN_W + x] = color;
    }
  }
}

// Little-endian RGB565 -> panel byte order, two pixels per word.
void laSwap(uint16_t *buf, uint32_t n) {
  uint32_t *w = reinterpret_cast<uint32_t *>(buf);
  for (uint32_t i = 0; i < n / 2; ++i) { const uint32_t v = w[i]; w[i] = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu); }
}
#pragma GCC pop_options

void laDrawOps() {
  for (uint8_t i = 0; i < laOpCount; ++i) {
    const LaOp &o = laOps[i];
    laDrawMask(o.mask, o.w, o.cx, o.cy, o.angle, o.scale, o.alpha, o.color, o.span);
  }
}

void laPresent() {
  if (!laStrip[0])
    for (auto &b : laStrip) b = static_cast<uint16_t *>(heap_caps_aligned_alloc(16, SCREEN_W * LA_STRIP_H * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (!laStrip[0] || !laStrip[1] || !laStrip[2]) {  // fallback: whole frame in the canvas, normal flush
    laDst = nullptr; laY0 = 0; laY1 = SCREEN_H;
    laFillRows(canvas->getFramebuffer(), 0, SCREEN_H);
    laDrawOps();
    laSwap(canvas->getFramebuffer(), uint32_t(SCREEN_W) * SCREEN_H);  // back to native for the canvas flush
    laOverlayKey = 0;
    markDisplayDirty();
    return;
  }
  auto *qspi = static_cast<Arduino_ESP32QSPI *>(bus);
  uint16_t *fb = canvas->getFramebuffer();
  panel->startWrite();
  static_cast<Arduino_TFT *>(panel)->writeAddrWindow(0, 0, SCREEN_W, SCREEN_H);
  qspi->streamBegin();
  for (int16_t y0 = 0, k = 0; y0 < SCREEN_H; y0 += LA_STRIP_H, ++k) {
    const int16_t y1 = min<int16_t>(SCREEN_H, y0 + LA_STRIP_H);
    uint16_t *buf = laStrip[k % 3];  // streamChunk keeps at most 2 in flight, so this one is free
    uint32_t t0 = micros();
    laFillRows(buf, y0, y1);
    uint32_t t1 = micros(); laProf[1] += t1 - t0;
    laDst = buf; laY0 = y0; laY1 = y1;
    laDrawOps();
    t0 = micros(); laProf[2] += t0 - t1;
    const uint32_t n = uint32_t(y1 - y0) * SCREEN_W;
    if (laMirror) { memcpy(fb + y0 * SCREEN_W, buf, n * 2); laSwap(fb + y0 * SCREEN_W, n); }
    t1 = micros(); laProf[3] += t1 - t0;
    qspi->streamChunk(buf, n);
    laProf[4] += micros() - t1;
  }
  const uint32_t tw = micros();
  qspi->streamEnd();
  laProf[4] += micros() - tw;
  panel->endWrite();
  laDst = nullptr; laY0 = 0; laY1 = SCREEN_H;
  displayDirty = false;  // the panel already shows this frame; the canvas only holds overlay rows
}

const char *laLineText(int16_t index) {
  if (index < 0) {
    // Intro: the real (UTF-8) title when its glyphs are here, else the ASCII label / artist.
    const char *t = dashboard.mediaTitleArt;
    bool drawable = t[0] != 0;
    for (const char *p = t, *end = t + strlen(t); drawable && p < end;) {
      const uint32_t cp = laNextCp(p, end);
      if (cp >= 0x80 && !npFindGlyph(cp)) drawable = false;
    }
    if (drawable) return t;
    return dashboard.mediaTitle[0] ? dashboard.mediaTitle : dashboard.mediaArtist[0] ? dashboard.mediaArtist : "NOTHING PLAYING";
  }
  return npLyricsLine[index][0] ? npLyricsLine[index] : ". . .";
}

void laDrawLine(const LaLine &L, uint32_t now, uint16_t accent, bool exiting) {
  // start may lie in the future (entry waits for the old line to leave): signed difference.
  const float ms = float(int32_t(now - L.start)) * L.speed, e = exiting ? laClamp(float(now - L.exitStart) / L.exitMs) : 0;
  for (uint8_t i = 0; i < L.count; ++i) {
    LaXf g, w;
    laEntry(L, i, ms, g, w);
    if (exiting) laExit(L, i, e, g, w);
    // Idle life once settled: gentle float.
    const float bob = L.dots ? -fabsf(sinf(now / 260.0f + i * 0.7f)) * 14 : sinf(now / 520.0f + i * 0.9f) * 2.5f;
    const float lx = L.words[i].hx * g.scale + w.dx, ly = L.words[i].hy * g.scale + w.dy + bob;
    const float ca = cosf(g.angle), sa = sinf(g.angle);
    const float cx = SCREEN_W / 2 + g.dx + ca * lx - sa * ly, cy = SCREEN_H / 2 - 8 + g.dy + sa * lx + ca * ly;
    const float angle = g.angle + w.angle, scale = L.scale * g.scale * w.scale;
    const uint8_t alpha = uint8_t(255 * laClamp(g.alpha * w.alpha));
    if (scale < 1.8f) laAddOp(L.words[i].mask, L.words[i].w, cx + 3, cy + 3, angle, scale, alpha / 2, 0x0000, L.words[i].span);  // shadow
    laAddOp(L.words[i].mask, L.words[i].w, cx, cy, angle, scale, alpha, L.words[i].key ? accent : COLOR_WHITE, L.words[i].span);
  }
}

void renderLyricArtPage() {
  const uint32_t now_us = micros();
  const uint32_t now = millis();
  // Japanese-only titles have an empty ASCII label (Kaan 2026-11-19: showed NOTHING PLAYING).
  const bool media = dashboard.online && dashboard.mediaAvailable && (dashboard.mediaTitle[0] || dashboard.mediaTitleArt[0] || dashboard.mediaArtist[0]);
  const uint16_t accent = media ? npAccent() : COLOR_LILAC;
  laBackground(accent, now);
  laOpCount = 0;

  // Pick the line to show; start a new entry (and the old line's exit) on change.
  int16_t index = -1;
  if (media && npLyricsKind != 'I') index = npCurrentLine();
  if (laDemo) index = int16_t(now / laDemoMs);
  LaLine &cur = laSlots[laCurrent];
  static uint32_t titleHash = 0;  // a new song restarts from its intro
  const uint32_t hash = laHash(dashboard.mediaTitleArt[0] ? dashboard.mediaTitleArt : dashboard.mediaTitle);
  if (hash != titleHash) { titleHash = hash; cur.index = -2; }
  if (index != cur.index || !cur.count) {
    // Time until the following line decides how fast this change may animate (Kaan 2026-11-19:
    // on fast songs the entering and leaving lines overlapped).
    uint32_t gap = 4000;
    if (laDemo) gap = laDemoMs;
    else if (media && npLyricsKind == 'S' && index >= 0 && index + 1 < npLyricsCount)
      gap = npLyricsMs[index + 1] - npLyricsMs[index];
    const uint16_t exitMs = uint16_t(constrain(gap * 18 / 100, 120u, 380u));
    const bool handoff = cur.count && index > cur.index;
    if (handoff) { cur.exitStart = now | 1; cur.exitMs = exitMs; laCurrent ^= 1; }
    LaLine &next = laSlots[laCurrent];
    const char *text = laDemo && npLyricsInjected && npLyricsCount ? (npLyricsLine[index % npLyricsCount][0] ? npLyricsLine[index % npLyricsCount] : ". . .")
                       : laDemo ? LA_DEMO[index % 6]
                       : !media ? (dashboard.online ? "NOTHING PLAYING" : "BRIDGE OFFLINE")
                       : npLyricsKind == 'I' ? "INSTRUMENTAL" : laLineText(index);
    uint8_t style = uint8_t((index < 0 ? 3 : (laHash(text) + index) % 6));
    if (index >= 0 && style == laSlots[laCurrent ^ 1].style) style = (style + 1) % 6;  // never twice in a row
    if (laDemo) style = index % 6;
    laBuild(next, text, index, style);
    next.dots = !strcmp(text, ". . .");
    // Enter once the old line is ~70% gone, and finish within half of the gap.
    const uint32_t delay = handoff ? exitMs * 7 / 10 : 0;
    next.start = (now + delay) | 1;
    const float n = next.count ? next.count - 1 : 0;
    const float entryMs = style == 0 ? 650 + 70 * n : style == 3 ? 650 : style == 4 ? 750 + 45 * n
                        : style == 5 ? 550 + 70 * n : 600 + 70 * n;
    const float budget = max(150.0f, gap * 0.5f - delay);
    next.speed = constrain(entryMs / budget, 1.0f, 4.0f);
  }
  LaLine &old = laSlots[laCurrent ^ 1];
  if (old.count && old.exitStart && now - old.exitStart < old.exitMs) laDrawLine(old, now, accent, true);
  laDrawLine(laSlots[laCurrent], now, accent, false);

  const uint32_t to = micros();
  laOverlay(media, accent);
  laProf[5] += micros() - to;
  laProf[0] += to - now_us;
  laPresent();
}

bool lyricArtLoop() {  // true when a frame was drawn
  // Share the Now Playing lyrics: re-parse when new lyrics have been downloaded.
  static uint32_t lastLyrics = UINT32_MAX;
  size_t length = 0;
  if (dashboardLyricsVersion() != lastLyrics ||
      (strcmp(npLyricsId, dashboard.mediaLyrics) && dashboardLyrics(dashboard.mediaLyrics, length))) {
    lastLyrics = dashboardLyricsVersion(); npParseLyrics();
    laSlots[laCurrent].index = -2;  // rebuild
  }
  static uint32_t lastFrame = 0, frames = 0, since = 0, workUs = 0, worstUs = 0;
  constexpr uint32_t PERIOD = 16667;  // 60 fps
  uint32_t t = micros();
  const uint32_t due = lastFrame + PERIOD;
  if (int32_t(due - t) > 1500) return false;          // far away: let the loop sleep 1 ms
  while (int32_t(due - micros()) > 0) {}              // last 1.5 ms: spin, delay(1) overshoots
  t = micros();
  lastFrame = int32_t(t - due) < int32_t(PERIOD) ? due : t;  // keep a fixed cadence unless a frame fell behind
  renderLyricArtPage();
  const uint32_t us = micros() - t;
  workUs += us; worstUs = max(worstUs, us); ++frames;
  if (millis() - since >= 5000) {
    if (since && frames) {
      Serial.printf("LA_FPS %.1f frame=%lu us worst=%lu us clock=%d kHz strips=%u\n", frames * 1000.0f / (millis() - since),
                    workUs / frames, worstUs, static_cast<Arduino_ESP32QSPI *>(bus)->actualClockKHz(), laStrip[0] != nullptr);
      Serial.printf("LA_PROF logic=%lu fill=%lu ops=%lu swap=%lu wait=%lu overlay=%lu us/frame, mask_px=%lu ops=%u\n", laProf[0] / frames,
                    laProf[1] / frames, laProf[2] / frames, laProf[3] / frames, laProf[4] / frames, laProf[5] / frames, laPixels / frames, laOpCount);
    }
    memset(laProf, 0, sizeof(laProf)); laPixels = 0;
    frames = 0; workUs = worstUs = 0; since = millis();
  }
  return true;
}
