// ESP UI Asistan v1 — the "face" of a PC-hosted voice assistant (brain: Claude on the PC).
// Portrait 272x480 on pure black (software rotation of the 480x272 NV3041A canvas).
// Character sprites come from SD (/assistant/<emotion>.spr, made by pc/pack_sprites.py);
// without them a procedural face is drawn. Audio for the P7 speaker (NS4168, I2S 42/2/41)
// is streamed from the PC. Protocol: see ../README.md.
#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <Wire.h>
#include <SD.h>
#include <SPI.h>
#include <Preferences.h>
#include <driver/i2s.h>
#include <esp_heap_caps.h>
#include "esp_rom_crc.h"
#include <JPEGDEC.h>
#define TOUCH_MODULES_GT911
#include <TouchLib.h>

namespace {
// ---------- hardware ----------
constexpr int16_t PW = 480, PH = 272;          // physical panel
constexpr int16_t LW = 272, LH = 480;          // logical portrait
constexpr int PIN_BCLK = 42, PIN_WS = 2, PIN_DOUT = 41, PIN_BACKLIGHT = 1, PIN_BOOT = 0;
constexpr int SD_CS = 10, SD_MOSI = 11, SD_SCK = 12, SD_MISO = 13;
constexpr uint32_t AUDIO_RATE = 24000;

Arduino_DataBus *bus = new Arduino_ESP32QSPI(45, 47, 21, 48, 40, 39);
Arduino_GFX *panel = new Arduino_NV3041A(bus, GFX_NOT_DEFINED, 0, true);
Arduino_Canvas *gfx = new Arduino_Canvas(PW, PH, panel);
TouchLib touch(Wire, 8, 4, 0x5D);
SPIClass sdSpi(HSPI);
Preferences prefs;
bool sdReady = false;

uint16_t RGB(uint8_t r, uint8_t g, uint8_t b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }
const uint16_t TEXT = 0xFFFF, MUTED = RGB(170, 160, 195), ACCENT = RGB(120, 230, 220),
               PINK = RGB(255, 140, 190), PANEL_BG = RGB(20, 18, 34), WARN = RGB(255, 190, 90);

// ---------- settings ----------
uint8_t rotation = 1;      // 1 or 3 (which way the board stands)
int volumePct = 45;
int brightness = 70;        // backlight PWM 0..255 (full 255 was too bright)
bool outEsp = false;       // false: PC speakers play the voice, ESP only animates

// ---------- state ----------
enum class St { Idle, Listening, Thinking, Speaking, Offline };
St state = St::Offline;
const char *EMO_NAMES[] = {"neutral", "happy", "sad", "surprised", "thinking", "angry", "cry", "flustered", "wink", "excited"};
constexpr int EMO_COUNT = 10;
int emotion = 0;
volatile int pcMouth = 0;       // 0..255 from PC ('M')
volatile int espMouth = 0;      // 0..255 from the audio actually played here
int micLevel = 0;               // 0..255 ('L')
char subtitle[400] = "";
uint32_t lastHeartbeat = 0, stateSince = 0;

// ---------- sprites (v1.2) ----------
// SD /assistant/: body_NN.spb = idle-loop body frames (full portrait RGB565, premultiplied on black);
// emo_<name>.spe = face rectangle of each author expression + blink/mouth patches.
// Everything is rotated into PHYSICAL layout at load, so a frame is: blend two body frames,
// paste the face rect, paste eye/mouth patches.
enum Patch : uint8_t { P_NONE = 0, P_BLINK1 = 1, P_BLINK2 = 2, P_MOUTH1 = 3, P_MOUTH2 = 4, P_MOUTHO = 5, P_MOUTHE = 6 };
struct PRect { int16_t x, y, w, h; };
struct PhysPatch { uint8_t id; PRect r; uint16_t *px; };
struct Face { PRect r{0, 0, 0, 0}; uint16_t *px = nullptr; PhysPatch patch[8]; int n = 0; };
constexpr int MAX_BODY = 24;
uint16_t *body[MAX_BODY];
int bodyCount = 0;
Face faces[EMO_COUNT];
bool haveSprites = false;

inline void toPhys(int16_t lx, int16_t ly, int16_t &px, int16_t &py) {
  if (rotation == 1) { px = PW - 1 - ly; py = lx; } else { px = ly; py = PH - 1 - lx; }
}
PRect physRect(int16_t x, int16_t y, int16_t w, int16_t h) {
  int16_t ax, ay, bx, by; toPhys(x, y, ax, ay); toPhys(x + w - 1, y + h - 1, bx, by);
  PRect r{0, 0, 0, 0}; r.x = min(ax, bx); r.y = min(ay, by); r.w = abs(bx - ax) + 1; r.h = abs(by - ay) + 1; return r;
}
// Read a logical w*h RGB565 block from the file straight into a physical-layout buffer.
bool readRotated(File &f, int16_t lx, int16_t ly, int16_t w, int16_t h, uint16_t *dst, const PRect &r, uint16_t stride) {
  static uint16_t row[LH];
  for (int16_t y = 0; y < h; ++y) {
    if (f.read((uint8_t *)row, w * 2) != size_t(w * 2)) return false;
    for (int16_t x = 0; x < w; ++x) {
      int16_t px, py; toPhys(lx + x, ly + y, px, py);
      dst[uint32_t(py - r.y) * stride + (px - r.x)] = row[x];
    }
  }
  return true;
}

void freeSprites() {
  for (int i = 0; i < bodyCount; ++i) free(body[i]);
  bodyCount = 0;
  for (Face &fc : faces) { free(fc.px); for (int i = 0; i < fc.n; ++i) free(fc.patch[i].px); fc = Face(); }
}

bool loadFace(int idx) {
  String path = String("/assistant/emo_") + EMO_NAMES[idx] + ".spe";
  File f = SD.open(path.c_str());
  if (!f) return false;
  char magic[4]; uint16_t h[5];
  if (f.read((uint8_t *)magic, 4) != 4 || memcmp(magic, "SPE1", 4) || f.read((uint8_t *)h, 10) != 10) { f.close(); return false; }
  Face &fc = faces[idx];
  fc.r = physRect(h[0], h[1], h[2], h[3]);
  fc.px = (uint16_t *)heap_caps_malloc(size_t(h[2]) * h[3] * 2, MALLOC_CAP_SPIRAM);
  bool ok = fc.px && readRotated(f, h[0], h[1], h[2], h[3], fc.px, fc.r, fc.r.w);
  for (int i = 0; ok && i < h[4] && i < 8; ++i) {
    uint8_t idpad[2]; uint16_t r[4];
    ok = f.read(idpad, 2) == 2 && f.read((uint8_t *)r, 8) == 8;
    if (!ok) break;
    PhysPatch &p = fc.patch[fc.n];
    p.id = idpad[0]; p.r = physRect(r[0], r[1], r[2], r[3]);
    p.px = (uint16_t *)heap_caps_malloc(max<size_t>(size_t(r[2]) * r[3], 1) * 2, MALLOC_CAP_SPIRAM);
    ok = p.px && readRotated(f, r[0], r[1], r[2], r[3], p.px, p.r, p.r.w);
    if (ok) ++fc.n;
  }
  f.close();
  return ok;
}

bool loadBody(int i) {
  char path[32]; snprintf(path, sizeof(path), "/assistant/body_%02d.spb", i);
  File f = SD.open(path);
  if (!f) return false;
  char magic[4]; uint16_t h[2];
  bool ok = f.read((uint8_t *)magic, 4) == 4 && !memcmp(magic, "SPB1", 4) && f.read((uint8_t *)h, 4) == 4 && h[0] == LW && h[1] == LH;
  uint16_t *buf = ok ? (uint16_t *)heap_caps_malloc(PW * PH * 2, MALLOC_CAP_SPIRAM) : nullptr;
  ok = buf && readRotated(f, 0, 0, LW, LH, buf, PRect{0, 0, PW, PH}, PW);
  f.close();
  if (!ok) { free(buf); return false; }
  body[bodyCount++] = buf;
  return true;
}

void loadSprites() {
  freeSprites();
  if (sdReady) {
    while (bodyCount < MAX_BODY && loadBody(bodyCount)) {}
    for (int i = 0; i < EMO_COUNT; ++i) loadFace(i);
  }
  haveSprites = bodyCount > 0 && faces[0].px;
  int nf = 0; for (const Face &fc : faces) nf += fc.px != nullptr;
  Serial.printf("SPRITES body=%d faces=%d/%d %s psram_free=%u\n", bodyCount, nf, EMO_COUNT, haveSprites ? "ok" : "fallback", ESP.getFreePsram());
}

const Face &faceFor(int i) { return faces[i].px ? faces[i] : faces[0]; }

void copyRect(const uint16_t *src, const PRect &r) {  // src is r.w*r.h
  uint16_t *fb = gfx->getFramebuffer();
  for (int16_t y = 0; y < r.h; ++y) memcpy(fb + uint32_t(r.y + y) * PW + r.x, src + uint32_t(y) * r.w, r.w * 2);
}

// Blend two physical full frames into the canvas, two pixels per 32-bit word.
void blendBody(const uint16_t *a, const uint16_t *b, uint8_t alpha) {
  uint32_t *fb = (uint32_t *)gfx->getFramebuffer();
  const uint32_t *pa = (const uint32_t *)a, *pb = (const uint32_t *)b;
  const uint32_t a5 = (alpha + 4) >> 3, n = uint32_t(PW) * PH / 2;
  if (a5 == 0) { memcpy(fb, a, PW * PH * 2); return; }
  if (a5 >= 32) { memcpy(fb, b, PW * PH * 2); return; }
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t x = pa[i], y = pb[i];
    if (x == y) { fb[i] = x; continue; }
    uint32_t out = 0;
    for (int k = 0; k < 2; ++k) {
      const uint16_t g = uint16_t(x >> (16 * k)), f = uint16_t(y >> (16 * k));
      const uint32_t fg = (f | (uint32_t(f) << 16)) & 0x07E0F81F, bg = (g | (uint32_t(g) << 16)) & 0x07E0F81F;
      const uint32_t m = (((fg - bg) * a5 >> 5) + bg) & 0x07E0F81F;
      out |= uint32_t(uint16_t(m | (m >> 16))) << (16 * k);
    }
    fb[i] = out;
  }
}

