#pragma once
// Full-screen NOW PLAYING page: cover (from the bridge, internet or player),
// title, artist, progress and transport controls. The UI is tinted with an
// accent colour picked from the cover. Tapping the cover swaps it for synced
// lyrics (LRCLIB via the bridge) in the same square; tap again for the cover.
// Included from main.cpp after deck_page.h (uses uiText, wrapped, centerText,
// rightText, deckIcon, mediaCommand). Keeps settingsMode set: no popups here.

bool nowPlayingMode = false;
bool nowPlayingDirty = false;
bool npShowLyrics = false;
constexpr int16_t NP_ART_X = 16, NP_ART_Y = 30, NP_COL_X = 248, NP_COL_W = 216;
constexpr int16_t NP_CTRL_Y = 238;  // centre line of the transport icons

// ---- Light animations (start time in ms, 0 = idle) ----
constexpr uint16_t NP_FLIP_MS = 380, NP_SCROLL_MS = 420, NP_FADE_MS = 480, NP_PULSE_MS = 260;
uint32_t npFlipStart = 0, npScrollStart = 0, npFadeStart = 0, npPulseStart = 0;
int16_t npClipTop = -32768, npClipBottom = 32767;  // row clipping for npWrap (lyrics card)

// 0..1 progress of an animation started at `start`, or -1 when idle/finished.
float npPhase(uint32_t &start, uint16_t duration) {
  if (!start) return -1;
  const uint32_t t = millis() - start;
  if (t >= duration) { start = 0; return -1; }
  return float(t) / duration;
}
float npEaseOut(float t) { return 1 - (1 - t) * (1 - t) * (1 - t); }
bool npAnimating() { return npFlipStart || npScrollStart || npFadeStart || npPulseStart; }

// ---- Lyrics (parsed copy of the bridge text, owned by the UI task) ----
constexpr uint16_t NP_LYRICS_MAX = 300;
char *npLyricsText = nullptr;                 // PSRAM copy, NUL-separated lines
uint32_t npLyricsMs[NP_LYRICS_MAX];
const char *npLyricsLine[NP_LYRICS_MAX];
uint16_t npLyricsCount = 0;
char npLyricsKind = 0;                        // 'S' synced, 'U' unsynced, 'I' instrumental, 0 none
char npLyricsId[16] = "";
// CJK glyph pack that may follow the lyrics text (format: bridge/now_playing.py glyph_pack).
struct NpGlyph { uint32_t cp; int8_t x; uint8_t w, y0, h, advance; uint8_t pad[3]; uint32_t offset; };
static_assert(sizeof(NpGlyph) == 16, "glyph pack entry layout");
uint8_t *npGlyphPack = nullptr;
size_t npGlyphPackSize = 0;
const NpGlyph *npGlyphs = nullptr;
uint16_t npGlyphCount = 0;
const uint8_t *npGlyphBits = nullptr;
constexpr size_t NP_LYRICS_TEXT_MAX = 128 * 1024;

const NpGlyph *npFindGlyph(uint32_t cp) {
  int lo = 0, hi = int(npGlyphCount) - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (npGlyphs[mid].cp == cp) return &npGlyphs[mid];
    if (npGlyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
  }
  return nullptr;
}

// The small classic font here is ASCII only: drop UTF-8 (Japanese) bytes on this page;
// Lyric Art draws them. A line with nothing left shows a placeholder, not the '...' gap marker.
const char *npAscii(const char *text) {
  static char buffers[4][160];
  static uint8_t slot = 0;
  char *out = buffers[slot = (slot + 1) & 3];
  size_t n = 0; bool dropped = false;
  for (const char *p = text; *p && n < sizeof(buffers[0]) - 1; ++p)
    if (uint8_t(*p) < 0x80) out[n++] = *p; else dropped = true;
  out[n] = 0;
  bool empty = true;
  for (size_t i = 0; i < n; ++i) if (out[i] != ' ') empty = false;
  return dropped && empty ? "~ ~ ~" : out;
}

