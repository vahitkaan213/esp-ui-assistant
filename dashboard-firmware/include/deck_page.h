#pragma once
// Full-screen DECK page: 12 one-tap buttons sent as USB HID to the PC (v2.7: or over
// Wi-Fi through the bridge when no USB cable is plugged in, see hid_link.h).
// Media/volume use the Consumer Control report; desktop shortcuts are KDE
// Plasma defaults sent through the keyboard report. No Wi-Fi/bridge needed.
// Included from main.cpp after keyboard_ui.h/dashboard_ui.h; like the info page
// it keeps settingsMode set so popups stay suppressed.

enum class DeckKind : uint8_t { Consumer, Key, MetaConsumer };
enum class DeckIcon : uint8_t { Prev, Play, Next, Mute, VolDown, VolUp, Mic, Shot, Desktop, Overview, Terminal, Lock };
struct DeckTile { const char *label; DeckKind kind; uint16_t code; uint8_t mods; DeckIcon icon; };

// HID modifier bits: 1 Ctrl, 2 Shift, 4 Alt, 8 Meta. Keyboard usages: D 0x07,
// L 0x0F, T 0x17, W 0x1A, PrintScreen 0x46.
constexpr DeckTile DECK_TILES[12] = {
  {"PREV", DeckKind::Consumer, CONSUMER_CONTROL_SCAN_PREVIOUS, 0, DeckIcon::Prev},
  {"PLAY", DeckKind::Consumer, CONSUMER_CONTROL_PLAY_PAUSE, 0, DeckIcon::Play},
  {"NEXT", DeckKind::Consumer, CONSUMER_CONTROL_SCAN_NEXT, 0, DeckIcon::Next},
  {"MUTE", DeckKind::Consumer, CONSUMER_CONTROL_MUTE, 0, DeckIcon::Mute},
  {"VOL -", DeckKind::Consumer, CONSUMER_CONTROL_VOLUME_DECREMENT, 0, DeckIcon::VolDown},
  {"VOL +", DeckKind::Consumer, CONSUMER_CONTROL_VOLUME_INCREMENT, 0, DeckIcon::VolUp},
  {"MIC", DeckKind::MetaConsumer, CONSUMER_CONTROL_MUTE, 8, DeckIcon::Mic},        // KDE: Meta+Mute
  {"SHOT", DeckKind::Key, 0x46, 0, DeckIcon::Shot},                                // Spectacle
  {"DESKTOP", DeckKind::Key, 0x07, 8, DeckIcon::Desktop},                          // Meta+D
  {"WINDOWS", DeckKind::Key, 0x1A, 8, DeckIcon::Overview},                         // Meta+W
  {"TERMINAL", DeckKind::Key, 0x17, 1 | 4, DeckIcon::Terminal},                    // Ctrl+Alt+T
  {"LOCK", DeckKind::Key, 0x0F, 8, DeckIcon::Lock},                                // Meta+L
};
// 4 x 114 + 3 x 4 = 468 px wide, 3 x 80 + 2 x 4 = 248 px tall (v2.1: room for the status bar).
constexpr int16_t DECK_X = 6, DECK_Y = 18, DECK_W = 114, DECK_H = 80, DECK_GAP = 4;
// v2.1 misfire guard: these tiles fire only after being held (a slipping finger cannot lock the PC).
constexpr uint16_t DECK_HOLD_MS = 600;
constexpr bool deckNeedsHold(uint8_t i) { return i == 11; }

bool deckMode = false;
bool deckDirty = false;
int8_t deckFlash = -1, deckHold = -1;
uint32_t deckFlashUntil = 0, deckHoldStart = 0;

int8_t deckHit(int16_t x, int16_t y) {
  const int16_t col = (x - DECK_X) / (DECK_W + DECK_GAP), row = (y - DECK_Y) / (DECK_H + DECK_GAP);
  if (x < DECK_X || y < DECK_Y || col > 3 || row > 2) return -1;
  // Taps in the gaps between tiles do nothing.
  if ((x - DECK_X) % (DECK_W + DECK_GAP) >= DECK_W || (y - DECK_Y) % (DECK_H + DECK_GAP) >= DECK_H) return -1;
  return row * 4 + col;
}

