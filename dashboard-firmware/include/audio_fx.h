#pragma once
// v2.5 speaker (Kaan 2026-11-26): UI and notification sounds on the P7 "Speak" connector.
// NS4168 mono I2S amp; pins as in ../speaker_test (xiaozhi-esp32 PR #2272 + the board
// schematic "Audio" block): BCLK GPIO42, LRCLK GPIO2, DIN GPIO41. Sounds are synthesised
// on the fly (no files). Included from main.cpp before dashboard_ui.h.
// Only real user input (touch, BOOT) and real events (bridge notification, pomodoro end,
// battery) make sound; serial test commands are silent.
#include <driver/i2s.h>
#include <math.h>

enum SoundId : uint8_t { SND_CLICK, SND_PAGE, SND_ON, SND_OFF, SND_NOTIFY, SND_TIMER, SND_LOW_BAT, SND_FULL, SND_GLUG, SND_AHH, SND_COUNT };
constexpr const char *SOUND_TONE_NAMES[] = {"chime", "ping", "terminal", "soft"};
constexpr uint8_t SOUND_TONES = sizeof(SOUND_TONE_NAMES) / sizeof(SOUND_TONE_NAMES[0]);

struct SoundSettings { uint8_t volume = 35; bool ui = true, notify = true, nightMute = true; uint8_t tone = 0; };
SoundSettings sound;
Preferences soundPrefs;
bool nightNow();  // clock_page.h night mode (defined in main.cpp)