bool npLyricsInjected = false;  // serial test: lyrics loaded over USB, not from the bridge
void npParseLyricsFrom(const char *src, size_t length);
void npParseLyrics() {
  if (npLyricsInjected) return;
  npLyricsCount = 0; npLyricsKind = 0; npLyricsId[0] = 0; npGlyphCount = 0;
  size_t length = 0;
  const char *src = dashboardLyrics(dashboard.mediaLyrics, length);
  if (!src || length < 2) return;
  npParseLyricsFrom(src, length);
  strlcpy(npLyricsId, dashboard.mediaLyrics, sizeof(npLyricsId));
}

void npParseLyricsFrom(const char *src, size_t length) {
  npLyricsCount = 0; npLyricsKind = 0;
  npGlyphCount = 0;
  if (!npLyricsText) npLyricsText = static_cast<char *>(heap_caps_malloc(NP_LYRICS_TEXT_MAX + 1, MALLOC_CAP_SPIRAM));
  if (!npLyricsText) return;
  const size_t total = length;
  length = min(strnlen(src, total), NP_LYRICS_TEXT_MAX);
  memcpy(npLyricsText, src, length); npLyricsText[length] = 0;
  // Optional glyph pack after the NUL: copy it out (the blob buffer is reused by the next download).
  const size_t packAt = length + 1;
  if (packAt + 8 <= total && !memcmp(src + packAt, "GLY1", 4)) {
    const size_t size = total - packAt;
    if (size > npGlyphPackSize) {
      heap_caps_free(npGlyphPack);
      npGlyphPack = static_cast<uint8_t *>(heap_caps_malloc(size, MALLOC_CAP_SPIRAM));
      npGlyphPackSize = npGlyphPack ? size : 0;
    }
    if (npGlyphPack) {
      memcpy(npGlyphPack, src + packAt, size);
      const uint16_t count = npGlyphPack[4] | (npGlyphPack[5] << 8);
      if (8 + size_t(count) * sizeof(NpGlyph) <= size) {
        npGlyphs = reinterpret_cast<const NpGlyph *>(npGlyphPack + 8);
        npGlyphBits = npGlyphPack + 8 + count * sizeof(NpGlyph);
        npGlyphCount = count;
      }
    }
  }
  npLyricsKind = npLyricsText[0];
  char *p = strchr(npLyricsText, '\n');
  while (p && *++p && npLyricsCount < NP_LYRICS_MAX) {
    char *end = strchr(p, '\n'); if (end) *end = 0;
    char *tab = strchr(p, '\t');
    if (tab) { *tab = 0; npLyricsMs[npLyricsCount] = strtoul(p, nullptr, 10); npLyricsLine[npLyricsCount++] = tab + 1; }
    p = end;
  }
}

uint32_t nowPlayingPosition() {
  uint32_t pos = dashboard.mediaPositionMs;
  if (dashboard.mediaPlaying) pos += millis() - dashboard.receivedMs;
  return dashboard.mediaLengthMs ? min(pos, dashboard.mediaLengthMs) : pos;
}

// Index of the line being sung; -1 before the first synced line.
int16_t npCurrentLine() {
  if (!npLyricsCount) return -1;
  const uint32_t pos = nowPlayingPosition();
  if (npLyricsKind == 'U')  // unsynced: follow the song proportionally
    return dashboard.mediaLengthMs ? int16_t(min<uint64_t>(uint64_t(pos) * npLyricsCount / dashboard.mediaLengthMs, npLyricsCount - 1)) : 0;
  int16_t current = -1;
  for (uint16_t i = 0; i < npLyricsCount && npLyricsMs[i] <= pos; ++i) current = i;
  return current;
}

uint16_t npAccent() { return dashboard.mediaAccent >= 0 ? uint16_t(dashboard.mediaAccent) : COLOR_LILAC; }

// Scale an RGB565 colour by num/256.
uint16_t npScale(uint16_t c, uint16_t num) {
  return ((((c >> 11) * num) >> 8) << 11) | (((((c >> 5) & 63) * num) >> 8) << 5) | (((c & 31) * num) >> 8);
}

