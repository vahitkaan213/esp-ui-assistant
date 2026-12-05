#pragma once
// SD card wallpapers. Included from main.cpp inside its anonymous namespace,
// after gfx/canvas, PHOTO_BACKGROUND and the page state are declared.
//
// Card layout: FAT32, /wallpapers/*.jpg (baseline JPEG; 480x272 is ideal,
// larger images are scaled down by 1/2..1/8 and center-cropped).
// Index 0 is always the built-in photo, so the device works without a card.
// Requires <SD.h>, <SPI.h> and "esp_rom_tjpgd.h" at file scope (see main.cpp).

constexpr int8_t SD_CS_PIN = 10;
constexpr int8_t SD_MOSI_PIN = 11;
constexpr int8_t SD_SCK_PIN = 12;
constexpr int8_t SD_MISO_PIN = 13;
constexpr uint32_t SD_FREQ_HZ = 20000000;
constexpr uint16_t WALLPAPER_MAX = 128;
// SD wallpapers are shown at 70% (25% and 50% were too dark per Kaan 2026-11-19) so white
// clock and dashboard text stays readable on any picture.
constexpr uint16_t WALLPAPER_DIM_256 = 180;

SPIClass sdSpi(HSPI);  // SPI2 (FSPI) is owned by the QSPI display.
bool sdReady = false;
bool wallpaperMode = false;
bool wallpaperDirty = false;
uint16_t wallpaperCount = 1;      // includes the built-in entry at index 0
uint16_t wallpaperIndex = 0;      // active (and previewed) wallpaper
char (*wallpaperNames)[40] = nullptr;
uint16_t *wallpaperRaw = nullptr; // undimmed, used by the picker preview
uint16_t *wallpaperBg = nullptr;  // dimmed, used behind every other page
bool wallpaperCustom = false;     // wallpaperBg holds an SD image
char wallpaperError[32] = "";
uint32_t wallpaperLoadMs = 0;
Preferences wallpaperPrefs;
uint16_t scanWallpapers();
uint16_t *jpegTarget = nullptr;  // decode destination (picker raw buffer or slideshow)

// v2.1: every page draws on the terminal background; SD pictures only appear
// in the slideshow and the wallpaper picker.
const uint16_t *backgroundPixels() {
  return termBackground();
}

struct JpegSession {
  File *file;
  int16_t offX, offY;  // scaled-image pixel that lands on screen (0,0)
};

uint32_t jpegInput(esp_rom_tjpgd_dec_t *dec, uint8_t *buf, uint32_t len) {
  File *f = static_cast<JpegSession *>(dec->device)->file;
  if (!buf) return f->seek(f->position() + len) ? len : 0;
  return f->read(buf, len);
}

uint32_t jpegOutput(esp_rom_tjpgd_dec_t *dec, void *bitmap, esp_rom_tjpgd_rect_t *r) {
  const auto *s = static_cast<JpegSession *>(dec->device);
  const uint8_t *rgb = static_cast<const uint8_t *>(bitmap);  // ROM decoder: RGB888
  for (int y = r->top; y <= r->bottom; ++y) {
    const int sy = y - s->offY;
    for (int x = r->left; x <= r->right; ++x, rgb += 3) {
      const int sx = x - s->offX;
      if (sx < 0 || sy < 0 || sx >= SCREEN_W || sy >= SCREEN_H) continue;
      jpegTarget[sy * SCREEN_W + sx] = ((rgb[0] & 0xF8) << 8) | ((rgb[1] & 0xFC) << 3) | (rgb[2] >> 3);
    }
  }
  return 1;
}