namespace snd {
constexpr i2s_port_t PORT = I2S_NUM_0;
constexpr int PIN_BCLK = 42, PIN_WS = 2, PIN_DOUT = 41;
constexpr uint32_t RATE = 24000;
constexpr uint16_t CHUNK = 192;  // 8 ms per i2s_write
// hz 0 = rest; shape 0 sine, 1 +3rd harmonic (brighter), 2 "aah" voice (v2.6.2); hzEnd = glide target (0 = none)
struct Note { uint16_t hz, ms; uint8_t level, shape; uint16_t hzEnd; };
struct Request { uint8_t id, tone; float gain; };

const Note CLICK[] = {{2400, 16, 55, 0}};
const Note PAGE[] = {{1320, 26, 50, 0}, {1760, 36, 50, 0}};
const Note ON[] = {{988, 40, 65, 0}, {1319, 70, 65, 0}};
const Note OFF[] = {{1319, 40, 65, 0}, {988, 70, 65, 0}};
const Note TIMER[] = {{1568, 120, 100, 0}, {0, 70, 0, 0}, {1568, 120, 100, 0}, {0, 70, 0, 0}, {2093, 300, 100, 0}};
const Note LOW_BAT[] = {{880, 140, 100, 1}, {659, 140, 100, 1}, {440, 300, 100, 1}};
const Note FULL[] = {{523, 90, 90, 0}, {659, 90, 90, 0}, {784, 90, 90, 0}, {1047, 260, 90, 0}};
// v2.6.2 (Kaan 2026-11-26): the Claude mascot's sips sound like "glug" (two rising water
// bubbles) and the end of drinking like a relieved "ahh" (falling voice with an /a/ vowel).
const Note GLUG[] = {{170, 75, 95, 0, 520}, {0, 35, 0, 0, 0}, {150, 90, 85, 0, 430}};
const Note AHH[] = {{190, 620, 90, 2, 135}};
const Note TONE_CHIME[] = {{1047, 110, 100, 0}, {1319, 110, 100, 0}, {1568, 280, 100, 0}};
const Note TONE_PING[] = {{1760, 450, 100, 1}};
const Note TONE_TERM[] = {{1000, 70, 85, 1}, {0, 60, 0, 0}, {1000, 70, 85, 1}};
const Note TONE_SOFT[] = {{659, 170, 100, 0}, {880, 300, 100, 0}};
struct Seq { const Note *notes; uint8_t count; };
#define SEQ(a) Seq{a, uint8_t(sizeof(a) / sizeof(a[0]))}
const Seq TONES[SOUND_TONES] = {SEQ(TONE_CHIME), SEQ(TONE_PING), SEQ(TONE_TERM), SEQ(TONE_SOFT)};
Seq sequenceFor(uint8_t id, uint8_t tone) {
  switch (id) {
    case SND_CLICK: return SEQ(CLICK);
    case SND_PAGE: return SEQ(PAGE);
    case SND_ON: return SEQ(ON);
    case SND_OFF: return SEQ(OFF);
    case SND_TIMER: return SEQ(TIMER);
    case SND_LOW_BAT: return SEQ(LOW_BAT);
    case SND_FULL: return SEQ(FULL);
    case SND_GLUG: return SEQ(GLUG);
    case SND_AHH: return SEQ(AHH);
    default: return TONES[tone % SOUND_TONES];
  }
}
#undef SEQ

QueueHandle_t queue = nullptr;
volatile uint32_t played = 0;  // finished sounds (serial 'n?' for silent tests)
uint32_t lastClickMs = 0;
float sine[256];

float voiceGain[10];  // per-harmonic weights for shape 2, set at note start
void voiceSetup(float f0) {  // /a/ vowel: formants near 750 Hz and 1200 Hz
  float sum = 0;
  for (uint8_t k = 1; k <= 10; ++k) {
    const float f = f0 * k, a = (f - 750.0f) / 260.0f, b = (f - 1200.0f) / 320.0f;
    voiceGain[k - 1] = (expf(-a * a) + 0.6f * expf(-b * b) + 0.08f) / k;
    sum += voiceGain[k - 1];
  }
  for (float &g : voiceGain) g /= sum;
}
float wave(float phase, uint8_t shape) {  // phase 0..1
  if (shape == 2) {
    float v = 0;
    for (uint8_t k = 1; k <= 10; ++k) v += voiceGain[k - 1] * sine[uint32_t(phase * 256.0f * k) & 255];
    return v * 1.6f;
  }
  const float s = sine[uint32_t(phase * 256.0f) & 255];
  return shape ? 0.8f * s + 0.25f * sine[uint32_t(phase * 768.0f) & 255] : s;
}

// Blocks on the queue while idle; the DMA then outputs zeros (tx_desc_auto_clear),
// so the amp input never floats and the CPU does nothing.
void task(void *) {
  static int16_t frame[CHUNK * 2];
  for (;;) {
    Request req;
    if (xQueueReceive(queue, &req, portMAX_DELAY) != pdTRUE) continue;
    Seq seq = sequenceFor(req.id, req.tone);
    for (uint8_t n = 0; n < seq.count; ++n) {
      const Note note = seq.notes[n];
      const uint32_t len = RATE * note.ms / 1000, attack = RATE * 3 / 1000;
      float phase = 0;
      const float amp = req.gain * note.level / 100.0f;
      if (note.shape == 2) voiceSetup(note.hz);
      for (uint32_t pos = 0; pos < len;) {
        // A newer request (e.g. fast taps) cuts the current sound short.
        if (uxQueueMessagesWaiting(queue)) { n = seq.count; break; }
        const uint16_t count = min<uint32_t>(CHUNK, len - pos);
        for (uint16_t i = 0; i < count; ++i, ++pos) {
          float v = 0;
          if (note.hz) {
            const float x = float(pos) / len, tail = 1.0f - x;
            // Voice: soft swell and fade (sin of pi*x); others: 3 ms attack, quadratic decay.
            const float env = note.shape == 2 ? sine[uint32_t(x * 128.0f) & 255] * (0.6f + 0.4f * tail)
                              : (pos < attack ? float(pos) / attack : 1.0f) * tail * tail;
            const float hz = note.hzEnd ? note.hz + (float(note.hzEnd) - note.hz) * x : note.hz;
            v = wave(phase, note.shape) * env * amp;
            phase += hz / RATE; if (phase >= 1.0f) phase -= 1.0f;
          }
          frame[2 * i] = frame[2 * i + 1] = int16_t(v * 16000.0f);
        }
        size_t written = 0;
        i2s_write(PORT, frame, count * 4, &written, portMAX_DELAY);
      }
    }
    // Short silence so the last DMA buffers end on zero, then idle.
    memset(frame, 0, sizeof(frame));
    size_t written = 0;
    i2s_write(PORT, frame, sizeof(frame), &written, portMAX_DELAY);
    ++played;
  }
}
}  // namespace snd