inline uint16_t blend565(uint16_t f, uint16_t b, uint8_t a) {
  const uint32_t a5 = (a + 4) >> 3;
  uint32_t fg = (f | (uint32_t(f) << 16)) & 0x07E0F81F, bg = (b | (uint32_t(b) << 16)) & 0x07E0F81F;
  const uint32_t r = ((fg - bg) * a5 >> 5) + bg;
  const uint32_t m = r & 0x07E0F81F;
  return uint16_t(m | (m >> 16));
}

// Procedural fallback face on black (no SD sprites yet).
void drawFallbackFace(int eye, int mouth) {
  memset(gfx->getFramebuffer(), 0, PW * PH * 2);
  const int16_t cx = LW / 2, cy = 220;
  const uint16_t c = ACCENT;
  for (int s = -1; s <= 1; s += 2) {
    const int16_t ex = cx + s * 52, ey = cy - 20;
    if (eye == P_BLINK2) gfx->fillRoundRect(ex - 22, ey - 3, 44, 6, 3, c);
    else gfx->fillRoundRect(ex - 20, ey - (eye == P_BLINK1 ? 10 : 26), 40, eye == P_BLINK1 ? 20 : 52, 16, c);
  }
  const int16_t mh = mouth == P_MOUTH2 ? 26 : mouth == P_MOUTH1 ? 12 : mouth ? 20 : 4;
  gfx->fillRoundRect(cx - (mouth == P_MOUTHO ? 14 : 24), cy + 50, mouth == P_MOUTHO ? 28 : 48, mh, 6, PINK);
}