void speakerIcon(int16_t cx, int16_t cy, uint16_t c) {
  gfx->fillRect(cx - 14, cy - 5, 7, 10, c);
  gfx->fillTriangle(cx - 8, cy, cx + 1, cy - 11, cx + 1, cy + 11, c);
}

void deckIcon(DeckIcon icon, int16_t cx, int16_t cy, uint16_t c) {
  switch (icon) {
    case DeckIcon::Prev:
      gfx->fillRect(cx - 12, cy - 9, 3, 18, c); gfx->fillTriangle(cx + 10, cy - 9, cx + 10, cy + 9, cx - 8, cy, c); break;
    case DeckIcon::Play:
      gfx->fillTriangle(cx - 12, cy - 10, cx - 12, cy + 10, cx + 2, cy, c);
      gfx->fillRect(cx + 5, cy - 10, 3, 20, c); gfx->fillRect(cx + 11, cy - 10, 3, 20, c); break;
    case DeckIcon::Next:
      gfx->fillTriangle(cx - 10, cy - 9, cx - 10, cy + 9, cx + 8, cy, c); gfx->fillRect(cx + 9, cy - 9, 3, 18, c); break;
    case DeckIcon::Mute:
      speakerIcon(cx, cy, c);
      gfx->drawLine(cx + 6, cy - 6, cx + 14, cy + 6, c); gfx->drawLine(cx + 6, cy + 6, cx + 14, cy - 6, c);
      gfx->drawLine(cx + 7, cy - 6, cx + 15, cy + 6, c); gfx->drawLine(cx + 7, cy + 6, cx + 15, cy - 6, c); break;
    case DeckIcon::VolDown:
      speakerIcon(cx, cy, c); gfx->fillRect(cx + 6, cy - 1, 10, 3, c); break;
    case DeckIcon::VolUp:
      speakerIcon(cx, cy, c); gfx->fillRect(cx + 6, cy - 1, 10, 3, c); gfx->fillRect(cx + 10, cy - 5, 3, 11, c); break;
    case DeckIcon::Mic:
      gfx->fillRoundRect(cx - 5, cy - 13, 10, 17, 5, c);
      gfx->drawFastVLine(cx - 9, cy - 3, 5, c); gfx->drawFastVLine(cx + 9, cy - 3, 5, c);
      gfx->drawLine(cx - 9, cy + 2, cx - 4, cy + 7, c); gfx->drawLine(cx + 9, cy + 2, cx + 4, cy + 7, c);
      gfx->drawFastHLine(cx - 4, cy + 7, 9, c);
      gfx->drawFastVLine(cx, cy + 7, 5, c); gfx->drawFastHLine(cx - 6, cy + 12, 13, c); break;
    case DeckIcon::Shot:
      gfx->drawRoundRect(cx - 15, cy - 8, 30, 20, 3, c); gfx->fillRect(cx - 6, cy - 12, 12, 4, c);
      gfx->drawCircle(cx, cy + 2, 6, c); gfx->drawCircle(cx, cy + 2, 5, c); break;
    case DeckIcon::Desktop:
      gfx->drawRect(cx - 15, cy - 11, 30, 19, c); gfx->drawRect(cx - 14, cy - 10, 28, 17, c);
      gfx->fillRect(cx - 2, cy + 8, 4, 4, c); gfx->fillRect(cx - 8, cy + 12, 16, 2, c); break;
    case DeckIcon::Overview:
      for (int i = 0; i < 4; ++i) gfx->fillRoundRect(cx - 14 + (i % 2) * 16, cy - 11 + (i / 2) * 12, 12, 9, 2, c);
      break;
    case DeckIcon::Terminal:
      gfx->drawRoundRect(cx - 15, cy - 11, 30, 23, 3, c);
      gfx->drawLine(cx - 9, cy - 5, cx - 4, cy, c); gfx->drawLine(cx - 4, cy, cx - 9, cy + 5, c);
      gfx->fillRect(cx - 1, cy + 4, 9, 2, c); break;
    case DeckIcon::Lock:
      gfx->drawCircle(cx, cy - 4, 8, c); gfx->drawCircle(cx, cy - 4, 7, c);
      gfx->fillRoundRect(cx - 12, cy - 3, 24, 17, 3, c); gfx->fillRect(cx - 1, cy + 3, 3, 6, COLOR_BG); break;
  }
}