bool decodeWallpaper(const char *name, uint16_t *target = nullptr) {
  jpegTarget = target ? target : wallpaperRaw;
  char path[56];
  snprintf(path, sizeof(path), "/wallpapers/%s", name);
  File f = SD.open(path, FILE_READ);
  if (!f) { strlcpy(wallpaperError, "OPEN FAILED", sizeof(wallpaperError)); return false; }
  static uint8_t work[4096];
  esp_rom_tjpgd_dec_t dec;
  JpegSession session{&f, 0, 0};
  esp_rom_tjpgd_result_t res = esp_rom_tjpgd_prepare(&dec, jpegInput, work, sizeof(work), &session);
  if (res == JDR_OK) {
    uint8_t scale = 0;  // largest 1/2^n reduction that still covers the screen
    while (scale < 3 && (dec.width >> (scale + 1)) >= SCREEN_W && (dec.height >> (scale + 1)) >= SCREEN_H) ++scale;
    session.offX = (int16_t(dec.width >> scale) - SCREEN_W) / 2;
    session.offY = (int16_t(dec.height >> scale) - SCREEN_H) / 2;
    memset(jpegTarget, 0, SCREEN_W * SCREEN_H * 2);  // black border for small images
    res = esp_rom_tjpgd_decomp(&dec, jpegOutput, scale);
  }
  f.close();
  if (res != JDR_OK) {
    snprintf(wallpaperError, sizeof(wallpaperError), res == JDR_FMT3 ? "UNSUPPORTED JPEG" : "JPEG ERROR %d", res);
    return false;
  }
  return true;
}

void dimWallpaper() {
  for (uint32_t i = 0; i < uint32_t(SCREEN_W) * SCREEN_H; ++i) {
    const uint16_t p = wallpaperRaw[i];
    const uint16_t r = ((p >> 11) * WALLPAPER_DIM_256) >> 8;
    const uint16_t g = (((p >> 5) & 0x3F) * WALLPAPER_DIM_256) >> 8;
    const uint16_t b = ((p & 0x1F) * WALLPAPER_DIM_256) >> 8;
    wallpaperBg[i] = (r << 11) | (g << 5) | b;
  }
}

// Make `index` active. On failure the previous background stays in use.
bool selectWallpaper(uint16_t index, bool save) {
  wallpaperError[0] = 0;
  const uint32_t started = millis();
  bool ok = true;
  if (index == 0) {
    wallpaperCustom = false;
  } else if (!sdReady || !wallpaperRaw || index >= wallpaperCount) {
    strlcpy(wallpaperError, "NO SD CARD", sizeof(wallpaperError));
    ok = false;
  } else if ((ok = decodeWallpaper(wallpaperNames[index - 1]))) {
    dimWallpaper();
    wallpaperCustom = true;
  }
  wallpaperLoadMs = millis() - started;
  wallpaperIndex = index;
  if (ok && save) wallpaperPrefs.putString("file", index ? wallpaperNames[index - 1] : "");
  Serial.printf("WALLPAPER %u/%u %s %s %lu ms\n", index, wallpaperCount - 1,
                index ? wallpaperNames[index - 1] : "built-in", ok ? "OK" : wallpaperError, wallpaperLoadMs);
  return ok;
}

void beginWallpapers() {
  wallpaperPrefs.begin("wallpaper", false);
  const size_t frame = SCREEN_W * SCREEN_H * 2;
  wallpaperRaw = static_cast<uint16_t *>(heap_caps_malloc(frame, MALLOC_CAP_SPIRAM));
  wallpaperBg = static_cast<uint16_t *>(heap_caps_malloc(frame, MALLOC_CAP_SPIRAM));
  wallpaperNames = static_cast<char (*)[40]>(heap_caps_malloc(WALLPAPER_MAX * 40, MALLOC_CAP_SPIRAM));
  if (!wallpaperRaw || !wallpaperBg || !wallpaperNames) {
    Serial.println("SD wallpaper: PSRAM allocation failed");
    return;
  }
  sdSpi.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
  sdReady = SD.begin(SD_CS_PIN, sdSpi, SD_FREQ_HZ, "/sd", 3);
  Serial.printf("SD card: %s", sdReady ? "ready" : "not found");
  if (!sdReady) { Serial.println(); return; }
  Serial.printf(", type %u, %llu MB\n", SD.cardType(), SD.cardSize() / (1024ULL * 1024ULL));
  if (!SD.exists("/wallpapers")) SD.mkdir("/wallpapers");
  const uint16_t n = scanWallpapers();
  const String saved = wallpaperPrefs.getString("file", "");
  for (uint16_t i = 0; i < n && saved.length(); ++i) {
    if (saved == wallpaperNames[i]) { selectWallpaper(i + 1, false); break; }
  }
}