// ---------- audio (ESP speaker) ----------
constexpr size_t RING = AUDIO_RATE * 2 * 6;   // 6 s of s16 mono
uint8_t *ring = nullptr;
volatile size_t rHead = 0, rTail = 0;          // bytes
size_t ringUsed() { return (rHead + RING - rTail) % RING; }

void i2sSetup() {
  i2s_config_t cfg = {};
  cfg.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = AUDIO_RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.dma_buf_count = 6;
  cfg.dma_buf_len = 240;
  cfg.tx_desc_auto_clear = true;
  i2s_driver_install(I2S_NUM_0, &cfg, 0, nullptr);
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE; pins.bck_io_num = PIN_BCLK; pins.ws_io_num = PIN_WS;
  pins.data_out_num = PIN_DOUT; pins.data_in_num = I2S_PIN_NO_CHANGE;
  i2s_set_pin(I2S_NUM_0, &pins);
}

void audioTask(void *) {
  static int16_t frame[240 * 2];
  float gain = 0;
  for (;;) {
    const float v = volumePct / 100.0f, target = v * v;
    int64_t energy = 0;
    for (int i = 0; i < 240; ++i) {
      int16_t s = 0;
      if (ringUsed() >= 2) { s = int16_t(ring[rTail] | (ring[rTail + 1] << 8)); rTail = (rTail + 2) % RING; }
      gain += (target - gain) * 0.003f;
      const int16_t o = int16_t(constrain(int32_t(s * gain), -32767, 32767));
      frame[2 * i] = frame[2 * i + 1] = o;
      energy += int32_t(s) * s;
    }
    const float rms = sqrtf(energy / 240.0f);  // pre-volume: mouth follows the voice, not the knob
    const int lvl = constrain(int(rms / 40), 0, 255);
    espMouth = lvl > espMouth ? lvl : (espMouth * 3 + lvl) / 4;
    size_t w;
    i2s_write(I2S_NUM_0, frame, sizeof(frame), &w, portMAX_DELAY);
  }
}

uint32_t frameUs = 0, flushUs = 0; unsigned fps = 0;

// ---------- serial protocol ----------
void applyBrightness() { ledcWrite(0, brightness); }
void sendCfg() { Serial.printf("CFG out=%s vol=%d rot=%d bri=%d\n", outEsp ? "esp" : "pc", volumePct, rotation, brightness); }

void setState(St s) { if (s != state) { state = s; stateSince = millis(); } }

St parseState(const char *s) {
  if (!strcmp(s, "listening")) return St::Listening;
  if (!strcmp(s, "thinking")) return St::Thinking;
  if (!strcmp(s, "speaking")) return St::Speaking;
  if (!strcmp(s, "offline")) return St::Offline;
  return St::Idle;
}

bool readExact(uint8_t *dst, size_t n, uint32_t timeoutMs) {
  size_t got = 0; const uint32_t until = millis() + timeoutMs;
  while (got < n && int32_t(until - millis()) > 0) { const int k = Serial.read(dst + got, n - got); if (k > 0) got += k; else delay(1); }
  return got == n;
}

void loadAnim(); void closeAnim();
void receiveFile(const char *args) {
  char name[48]; unsigned long size = 0;
  if (sscanf(args, "%47s %lu", name, &size) != 2 || strchr(name, '/') || !sdReady || size > 16 * 1024 * 1024) { Serial.println("FERR args"); return; }
  SD.mkdir("/assistant");
  const bool isAnim = !strcmp(name, "anim.mjp");
  if (isAnim) closeAnim();
  String path = String("/assistant/") + name;
  String tmp = path + ".part";
  SD.remove(tmp.c_str());
  File f = SD.open(tmp.c_str(), FILE_WRITE);
  if (!f) { Serial.println("FERR open"); return; }
  Serial.println("FREADY");
  static uint8_t buf[4096];
  uint32_t crc = 0; size_t done = 0;
  while (done < size) {
    const size_t n = min<size_t>(sizeof(buf), size - done);
    if (!readExact(buf, n, 5000)) { f.close(); SD.remove(tmp.c_str()); Serial.println("FERR timeout"); return; }
    f.write(buf, n); crc = esp_rom_crc32_le(crc, buf, n); done += n;
    if (done % 16384 == 0 || done == size) Serial.printf("FACK %u\n", unsigned(done));
  }
  f.close();
  SD.remove(path.c_str());
  SD.rename(tmp.c_str(), path.c_str());
  Serial.printf("FDONE %08lx\n", (unsigned long)crc);
  if (isAnim) loadAnim();
}