void renderDeckPage() {
  termClear();  // v2.1: plain terminal tiles (the v2 full-frame darkening pass is gone)
  const bool usbReady = hidReady();
  for (uint8_t i = 0; i < 12; ++i) {
    const int16_t x = DECK_X + (i % 4) * (DECK_W + DECK_GAP), y = DECK_Y + (i / 4) * (DECK_H + DECK_GAP);
    const bool lit = i == deckFlash;
    gfx->fillRect(x, y, DECK_W, DECK_H, lit ? COLOR_LILAC : TERM_BG);
    gfx->drawRect(x, y, DECK_W, DECK_H, lit ? COLOR_WHITE : CARD_EDGE);
    const uint16_t color = !usbReady ? COLOR_MUTED : lit ? TERM_BG : COLOR_LILAC;
    deckIcon(DECK_TILES[i].icon, x + DECK_W / 2, y + 28, color);
    centerText(DECK_TILES[i].label, x + DECK_W / 2, y + 54, 2, !usbReady ? COLOR_MUTED : lit ? TERM_BG : COLOR_WHITE);
    if (deckNeedsHold(i)) {
      if (i == deckHold) {
        const int16_t w = int16_t(min<uint32_t>(millis() - deckHoldStart, DECK_HOLD_MS) * (DECK_W - 4) / DECK_HOLD_MS);
        gfx->fillRect(x + 2, y + DECK_H - 6, w, 4, TERM_AMBER);
      } else termText("hold", x + DECK_W - 28, y + 4, 1, COLOR_MUTED);
    }
  }
  termStatusBar(6, dashboard.online);
  deckDirty = false;
  markDisplayDirty();
}

// viaBridge=false forces the HID path (serial self-test: never touches real playback).
void deckSend(uint8_t index, bool viaBridge = true) {
  if (index >= 12) return;
  deckFlash = index; deckFlashUntil = millis() + 160; deckDirty = true;
  if (!hidReady()) { Serial.printf("DECK %u %s NO_LINK\n", index, DECK_TILES[index].label); return; }
  const DeckTile &t = DECK_TILES[index];
  // PREV/PLAY/NEXT: KDE's own media keys may pick an idle player (e.g. a paused
  // Chrome tab). Prefer the bridge, which controls the player shown on the
  // dashboard; fall back to the HID media key when the bridge is unavailable.
  if (viaBridge && index <= 2 && dashboard.online && dashboard.mediaAvailable) {
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", index == 0 ? "media_previous" : index == 1 ? "media_toggle" : "media_next");
    if (command(root)) { Serial.printf("DECK %u %s BRIDGE\n", index, t.label); return; }
  }
  const bool usb = hidUsbReady();
  const bool sent = t.kind == DeckKind::Key ? hidTap(t.mods, uint8_t(t.code)) : hidTap(t.mods, 0, t.code);
  Serial.printf("DECK %u %s %s\n", index, t.label, !sent ? "FAILED" : usb ? "SENT" : "WIFI");
}

void deckTap(int16_t x, int16_t y) {
  const int8_t hit = deckHit(x, y);
  if (hit < 0) return;
  if (deckNeedsHold(hit)) { deckHold = hit; deckHoldStart = millis(); deckDirty = true; return; }
  deckSend(hit);
}

// Called every loop on the DECK page: fire a held tile, cancel it on release.
void deckHoldLoop(bool fingerDown) {
  if (deckHold < 0) return;
  if (!fingerDown) { deckHold = -1; deckDirty = true; return; }
  if (millis() - deckHoldStart >= DECK_HOLD_MS) { const int8_t i = deckHold; deckHold = -1; deckSend(i); return; }
  static uint32_t lastPaint = 0;
  if (millis() - lastPaint >= 30) { lastPaint = millis(); deckDirty = true; }
}