// Word-wrap `text` into rows of `width` px; draw when `draw`. Returns rows used.
uint8_t npWrap(const char *text, int16_t x, int16_t y, int16_t width, uint8_t scale, uint8_t maxRows, uint16_t color, bool draw, bool center) {
  const size_t columns = width / (6 * scale);
  uint8_t rows = 0;
  while (*text == ' ') ++text;
  while (*text && rows < maxRows) {
    size_t n = strlen(text);
    if (n > columns) { n = columns; while (n > columns / 2 && text[n] != ' ') --n; if (text[n] != ' ') n = columns; }
    char line[64]; n = min(n, sizeof(line) - 1); memcpy(line, text, n); line[n] = 0;
    text += n; while (*text == ' ') ++text;
    if (rows + 1 == maxRows && *text && n >= 3) memcpy(line + n - 3, "...", 3);
    const int16_t rowY = y + rows * 9 * scale;
    if (draw && rowY >= npClipTop && rowY + 8 * scale <= npClipBottom) {
      if (center) centerText(line, x + width / 2, rowY, scale, color);
      else uiText(line, x, rowY, scale, color);
    }
    ++rows;
  }
  return rows;
}

void npLyricsCard(uint16_t accent) {
  const int16_t x = NP_ART_X, y = NP_ART_Y, w = ART_SIZE, h = ART_SIZE;
  gfx->fillRoundRect(x, y, w, h, 10, npScale(accent, 40));
  gfx->drawRoundRect(x, y, w, h, 10, npScale(accent, 110));
  const int16_t tx = x + 8, tw = w - 16, top = y + 8, bottom = y + h - 8;
  const char *msg = nullptr;
  if (!dashboard.mediaLyrics[0]) msg = "NO LYRICS";
  else if (strcmp(npLyricsId, dashboard.mediaLyrics)) msg = "LOADING";
  else if (npLyricsKind == 'I') msg = "INSTRUMENTAL";
  else if (!npLyricsCount) msg = "NO LYRICS";
  if (msg) { centerText(msg, x + w / 2, y + h / 2 - 8, 2, COLOR_MUTED); return; }

  const int16_t cur = npCurrentLine();
  const char *curText = cur < 0 ? "..." : (npLyricsLine[cur][0] ? npAscii(npLyricsLine[cur]) : "...");
  // Current line: size 2, white, centred in the card.
  const uint8_t rows = npWrap(curText, tx, 0, tw, 2, 3, COLOR_WHITE, false, true);
  // Slide up when the line changes: start 24 px lower and ease into place.
  const float scroll = npPhase(npScrollStart, NP_SCROLL_MS);
  const int16_t curTop = y + h / 2 - rows * 9 + (scroll < 0 ? 0 : int16_t(24 * (1 - npEaseOut(scroll))));
  npClipTop = top; npClipBottom = bottom;
  npWrap(curText, tx, curTop, tw, 2, 3, COLOR_WHITE, true, true);
  // Previous lines above (dim), next lines below (accent, fading), size 1.
  int16_t yy = curTop - 6;
  for (int16_t i = cur - 1; i >= 0 && i >= cur - 4; --i) {
    const char *t = npLyricsLine[i][0] ? npAscii(npLyricsLine[i]) : "...";
    const uint8_t r = npWrap(t, tx, 0, tw, 1, 2, 0, false, true);
    yy -= r * 9 + 4;
    if (yy < top) break;
    npWrap(t, tx, yy, tw, 1, 2, COLOR_MUTED, true, true);
  }
  yy = curTop + rows * 18 + 6;
  for (int16_t i = cur + 1, k = 0; i < npLyricsCount && k < 6; ++i, ++k) {
    const char *t = npLyricsLine[i][0] ? npAscii(npLyricsLine[i]) : "...";
    const uint8_t r = npWrap(t, tx, 0, tw, 1, 2, 0, false, true);
    if (yy + r * 9 > bottom) break;
    npWrap(t, tx, yy, tw, 1, 2, k == 0 ? accent : npScale(accent, 170), true, true);
    yy += r * 9 + 4;
  }
  npClipTop = -32768; npClipBottom = 32767;
  if (npLyricsKind == 'U') centerText("NOT SYNCED", x + w / 2, bottom - 8, 1, COLOR_MUTED);
}