void receiveAudio(const char *args) {
  const size_t n = strtoul(args, nullptr, 10);
  static uint8_t buf[4096];
  size_t done = 0;
  while (done < n) {
    const size_t k = min<size_t>(sizeof(buf), n - done);
    if (!readExact(buf, k, 2000)) break;
    for (size_t i = 0; i < k; ++i) {
      if (ringUsed() >= RING - 2) break;  // full: drop (PC paces with AOK)
      ring[rHead] = buf[i]; rHead = (rHead + 1) % RING;
    }
    done += k;
  }
  Serial.printf("AOK %u\n", unsigned(RING - ringUsed()));
}

uint32_t loopsPerSec = 0;   // main loop passes per second (touch is polled once per pass)
char outfitLabel[24] = "Beyaz";   // set by the PC ('K <name>'); the live face changes the outfit
extern bool settingsOpen; void drawSettings(); void drawTopBar(uint32_t now); void drawSubtitle();
// ---------- live JPEG stream (v1.3) ----------
// 'J <len>\n<jpeg>': a 272x480 portrait JPEG rendered on the PC. While frames keep arriving
// (<600 ms apart) they replace the sprite character; the ESP answers 'JOK <decode_us> <frame_us>'
// so the PC can pace itself and measure the real throughput.
uint8_t *jpgBuf = nullptr; uint32_t streamAt = 0, streamFrames = 0;
JPEGDEC jpeg;
bool jpegLandscape = false;  // 480x272 frame = physical orientation, else 272x480 portrait
bool jpegFlip = false;       // landscape frame made for the other rotation: turn it 180°
// JPEGDEC hands out MCU blocks of little-endian RGB565 (logical portrait); write them rotated
// straight into the physical landscape framebuffer.
int jpegDraw(JPEGDRAW *d) {
  uint16_t *fb = gfx->getFramebuffer();
  const uint16_t *src = d->pPixels;
  if (jpegLandscape && jpegFlip) {
    for (int y = 0; y < d->iHeight && d->y + y < PH; ++y) {
      uint16_t *row = fb + (PH - 1 - (d->y + y)) * PW; const uint16_t *sr = src + y * d->iWidth;
      for (int x = 0; x < d->iWidth && d->x + x < PW; ++x) row[PW - 1 - (d->x + x)] = sr[x];
    }
    return 1;
  }
  if (jpegLandscape) {   // already physical 480x272 (PC rotated it): plain row copies
    const int w = min<int>(d->iWidth, PW - d->x);
    for (int y = 0; y < d->iHeight && d->y + y < PH; ++y) memcpy(fb + (d->y + y) * PW + d->x, src + y * d->iWidth, w * 2);
    return 1;
  }
  for (int y = 0; y < d->iHeight; ++y) {
    const int ly = d->y + y; if (ly >= LH) break;
    for (int x = 0; x < d->iWidth; ++x) {
      const int lx = d->x + x; if (lx >= LW) continue;
      const uint16_t c = src[y * d->iWidth + x];
      if (rotation == 1) fb[lx * PW + (PW - 1 - ly)] = c; else fb[(PH - 1 - lx) * PW + ly] = c;
    }
  }
  return 1;
}
void receiveJpeg(const char *args) {
  const size_t n = strtoul(args, nullptr, 10);
  constexpr size_t MAXJ = 96 * 1024;
  if (!jpgBuf) jpgBuf = (uint8_t *)heap_caps_malloc(MAXJ, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!jpgBuf || n == 0 || n > MAXJ) { Serial.println("JERR size"); return; }
  if (!readExact(jpgBuf, n, 2000)) { Serial.println("JERR timeout"); return; }
  const uint32_t t0 = micros();
  if (!jpeg.openRAM(jpgBuf, n, jpegDraw)) { Serial.println("JERR open"); return; }
  jpeg.setPixelType(RGB565_LITTLE_ENDIAN);
  jpegLandscape = jpeg.getWidth() == PW && jpeg.getHeight() == PH; jpegFlip = false;
  const int ok = jpeg.decode(0, 0, 0);
  jpeg.close();
  if (!ok) { Serial.println("JERR decode"); return; }
  const uint32_t t1 = micros();
  // the same UI layer as the sprite/SD modes: status bar, subtitles, settings
  const uint32_t now = millis();
  gfx->setRotation(rotation);
  drawTopBar(now);
  if (state == St::Speaking || (state == St::Idle && now - stateSince < 8000)) drawSubtitle();
  if (settingsOpen) drawSettings();
  gfx->flush();
  streamAt = now; ++streamFrames;
  Serial.printf("JOK %lu %lu\n", (unsigned long)(t1 - t0), (unsigned long)(micros() - t0));
}