void soundSave() {
  soundPrefs.putUChar("vol", sound.volume); soundPrefs.putBool("ui", sound.ui);
  soundPrefs.putBool("ntf", sound.notify); soundPrefs.putBool("nm", sound.nightMute);
  soundPrefs.putUChar("tone", sound.tone);
}

void beginSound() {
  soundPrefs.begin("sound", false);
  sound.volume = min<uint8_t>(soundPrefs.getUChar("vol", sound.volume), 100);
  sound.ui = soundPrefs.getBool("ui", sound.ui);
  sound.notify = soundPrefs.getBool("ntf", sound.notify);
  sound.nightMute = soundPrefs.getBool("nm", sound.nightMute);
  sound.tone = soundPrefs.getUChar("tone", sound.tone) % SOUND_TONES;
  for (int i = 0; i < 256; ++i) snd::sine[i] = sinf(i * 2.0f * float(M_PI) / 256.0f);
  i2s_config_t cfg = {};
  cfg.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = snd::RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;  // same sample in both slots (amp slot unknown)
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.dma_buf_count = 4;
  cfg.dma_buf_len = snd::CHUNK;
  cfg.tx_desc_auto_clear = true;  // underrun -> zeros, never stale audio
  if (i2s_driver_install(snd::PORT, &cfg, 0, nullptr) != ESP_OK) { Serial.println("SOUND i2s install failed"); return; }
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = snd::PIN_BCLK;
  pins.ws_io_num = snd::PIN_WS;
  pins.data_out_num = snd::PIN_DOUT;
  pins.data_in_num = I2S_PIN_NO_CHANGE;
  i2s_set_pin(snd::PORT, &pins);
  i2s_zero_dma_buffer(snd::PORT);
  snd::queue = xQueueCreate(2, sizeof(snd::Request));
  // Core 0 next to Wi-Fi; the UI loop on core 1 never waits for audio.
  xTaskCreatePinnedToCore(snd::task, "sound", 4096, nullptr, 3, nullptr, 0);
  Serial.printf("SOUND vol=%u ui=%u notify=%u night_mute=%u tone=%s\n", sound.volume, sound.ui, sound.notify,
                sound.nightMute, SOUND_TONE_NAMES[sound.tone]);
}

bool soundIsUi(uint8_t id) { return id <= SND_OFF || id == SND_GLUG || id == SND_AHH; }  // follow "ui sounds"
// force = settings-page preview: ignores the on/off switches and night mute, keeps the volume.
void soundPlay(uint8_t id, bool force = false, uint8_t tone = 255) {
  if (!snd::queue || !sound.volume || id >= SND_COUNT) return;
  if (!force) {
    if (soundIsUi(id) && !sound.ui) return;
    if ((id == SND_NOTIFY || id == SND_TIMER) && !sound.notify) return;
    if (sound.nightMute && nightNow()) return;
  }
  if (id == SND_CLICK) {  // fast typing/tapping: at most one click per 45 ms
    if (millis() - snd::lastClickMs < 45) return;
    snd::lastClickMs = millis();
  }
  const float v = sound.volume / 100.0f;
  snd::Request req{id, tone == 255 ? sound.tone : tone, v * v};  // squared: even steps by ear
  xQueueReset(snd::queue);  // newest sound wins
  xQueueSend(snd::queue, &req, 0);
}