// Cached tinted background: wallpaper at ~39% + ~15% accent. Rebuilt only when
// the accent or wallpaper changes, so animation frames are a plain copy.
uint16_t *npBg = nullptr;
uint32_t npBgKey = UINT32_MAX;
void npBackground(uint16_t accent) {
  // v2.1: plain terminal background (no per-cover tinting pass); npSquash reads npBg.
  (void)accent;
  npBg = const_cast<uint16_t *>(termBackground());
  termClear();
}

// Horizontal "card flip": squeeze the cover square to `k` (0..1) of its width,
// centred, refilling the freed sides from the cached background.
void npSquash(float k) {
  constexpr int16_t X = NP_ART_X - 1, W = ART_SIZE + 2;
  const int16_t w = max<int16_t>(1, int16_t(W * k)), x0 = X + (W - w) / 2;
  uint16_t *frame = canvas->getFramebuffer();
  static uint16_t row[ART_SIZE + 2];
  for (int16_t y = NP_ART_Y - 1; y < NP_ART_Y + ART_SIZE + 1; ++y) {
    uint16_t *line = frame + y * SCREEN_W;
    memcpy(row, line + X, W * 2);
    if (npBg) memcpy(line + X, npBg + y * SCREEN_W + X, W * 2);
    for (int16_t i = 0; i < w; ++i) line[x0 + i] = row[i * W / w];
  }
}

void npTime(char *dest, size_t count, uint32_t ms) {
  const uint32_t s = ms / 1000;
  if (s >= 3600) snprintf(dest, count, "%lu:%02lu:%02lu", s / 3600, s / 60 % 60, s % 60);
  else snprintf(dest, count, "%lu:%02lu", s / 60, s % 60);
}

void npPlaceholder(uint16_t accent) {
  gfx->fillRoundRect(NP_ART_X, NP_ART_Y, ART_SIZE, ART_SIZE, 10, 0x1083);
  gfx->drawRoundRect(NP_ART_X, NP_ART_Y, ART_SIZE, ART_SIZE, 10, CARD_EDGE);
  // Music note.
  const int16_t cx = NP_ART_X + ART_SIZE / 2, cy = NP_ART_Y + ART_SIZE / 2;
  const uint16_t c = npScale(accent, 120);
  gfx->fillCircle(cx - 22, cy + 26, 13, c); gfx->fillCircle(cx + 26, cy + 18, 13, c);
  gfx->fillRect(cx - 12, cy - 34, 5, 60, c); gfx->fillRect(cx + 36, cy - 42, 5, 60, c);
  gfx->fillTriangle(cx - 12, cy - 34, cx + 41, cy - 42, cx + 41, cy - 30, c);
  gfx->fillTriangle(cx - 12, cy - 34, cx + 41, cy - 30, cx - 12, cy - 22, c);
}