// ---------- SD character loop (v1.4) ----------
// /assistant/anim.mjp (pc/pack_anim.py): pre-rendered 480x272 JPEG loop the ESP plays on its own,
// replacing the sprite character. Header: 'MJP1', u16 fps, u16 count, u8 rot, 3 pad, u32 offsets[count+1].
File animFile; bool haveAnim = false; uint16_t animFps = 0, animCount = 0; uint8_t animRot = 3;
uint32_t *animOffs = nullptr; int32_t lastAnimIdx = -1;
// MJP2: state loops (idle, listen, think, speak); MJP1: one loop for everything
enum { SEG_IDLE, SEG_LISTEN, SEG_THINK, SEG_SPEAK, SEG_N };
uint16_t segStart[SEG_N], segLen[SEG_N]; int curSeg = -1; uint32_t segAt = 0;
void closeAnim() { haveAnim = false; if (animFile) animFile.close(); }
void loadAnim() {
  closeAnim();
  if (!sdReady || !SD.exists("/assistant/anim.mjp")) return;
  animFile = SD.open("/assistant/anim.mjp", FILE_READ);
  uint8_t h[12];
  if (!animFile || animFile.read(h, 12) != 12 || (memcmp(h, "MJP1", 4) && memcmp(h, "MJP2", 4))) { closeAnim(); return; }
  animFps = h[4] | (h[5] << 8); animCount = h[6] | (h[7] << 8); animRot = h[8];
  for (int i = 0; i < SEG_N; ++i) { segStart[i] = 0; segLen[i] = animCount; }
  if (h[3] == '2') {
    const char *names[SEG_N] = {"idle", "listen", "think", "speak"};
    for (int k = 0; k < h[9]; ++k) {
      uint8_t e[12]; if (animFile.read(e, 12) != 12) { closeAnim(); return; }
      for (int i = 0; i < SEG_N; ++i) if (!strncmp((const char *)e, names[i], 8)) { segStart[i] = e[8] | (e[9] << 8); segLen[i] = e[10] | (e[11] << 8); }
    }
    for (int i = 1; i < SEG_N; ++i) if (!segLen[i]) { segStart[i] = segStart[SEG_IDLE]; segLen[i] = segLen[SEG_IDLE]; }
  }
  curSeg = -1;
  if (animOffs) heap_caps_free(animOffs);
  animOffs = (uint32_t *)heap_caps_malloc(4 * (animCount + 1), MALLOC_CAP_SPIRAM);
  if (!jpgBuf) jpgBuf = (uint8_t *)heap_caps_malloc(96 * 1024, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!animOffs || !jpgBuf || !animFps || !animCount ||
      animFile.read((uint8_t *)animOffs, 4 * (animCount + 1)) != int(4 * (animCount + 1))) { closeAnim(); return; }
  haveAnim = true; lastAnimIdx = -1;
  Serial.printf("ANIM %u frames %u fps rot %u seg %u/%u/%u/%u\n", animCount, animFps, animRot, segLen[0], segLen[1], segLen[2], segLen[3]);
}
bool drawAnimFrame(uint32_t idx) {
  const uint32_t len = animOffs[idx + 1] - animOffs[idx];
  if (len == 0 || len > 96 * 1024) return false;
  if (!animFile.seek(animOffs[idx]) || animFile.read(jpgBuf, len) != int(len)) return false;
  if (!jpeg.openRAM(jpgBuf, len, jpegDraw)) return false;
  jpeg.setPixelType(RGB565_LITTLE_ENDIAN);
  jpegLandscape = jpeg.getWidth() == PW && jpeg.getHeight() == PH;
  jpegFlip = jpegLandscape && animRot != rotation;
  const int ok = jpeg.decode(0, 0, 0);
  jpeg.close();
  return ok;
}

bool isNum(const char *a) { if (!*a) return false; for (; *a; ++a) if (*a < '0' || *a > '9') return false; return true; }
void handleLine(char *line) {
  const char c = line[0];
  char *arg = line[1] == ' ' ? line + 2 : line + 1;
  if (strchr("VBRML", c) && !isNum(arg)) return;      // e.g. 'V', 'B': never act on garbage
  if ((c == 'D' || c == 'P' || c == 'X' || c == 'H' || c == '?') && line[1]) return;   // bare commands only
  switch (c) {
    case 'H': lastHeartbeat = millis(); if (state == St::Offline) setState(St::Idle); break;
    case 'S': setState(parseState(arg)); if (state != St::Speaking && state != St::Thinking) pcMouth = 0; break;
    case 'E': for (int i = 0; i < EMO_COUNT; ++i) if (!strcmp(arg, EMO_NAMES[i])) emotion = i; break;
    case 'M': pcMouth = constrain(atoi(arg), 0, 255); break;
    case 'L': micLevel = constrain(atoi(arg), 0, 255); break;
    case 'T': strlcpy(subtitle, arg, sizeof(subtitle)); break;
    case 'K': strlcpy(outfitLabel, arg, sizeof(outfitLabel)); break;
    case 'G': if (isNum(arg)) settingsOpen = atoi(arg) != 0; break;   // open/close the settings menu (tests)
    case 'V': if (strlen(arg) > 3) break; volumePct = constrain(atoi(arg), 0, 100); prefs.putInt("vol", volumePct); sendCfg(); break;
    case 'O': if (!strcmp(arg, "esp") || !strcmp(arg, "pc")) { outEsp = arg[0] == 'e'; prefs.putBool("outEsp", outEsp); sendCfg(); } break;
    case 'R': if (strcmp(arg, "1") && strcmp(arg, "3")) break; rotation = atoi(arg) == 3 ? 3 : 1; prefs.putUChar("rot", rotation); gfx->setRotation(rotation); loadSprites(); sendCfg(); break;
    case 'B': if (strlen(arg) > 3) break; brightness = constrain(atoi(arg), 5, 255); prefs.putInt("bri", brightness); applyBrightness(); sendCfg(); break;
    case 'F': receiveFile(arg); break;
    case 'A': receiveAudio(arg); break;
    case 'J': receiveJpeg(arg); lastHeartbeat = millis(); if (state == St::Offline) setState(St::Idle); break;
    case 'X': rHead = rTail; break;  // flush ESP audio (barge-in)
    case 'P': loadSprites(); loadAnim(); break;
    case 'D':  // screenshot: raw physical RGB565 frame
      Serial.printf("FRAME %u\n", unsigned(PW * PH * 2));
      Serial.write((uint8_t *)gfx->getFramebuffer(), PW * PH * 2);
      Serial.println("\nFRAME_END");
      break;
    case '?': Serial.printf("STATUS loops=%lu anim=%d jframes=%lu state=%d emo=%s sprites=%d ring=%u heap=%u psram=%u frame_us=%lu flush_us=%lu fps=%u\n", (unsigned long)loopsPerSec, int(haveAnim), (unsigned long)streamFrames, int(state), EMO_NAMES[emotion], haveSprites, unsigned(ringUsed()), ESP.getFreeHeap(), ESP.getFreePsram(), frameUs, flushUs, fps); sendCfg(); break;
  }
}