// Returns the 1-based picker index of `name`, or 0 if it is not listed.
uint16_t wallpaperIndexOf(const char *name) {
  for (uint16_t i = 1; i < wallpaperCount; ++i)
    if (!strcmp(wallpaperNames[i - 1], name)) return i;
  return 0;
}

uint16_t scanWallpapers() {
  File dir = SD.open("/wallpapers");
  uint16_t n = 0;
  for (File f = dir ? dir.openNextFile() : File(); f && n < WALLPAPER_MAX; f = dir.openNextFile()) {
    const char *name = strrchr(f.name(), '/') ? strrchr(f.name(), '/') + 1 : f.name();
    const char *ext = strrchr(name, '.');
    if (!f.isDirectory() && name[0] != '.' && ext && strlen(name) < 40 &&
        (!strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg"))) {
      strlcpy(wallpaperNames[n++], name, 40);
    }
    f.close();
  }
  if (dir) dir.close();
  qsort(wallpaperNames, n, 40, [](const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); });
  wallpaperCount = n + 1;
  Serial.printf("SD wallpapers: %u\n", n);
  return n;
}

void stepWallpaper(int8_t delta) {
  if (wallpaperCount < 2) { strlcpy(wallpaperError, sdReady ? "NO IMAGES" : "NO SD CARD", sizeof(wallpaperError)); wallpaperDirty = true; return; }
  const uint16_t next = (wallpaperIndex + wallpaperCount + delta) % wallpaperCount;
  selectWallpaper(next, true);
  wallpaperDirty = true;
}

void renderWallpaperPage() {
  if (wallpaperCustom) gfx->draw16bitRGBBitmap(0, 0, wallpaperRaw, SCREEN_W, SCREEN_H);
  else gfx->draw16bitRGBBitmap(0, 0, PHOTO_BACKGROUND, SCREEN_W, SCREEN_H);
  // Bottom bar: title, position, arrows. The picture itself stays unobstructed.
  for (int16_t y = 226; y < SCREEN_H; ++y)
    for (int16_t x = 0; x < SCREEN_W; ++x) {
      uint16_t &p = canvas->getFramebuffer()[y * SCREEN_W + x];
      p = (p >> 2) & 0x39E7;  // ~25% brightness keeps the bar readable
    }
  gfx->fillTriangle(22, 249, 38, 237, 38, 261, COLOR_WHITE);
  gfx->fillTriangle(458, 249, 442, 237, 442, 261, COLOR_WHITE);
  char label[24];
  if (wallpaperError[0]) strlcpy(label, wallpaperError, sizeof(label));
  else if (wallpaperIndex == 0) strlcpy(label, "BUILT-IN", sizeof(label));
  else snprintf(label, sizeof(label), "WALLPAPER %u/%u", wallpaperIndex, wallpaperCount - 1);
  centerText(label, SCREEN_W / 2, 242, 2, wallpaperError[0] ? COLOR_PINK : COLOR_WHITE);
  termStatusBar(9, bridgeOnline());  // v2.4: tab bar on every page (Kaan 2026-11-23)
  wallpaperDirty = false;
  markDisplayDirty();
}

// ---------- duplicate detection (Kaan 2026-11-19: the same picture must not be added twice) ----------
// 64-bit difference hash of a decoded 480x272 picture: 9x8 grid of mean luminance,
// one bit per horizontal neighbour pair. Re-encoded/recompressed copies of the same
// picture stay within a few bits; different pictures differ by ~20-40 bits.
// Hashes are cached in /wallpapers/.dhash ("name hex" lines; dot files are not listed).
constexpr uint8_t WALLPAPER_DUP_BITS = 6;
struct WallpaperHash { char name[40]; uint64_t hash; };
WallpaperHash *wallpaperHashes = nullptr;
uint16_t wallpaperHashCount = 0;
bool wallpaperHashesLoaded = false;