void renderNowPlayingPage() {
  const bool media = dashboard.online && dashboard.mediaAvailable && dashboard.mediaTitle[0];
  const uint16_t accent = media ? npAccent() : COLOR_LILAC;
  size_t lyricsLength = 0;  // re-parse when the track's lyrics are already downloaded
  if (strcmp(npLyricsId, dashboard.mediaLyrics) && dashboardLyrics(dashboard.mediaLyrics, lyricsLength))
    npParseLyrics();

  npBackground(accent);
  uint16_t *frame = canvas->getFramebuffer();

  const uint16_t *art = media ? dashboardArt(dashboard.mediaArt) : nullptr;
  // During a flip the first half still shows the old side.
  const float flip = npPhase(npFlipStart, NP_FLIP_MS);
  const bool lyricsSide = flip >= 0 && flip < 0.5f ? !npShowLyrics : npShowLyrics;
  if (media && lyricsSide) npLyricsCard(accent);
  else if (art) {
    const float fade = npPhase(npFadeStart, NP_FADE_MS);
    if (fade < 0) gfx->draw16bitRGBBitmap(NP_ART_X, NP_ART_Y, const_cast<uint16_t *>(art), ART_SIZE, ART_SIZE);
    else {  // new cover: fade in from dark
      const uint16_t level = uint16_t(256 * npEaseOut(fade));
      for (int16_t y = 0; y < ART_SIZE; ++y)
        for (int16_t x = 0; x < ART_SIZE; ++x)
          frame[(NP_ART_Y + y) * SCREEN_W + NP_ART_X + x] = npScale(art[y * ART_SIZE + x], level);
    }
    gfx->drawRect(NP_ART_X - 1, NP_ART_Y - 1, ART_SIZE + 2, ART_SIZE + 2, npScale(accent, 110));
  } else npPlaceholder(accent);
  if (flip >= 0) npSquash(flip < 0.5f ? 1 - npEaseOut(flip * 2) * 0.98f : 0.02f + npEaseOut(flip * 2 - 1) * 0.98f);

  if (!media) {
    uiText("NOW PLAYING", NP_COL_X, 30, 1, accent);
    wrapped(dashboard.online ? "NOTHING PLAYING" : "BRIDGE OFFLINE", NP_COL_X, 104, NP_COL_W, 2, 2, COLOR_MUTED);
  } else {
    uiText(dashboard.mediaPlayer[0] ? dashboard.mediaPlayer : "NOW PLAYING", NP_COL_X, 30, 1, accent);
    wrapped(dashboard.mediaTitle, NP_COL_X, 48, NP_COL_W, 2, 3, COLOR_WHITE);
    wrapped(dashboard.mediaArtist, NP_COL_X, 112, NP_COL_W, 2, 2, accent);
    // Progress.
    const uint32_t pos = nowPlayingPosition(), len = dashboard.mediaLengthMs;
    gfx->fillRoundRect(NP_COL_X, 168, NP_COL_W, 5, 2, npScale(accent, 70));
    if (len) {
      const int16_t w = int16_t(uint64_t(pos) * NP_COL_W / len);
      if (w > 0) gfx->fillRoundRect(NP_COL_X, 168, w, 5, 2, accent);
      gfx->fillCircle(NP_COL_X + w, 170, 5, COLOR_WHITE);
    }
    char t[16];
    npTime(t, sizeof(t), pos); uiText(t, NP_COL_X, 182, 2, COLOR_WHITE);
    if (len) { npTime(t, sizeof(t), len); rightText(t, NP_COL_X + NP_COL_W, 182, 2, npScale(accent, 190)); }
  }
  // Transport: previous, play/pause, next (thirds of the right column).
  const uint16_t c = media ? COLOR_WHITE : COLOR_MUTED;
  deckIcon(DeckIcon::Prev, NP_COL_X + 36, NP_CTRL_Y, c);
  const int16_t px = NP_COL_X + NP_COL_W / 2;
  const float pulse = npPhase(npPulseStart, NP_PULSE_MS);
  const int16_t radius = 22 + (pulse < 0 ? 0 : int16_t(5 * sinf(pulse * PI)));
  gfx->fillCircle(px, NP_CTRL_Y, radius, media ? accent : CARD_EDGE);
  if (dashboard.mediaPlaying) { gfx->fillRect(px - 8, NP_CTRL_Y - 10, 6, 20, COLOR_BG); gfx->fillRect(px + 2, NP_CTRL_Y - 10, 6, 20, COLOR_BG); }
  else gfx->fillTriangle(px - 6, NP_CTRL_Y - 11, px - 6, NP_CTRL_Y + 11, px + 11, NP_CTRL_Y, COLOR_BG);
  deckIcon(DeckIcon::Next, NP_COL_X + NP_COL_W - 36, NP_CTRL_Y, c);
  termStatusBar(3, dashboard.online);
  nowPlayingDirty = false;
  markDisplayDirty();
}