void pollSerial() {
  static char line[512]; static size_t len = 0; static bool dirty = false;
  while (Serial.available()) {
    const int ch = Serial.read();
    if (ch == '\n') {
      line[len] = 0;
      const bool frame = len && !dirty && line[0] == 'J';
      if (len && !dirty) handleLine(line);
      len = 0; dirty = false;
      // one live frame per loop pass: the PC always has the next frame queued, and without this break
      // touch / BOOT were never polled once the stream got fast (taps lost -> no listening, no talking)
      if (frame || Serial.available() == 0) break;
    }
    else if (ch == '\r') {}
    else if (ch < 32 || ch > 126 || len >= sizeof(line) - 1) dirty = true;   // binary noise: drop the whole line
    else line[len++] = char(ch);
  }
}

// ---------- touch ----------
bool settingsOpen = false;  // (declared above for the JPEG stream)
bool down = false; uint32_t downAt = 0; int16_t downX = 0, downY = 0; bool longFired = false;

void toLogical(int16_t px, int16_t py, int16_t &lx, int16_t &ly) {
  if (rotation == 1) { lx = py; ly = PW - 1 - px; } else { lx = PH - 1 - py; ly = px; }
}

struct Btn { int16_t x, y, w, h; const char *label; };
Btn settingsBtns[] = {{16, 140, 70, 52, "-"}, {186, 140, 70, 52, "+"}, {16, 226, 70, 52, "-"}, {186, 226, 70, 52, "+"},
                      {16, 290, 240, 40, ""}, {16, 336, 240, 40, ""}, {16, 382, 240, 40, "Dondur"}, {16, 428, 240, 34, "Kapat"}};
constexpr int N_BTN = 8;

void settingsTap(int16_t x, int16_t y) {
  for (int i = 0; i < N_BTN; ++i) {
    const Btn &b = settingsBtns[i];
    if (x < b.x || x >= b.x + b.w || y < b.y || y >= b.y + b.h) continue;
    if (i == 0) volumePct = max(0, volumePct - 5);
    if (i == 1) volumePct = min(100, volumePct + 5);
    if (i == 2) { brightness = max(5, brightness - 15); applyBrightness(); }
    if (i == 3) { brightness = min(255, brightness + 15); applyBrightness(); }
    if (i == 4) outEsp = !outEsp;
    if (i == 5) Serial.println("OUTFIT");   // PC picks the next outfit and answers with 'K <name>'
    if (i == 6) { rotation = rotation == 1 ? 3 : 1; gfx->setRotation(rotation); loadSprites(); }
    if (i == 7) settingsOpen = false;
    prefs.putInt("vol", volumePct); prefs.putBool("outEsp", outEsp); prefs.putUChar("rot", rotation); prefs.putInt("bri", brightness);
    sendCfg();
  }
}

void pollTouch() {
  static uint32_t last = 0;
  if (millis() - last < 12) return;
  last = millis();
  const int8_t s = touch.readSample();
  if (s < 0) return;
  if (s == 0) {
    if (down && !longFired && millis() - downAt < 600) {
      if (settingsOpen) settingsTap(downX, downY); else Serial.println("TAP");
    }
    down = false; return;
  }
  const TP_Point p = touch.getPoint(0);
  if (p.x < 0 || p.x >= PW || p.y < 0 || p.y >= PH) return;
  if (!down) { down = true; longFired = false; downAt = millis(); toLogical(p.x, p.y, downX, downY); }
  else if (!longFired && millis() - downAt > 800 && !settingsOpen) { longFired = true; settingsOpen = true; }
}

// ---------- rendering ----------
void textCentered(const char *t, int16_t cx, int16_t y, uint8_t size, uint16_t color) {
  gfx->setTextSize(size); gfx->setTextColor(color);
  gfx->setCursor(cx - int16_t(strlen(t)) * 3 * size, y); gfx->print(t);
}

void shadowText(const char *t, int16_t x, int16_t y, uint8_t size, uint16_t color) {
  gfx->setTextSize(size);
  gfx->setTextColor(0x0000);
  for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) if (dx || dy) { gfx->setCursor(x + dx, y + dy); gfx->print(t); }
  gfx->setTextColor(color); gfx->setCursor(x, y); gfx->print(t);
}

