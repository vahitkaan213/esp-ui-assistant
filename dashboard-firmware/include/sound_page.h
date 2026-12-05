#pragma once
// v2.5 SOUND page ("snd", Kaan 2026-11-26): volume, UI sounds, notification sound,
// night mute and the notification tone. Full-screen settings page like "bri";
// keeps settingsMode set. Included from main.cpp after audio_fx.h/dashboard_ui.h.

bool soundMode = false, soundDirty = false;
constexpr int16_t SND_SLIDER_X = 38, SND_SLIDER_Y = 44, SND_SLIDER_W = 404, SND_SLIDER_H = 30;
constexpr int16_t SND_ROW_Y[] = {114, 144, 174};  // ui / notifications / night mute
constexpr int16_t SND_TONE_Y = 224;

void soundToggleRow(uint8_t row, const char *label, bool on) {
  const int16_t y = SND_ROW_Y[row];
  termText(on ? "[x]" : "[ ]", 32, y, 2, on ? TERM_GREEN : COLOR_MUTED);
  termText(label, 32 + 4 * 12, y, 2, on ? COLOR_WHITE : COLOR_MUTED);
}

void renderSoundPage() {
  termClear();
  char text[48];
  snprintf(text, sizeof(text), "volume %u%%", sound.volume);
  termBox(16, 30, 448, 56, text);
  gfx->drawRect(SND_SLIDER_X, SND_SLIDER_Y, SND_SLIDER_W, SND_SLIDER_H, TERM_DIM);
  const int16_t fill = sound.volume * (SND_SLIDER_W - 4) / 100;
  for (int16_t x = 0; x + 8 <= fill; x += 10) gfx->fillRect(SND_SLIDER_X + 2 + x, SND_SLIDER_Y + 3, 8, SND_SLIDER_H - 6, COLOR_LILAC);
  if (!sound.volume) centerText("muted", SCREEN_W / 2, SND_SLIDER_Y + 11, 1, TERM_AMBER);

  termBox(16, 100, 448, 106, "sounds");
  soundToggleRow(0, "ui sounds", sound.ui);
  soundToggleRow(1, "notifications", sound.notify);
  snprintf(text, sizeof(text), "mute at night %s", nightNow() ? "(now)" : "");
  soundToggleRow(2, text, sound.nightMute);

  termBox(16, 214, 448, 50, "notification tone");
  termText("<", 34, SND_TONE_Y + 8, 3, COLOR_LILAC);
  centerText(SOUND_TONE_NAMES[sound.tone], 196, SND_TONE_Y + 8, 3, COLOR_WHITE);
  termText(">", 334, SND_TONE_Y + 8, 3, COLOR_LILAC);
  gfx->drawRect(372, SND_TONE_Y + 2, 80, 32, TERM_ARCH);
  centerText("test", 412, SND_TONE_Y + 11, 2, TERM_ARCH);

  termStatusBar(PG_SOUND, bridgeOnline());
  markDisplayDirty();
  soundDirty = false;
}

bool soundSliderHit(int16_t x, int16_t y) { return x >= 28 && x <= 451 && y >= 34 && y <= 86; }
void soundSlider(int16_t x) {
  const uint8_t next = uint8_t(map(constrain(x, SND_SLIDER_X + 2, SND_SLIDER_X + SND_SLIDER_W - 3),
                                   SND_SLIDER_X + 2, SND_SLIDER_X + SND_SLIDER_W - 3, 0, 100));
  if (next != sound.volume) { sound.volume = next; soundDirty = true; }
}
void soundSliderDone() {
  soundSave();
  soundPlay(SND_CLICK, true);  // hear the new level once
  Serial.printf("SOUND vol=%u\n", sound.volume);
}

void soundTap(int16_t x, int16_t y) {
  if (y >= SND_ROW_Y[0] - 8 && y < SND_ROW_Y[2] + 24) {
    const uint8_t row = y < SND_ROW_Y[1] - 6 ? 0 : y < SND_ROW_Y[2] - 6 ? 1 : 2;
    bool &value = row == 0 ? sound.ui : row == 1 ? sound.notify : sound.nightMute;
    value = !value;
    soundSave();
    soundPlay(value ? SND_ON : SND_OFF, true);
  } else if (y >= 208) {
    if (x >= 364) soundPlay(SND_NOTIFY, true);
    else {
      sound.tone = (sound.tone + (x < 120 ? SOUND_TONES - 1 : 1)) % SOUND_TONES;
      soundSave();
      soundPlay(SND_NOTIFY, true);
    }
  } else return;
  Serial.printf("SOUND ui=%u notify=%u night_mute=%u tone=%s\n", sound.ui, sound.notify, sound.nightMute,
                SOUND_TONE_NAMES[sound.tone]);
  soundDirty = true;
}