// Fired on press (like the deck). Cover = cover/lyrics; bottom-right row = controls.
void nowPlayingTap(int16_t x, int16_t y) {
  if (x < NP_COL_X - 8 && y >= NP_ART_Y - 8 && y < NP_ART_Y + ART_SIZE + 8) {
    npShowLyrics = !npShowLyrics; npFlipStart = millis() | 1; nowPlayingDirty = true; return;
  }
  if (!dashboard.online || !dashboard.mediaAvailable || x < NP_COL_X - 8 || y < 204) return;
  const int16_t third = (x - NP_COL_X) * 3 / NP_COL_W;
  const char *type = third <= 0 ? "media_previous" : third == 1 ? "media_toggle" : "media_next";
  mediaCommand(type);
  if (third == 1) {
    npPulseStart = millis() | 1;
    // Optimistic: flip the icon and freeze/resume the clock until the bridge confirms.
    dashboard.mediaPositionMs = nowPlayingPosition(); dashboard.receivedMs = millis();
    dashboard.mediaPlaying = !dashboard.mediaPlaying;
  }
  nowPlayingDirty = true;
}

// Called every loop while the page is open: redraw on new track/state/cover/
// lyrics line, every 250 ms for the progress bar while playing, and at full
// frame rate while an animation runs.
void nowPlayingLoop() {
  static uint32_t lastSig = 0, lastArt = 0, lastLyrics = 0, lastPaint = 0;
  static int16_t lastLine = -2;
  uint32_t sig = dashboard.mediaPlaying | uint32_t(dashboard.online) << 1 | uint32_t(dashboard.mediaAvailable) << 2 |
                 uint32_t(npShowLyrics) << 3;
  sig = sig * 31 + uint32_t(dashboard.mediaAccent);
  for (const char *p = dashboard.mediaTitle; *p; ++p) sig = sig * 31 + uint8_t(*p);
  for (const char *p = dashboard.mediaArt; *p; ++p) sig = sig * 31 + uint8_t(*p);
  for (const char *p = dashboard.mediaLyrics; *p; ++p) sig = sig * 31 + uint8_t(*p);
  const uint32_t artVersion = dashboardArtVersion(), lyricsVersion = dashboardLyricsVersion();
  if (lyricsVersion != lastLyrics) { lastLyrics = lyricsVersion; npParseLyrics(); nowPlayingDirty = true; }
  // Expire animations whose element is not on screen (e.g. scroll while the
  // cover is shown), so they never keep the page redrawing.
  if (npShowLyrics && !npFlipStart) npFadeStart = 0; else if (!npShowLyrics && !npFlipStart) npScrollStart = 0;
  npPhase(npFlipStart, NP_FLIP_MS); npPhase(npScrollStart, NP_SCROLL_MS);
  npPhase(npFadeStart, NP_FADE_MS); npPhase(npPulseStart, NP_PULSE_MS);
  static uint32_t animFrames = 0, animBegan = 0;
  if (npAnimating()) { if (!animFrames++) animBegan = millis(); }
  else if (animFrames) { Serial.printf("NP_ANIM frames=%lu ms=%lu\n", animFrames, millis() - animBegan); animFrames = 0; }
  const int16_t line = npShowLyrics ? npCurrentLine() : -2;
  if (artVersion != lastArt && lastArt) npFadeStart = millis() | 1;
  if (line > lastLine && lastLine >= -1 && line >= 0) npScrollStart = millis() | 1;
  if (sig != lastSig || artVersion != lastArt || nowPlayingDirty || line != lastLine ||
      (npAnimating() && millis() - lastPaint >= 16) ||
      (dashboard.mediaPlaying && millis() - lastPaint >= 250)) {
    lastSig = sig; lastArt = artVersion; lastLine = line; lastPaint = millis();
    renderNowPlayingPage();
  }
}