void drawSubtitle() {
  if (!subtitle[0]) return;
  constexpr int cols = 20, maxLines = 4;
  char lines[maxLines][cols + 1]; int nl = 0;
  const char *p = subtitle;
  while (*p && nl < 32) {
    while (*p == ' ') ++p;
    if (!*p) break;
    int len = int(strlen(p)) < cols ? int(strlen(p)) : cols;
    if (int(strlen(p)) > cols) { int cut = len; while (cut > 0 && p[cut] != ' ') --cut; if (cut > 0) len = cut; }
    if (nl >= maxLines) { memmove(lines, lines + 1, sizeof(lines[0]) * (maxLines - 1)); nl = maxLines - 1; }
    memcpy(lines[nl], p, len); lines[nl][len] = 0; ++nl; p += len;
  }
  const int16_t h = nl * 20 + 14, y0 = LH - h - 6;
  gfx->fillRoundRect(6, y0, LW - 12, h, 12, 0x0000);
  gfx->drawRoundRect(6, y0, LW - 12, h, 12, RGB(60, 55, 90));
  for (int i = 0; i < nl; ++i) { gfx->setTextSize(2); gfx->setTextColor(TEXT); gfx->setCursor(16, y0 + 8 + i * 20); gfx->print(lines[i]); }
}

void drawTopBar(uint32_t now) {
  const char *label = state == St::Listening ? "Dinliyorum" : state == St::Thinking ? "Dusunuyorum" :
                      state == St::Speaking ? "" : state == St::Offline ? "PC bagli degil" : "";
  const uint16_t col = state == St::Listening ? ACCENT : state == St::Thinking ? WARN : MUTED;
  if (label[0]) { gfx->fillCircle(14, 16, 5 + (state == St::Listening ? (micLevel >> 6) : 0), col); shadowText(label, 26, 9, 2, col); }
  if (state == St::Thinking) for (int i = 0; i < 3; ++i) {
    const float ph = (now / 180.0f) - i * 0.9f;
    gfx->fillCircle(LW / 2 - 24 + i * 24, 455 - int(6 * max(0.0f, sinf(ph))), 6, WARN);
  }
  if (state == St::Listening) {
    const uint16_t c = blend565(ACCENT, 0x0000, 60 + micLevel * 3 / 4);
    for (int k = 0; k < 3; ++k) gfx->drawRoundRect(k, k, LW - 2 * k, LH - 2 * k, 18, c);
  }
}

void drawSettings() {
  gfx->fillRoundRect(8, 80, LW - 16, 388, 18, PANEL_BG);
  gfx->drawRoundRect(8, 80, LW - 16, 388, 18, RGB(90, 80, 140));
  textCentered("Ayarlar", LW / 2, 92, 2, TEXT);
  textCentered("Ses", LW / 2, 122, 1, MUTED);
  textCentered("Parlaklik", LW / 2, 208, 1, MUTED);
  for (int i = 0; i < N_BTN; ++i) {
    const Btn &b = settingsBtns[i];
    gfx->fillRoundRect(b.x, b.y, b.w, b.h, 12, RGB(44, 38, 72));
    char ob[40]; snprintf(ob, sizeof(ob), "Kiyafet: %s", outfitLabel);
    const char *t = i == 4 ? (outEsp ? "Cikis: ESP hoparlor" : "Cikis: PC") : i == 5 ? ob : b.label;
    textCentered(t, b.x + b.w / 2, b.y + b.h / 2 - 8, i < 4 ? 3 : 2, TEXT);
  }
  char v[16];
  snprintf(v, sizeof(v), "%d%%", volumePct); textCentered(v, LW / 2, 154, 3, ACCENT);
  snprintf(v, sizeof(v), "%d%%", brightness * 100 / 255); textCentered(v, LW / 2, 240, 3, ACCENT);
}

uint32_t nextBlink = 0, blinkStart = 0;
int mouthShape = P_MOUTH2; uint32_t mouthShapeAt = 0;
int shownEmo = 0, fadeFrom = -1; uint32_t fadeAt = 0;
constexpr uint32_t FADE_MS = 260, LOOP_MS = 4000;
uint16_t *faceMix = nullptr;  // scratch for the face cross-fade

void pasteFace(int emo, int eye, int mouth, uint32_t now) {
  const Face &to = faceFor(emo);
  if (!to.px) return;
  if (fadeFrom >= 0 && now - fadeAt < FADE_MS && faceFor(fadeFrom).px) {
    const Face &from = faceFor(fadeFrom);
    const float t = (now - fadeAt) / float(FADE_MS), e = t * t * (3 - 2 * t);
    const uint32_t a5 = uint32_t(32 * e), n = uint32_t(to.r.w) * to.r.h;
    if (!faceMix) faceMix = (uint16_t *)heap_caps_malloc(n * 2 + 64, MALLOC_CAP_INTERNAL);
    for (uint32_t i = 0; i < n; ++i) {
      const uint16_t f = to.px[i], g = from.px[i];
      const uint32_t fg = (f | (uint32_t(f) << 16)) & 0x07E0F81F, bg = (g | (uint32_t(g) << 16)) & 0x07E0F81F;
      const uint32_t m = (((fg - bg) * a5 >> 5) + bg) & 0x07E0F81F;
      faceMix[i] = uint16_t(m | (m >> 16));
    }
    copyRect(faceMix, to.r);
    return;  // no blink/mouth patches mid-fade
  }
  fadeFrom = -1;
  copyRect(to.px, to.r);
  for (int k = 0; k < to.n; ++k) if (to.patch[k].id == eye || to.patch[k].id == mouth) copyRect(to.patch[k].px, to.patch[k].r);
}