uint64_t pictureHash(const uint16_t *px) {
  uint32_t lum[8][9];
  for (uint8_t gy = 0; gy < 8; ++gy)
    for (uint8_t gx = 0; gx < 9; ++gx) {
      const int16_t x0 = gx * SCREEN_W / 9, x1 = (gx + 1) * SCREEN_W / 9, y0 = gy * SCREEN_H / 8, y1 = (gy + 1) * SCREEN_H / 8;
      uint32_t sum = 0, n = 0;
      for (int16_t y = y0; y < y1; y += 2)
        for (int16_t x = x0; x < x1; x += 2, ++n) {
          const uint16_t p = px[y * SCREEN_W + x];
          sum += (p >> 11) * 2 * 77 + ((p >> 5) & 63) * 150 + (p & 31) * 2 * 29;
        }
      lum[gy][gx] = sum / n;
    }
  uint64_t h = 0;
  for (uint8_t gy = 0; gy < 8; ++gy)
    for (uint8_t gx = 0; gx < 8; ++gx) h = (h << 1) | (lum[gy][gx] > lum[gy][gx + 1]);
  return h;
}

void saveWallpaperHashes() {
  File f = SD.open("/wallpapers/.dhash", FILE_WRITE);
  if (!f) return;
  for (uint16_t i = 0; i < wallpaperHashCount; ++i)
    f.printf("%s %08lx%08lx\n", wallpaperHashes[i].name, (unsigned long)(wallpaperHashes[i].hash >> 32), (unsigned long)wallpaperHashes[i].hash);
  f.close();
}

// Make sure every listed SD picture has a hash (decodes only the missing ones).
// `scratch` is a 480x272 buffer the decoder may overwrite.
void refreshWallpaperHashes(uint16_t *scratch) {
  if (!wallpaperHashes) wallpaperHashes = static_cast<WallpaperHash *>(heap_caps_malloc(WALLPAPER_MAX * sizeof(WallpaperHash), MALLOC_CAP_SPIRAM));
  if (!wallpaperHashes) return;
  if (!wallpaperHashesLoaded) {
    wallpaperHashesLoaded = true;
    wallpaperHashCount = 0;
    File f = SD.open("/wallpapers/.dhash");
    while (f && f.available() && wallpaperHashCount < WALLPAPER_MAX) {
      const String line = f.readStringUntil('\n');
      char name[40]; char hex[17];
      if (sscanf(line.c_str(), "%39s %16s", name, hex) == 2 && strlen(hex) == 16) {
        WallpaperHash &e = wallpaperHashes[wallpaperHashCount++];
        strlcpy(e.name, name, sizeof(e.name)); e.hash = strtoull(hex, nullptr, 16);
      }
    }
    if (f) f.close();
  }
  // Keep entries for listed files only, then add the missing ones.
  uint16_t kept = 0;
  for (uint16_t i = 0; i < wallpaperHashCount; ++i)
    if (wallpaperIndexOf(wallpaperHashes[i].name)) wallpaperHashes[kept++] = wallpaperHashes[i];
  bool changed = kept != wallpaperHashCount;
  wallpaperHashCount = kept;
  for (uint16_t i = 1; i < wallpaperCount && wallpaperHashCount < WALLPAPER_MAX; ++i) {
    bool known = false;
    for (uint16_t j = 0; j < wallpaperHashCount && !known; ++j) known = !strcmp(wallpaperHashes[j].name, wallpaperNames[i - 1]);
    esp_task_wdt_reset();
    if (known || !decodeWallpaper(wallpaperNames[i - 1], scratch)) continue;
    WallpaperHash &e = wallpaperHashes[wallpaperHashCount++];
    strlcpy(e.name, wallpaperNames[i - 1], sizeof(e.name)); e.hash = pictureHash(scratch);
    changed = true;
  }
  wallpaperError[0] = 0;
  if (changed) saveWallpaperHashes();
}

// Name of an existing SD picture that looks the same as `hash`, or nullptr.
const char *findDuplicateWallpaper(uint64_t hash, const char *except) {
  for (uint16_t i = 0; i < wallpaperHashCount; ++i)
    if (strcmp(wallpaperHashes[i].name, except) && __builtin_popcountll(wallpaperHashes[i].hash ^ hash) <= WALLPAPER_DUP_BITS)
      return wallpaperHashes[i].name;
  return nullptr;
}