// Always animated: the idle body loop runs continuously, interpolated between keyframes.
void renderFrame() {
  const uint32_t now = millis();
  int eye = 0;
  if (state == St::Offline) eye = P_BLINK2;
  else {
    if (now >= nextBlink) { blinkStart = now; nextBlink = now + 2200 + esp_random() % 3800; }
    const uint32_t b = now - blinkStart;
    eye = b < 45 ? P_BLINK1 : b < 120 ? P_BLINK2 : b < 170 ? P_BLINK1 : 0;
  }
  const int lvl = outEsp ? espMouth : pcMouth;
  int mouth = 0;
  if (lvl > 110) {
    if (now - mouthShapeAt > 140) { mouthShapeAt = now; const uint32_t r = esp_random() % 10; mouthShape = r < 6 ? P_MOUTH2 : r < 8 ? P_MOUTHO : P_MOUTHE; }
    mouth = mouthShape;
  } else if (lvl > 28) mouth = P_MOUTH1;
  if (emotion != shownEmo) { fadeFrom = shownEmo; fadeAt = now; shownEmo = emotion; }
  const uint32_t t0 = micros();
  gfx->setRotation(rotation);
  if (haveAnim) {
    const int seg = state == St::Listening ? SEG_LISTEN : state == St::Thinking ? SEG_THINK : state == St::Speaking ? SEG_SPEAK : SEG_IDLE;
    if (seg != curSeg) { curSeg = seg; segAt = now; }   // each state loop starts from its first frame
    const int32_t idx = segStart[seg] + int32_t((uint64_t(now - segAt) * animFps / 1000) % max<uint16_t>(1, segLen[seg]));
    static uint32_t lastSig = 0;
    const uint32_t sig = esp_rom_crc32_le(uint32_t(state) * 31 + settingsOpen * 7 + uint32_t(rotation), (const uint8_t *)subtitle, strlen(subtitle));
    const bool live = state == St::Listening || state == St::Thinking || settingsOpen;
    if (idx == lastAnimIdx && sig == lastSig && !live) return;   // nothing changed: keep the last frame
    lastAnimIdx = idx; lastSig = sig;
    if (!drawAnimFrame(idx)) { closeAnim(); return; }
  } else if (haveSprites) {
    // Slower breathing while sleeping (offline).
    const uint32_t loop = state == St::Offline ? LOOP_MS * 2 : LOOP_MS;
    const float pos = float(now % loop) / loop * bodyCount;
    const int i = int(pos) % bodyCount, j = (i + 1) % bodyCount;
    blendBody(body[i], body[j], uint8_t((pos - int(pos)) * 255));
    pasteFace(emotion, eye, mouth, now);
  } else drawFallbackFace(eye, mouth);
  drawTopBar(now);
  if (state == St::Offline) textCentered("assistant.py'yi baslat", LW / 2, 455, 1, MUTED);
  if (state == St::Speaking || (state == St::Idle && now - stateSince < 8000)) drawSubtitle();
  if (settingsOpen) drawSettings();
  const uint32_t t1 = micros();
  gfx->flush();
  frameUs = micros() - t0; flushUs = micros() - t1;
  static uint32_t fpsAt = 0; static unsigned frames = 0;
  ++frames;
  if (now - fpsAt >= 1000) { fps = frames; frames = 0; fpsAt = now; }
}
}  // namespace

void setup() {
  Serial.setRxBufferSize(16384);
  Serial.begin(115200);
  pinMode(PIN_BOOT, INPUT_PULLUP);
  prefs.begin("assist", false);
  rotation = prefs.getUChar("rot", 1); volumePct = prefs.getInt("vol", 45); outEsp = prefs.getBool("outEsp", false);
  brightness = prefs.getInt("bri", 70);
  ring = (uint8_t *)heap_caps_malloc(RING, MALLOC_CAP_SPIRAM);
  i2sSetup();
  xTaskCreatePinnedToCore(audioTask, "audio", 4096, nullptr, 5, nullptr, 0);
  if (gfx->begin()) static_cast<Arduino_ESP32QSPI *>(bus)->setClock(40000000);
  ledcSetup(0, 5000, 8); ledcAttachPin(PIN_BACKLIGHT, 0); applyBrightness();
  pinMode(3, INPUT_PULLUP);
  pinMode(38, OUTPUT); digitalWrite(38, LOW); delay(200); digitalWrite(38, HIGH); delay(200);
  touch.init(); Wire.setClock(400000); Wire.setTimeOut(10);
  sdSpi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  sdReady = SD.begin(SD_CS, sdSpi, 20000000, "/sd", 3);
  gfx->setRotation(rotation);
  loadSprites();
  loadAnim();
  Serial.printf("READY assistant_v1.8 sd=%d anim=%d reset=%d\n", sdReady, haveAnim, int(esp_reset_reason()));   // 1 power-on, 4 panic, 5 int-wdt, 6 task-wdt, 7 wdt, 9 brownout, 3 sw
  sendCfg();
}

void loop() {
  static uint32_t loopCount = 0, loopAt = 0;
  if (++loopCount, millis() - loopAt >= 1000) { loopsPerSec = loopCount; loopCount = 0; loopAt = millis(); }
  static bool bootWas = false;
  static uint32_t lastFrame = 0;
  pollSerial();
  pollTouch();
  const bool boot = digitalRead(PIN_BOOT) == LOW;
  if (boot && !bootWas) Serial.println("TAP");  // BOOT = talk button
  bootWas = boot;
  if (state != St::Offline && millis() - lastHeartbeat > 3000) { setState(St::Offline); subtitle[0] = 0; }
  const bool streaming = streamAt && millis() - streamAt < 600;
  if (!streaming && millis() - lastFrame >= 16) { lastFrame = millis(); renderFrame(); }  // up to ~60 fps, only on change
  delay(1);
}
