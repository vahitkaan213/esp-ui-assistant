#pragma once
// v2.1 Claude Code page: usage meter from the bridge (claude_usage.py reads the
// local ~/.claude transcripts; nothing leaves the PC), an ASCII mascot whose
// pace follows the output rate, and three HID keys for the Claude Code TUI.
// Included from main.cpp after deck_page.h (uses usbKeyboard, deck colours).

bool claudeMode = false;
bool claudeDirty = false;
int8_t claudeFlash = -1;
uint32_t claudeFlashUntil = 0;

struct ClaudeKey { const char *label, *hint; uint8_t usage, mods; };
// ESC interrupts, Shift+Tab cycles the permission mode, Enter accepts.
constexpr ClaudeKey CLAUDE_KEYS[3] = {{"ESC", "stop", 0x29, 0}, {"S-TAB", "mode", 0x2B, 2}, {"ENTER", "accept", 0x28, 0}};
constexpr int16_t CC_KEY_Y = 208, CC_KEY_H = 46, CC_KEY_W = 152, CC_KEY_GAP = 6, CC_KEY_X = 6;

void claudeAmount(char *dest, size_t count, uint32_t v) {
  if (v >= 1000000) snprintf(dest, count, "%lu.%luM", (unsigned long)(v / 1000000), (unsigned long)(v / 100000 % 10));
  else if (v >= 1000) snprintf(dest, count, "%lu.%luK", (unsigned long)(v / 1000), (unsigned long)(v / 100 % 10));
  else snprintf(dest, count, "%lu", (unsigned long)v);
}

uint32_t claudeFrameMs() {
  const uint32_t rate = dashboard.claude.rate;  // output tokens per minute
  // v2.3.4: the drinking scene needs readable steps, so the fastest pace is 300 ms.
  return rate >= 1200 ? 300 : 600 - rate / 4;
}

// v2.3.4 (Kaan 2026-11-23): while Claude works the mascot drinks water instead of
// opening and closing its mouth. 10-step loop: glass rests on the right, is lifted to
// the face, three sips (eyes closed, water level drops, "glug"), back down, "ahh",
// and the glass refills while it rests.
void claudeGlass(int16_t x, int16_t y, uint8_t level /*0..24*/) {
  constexpr int16_t W = 24, H = 30;
  for (int8_t t = 0; t < 2; ++t) {  // 2 px open-top glass
    gfx->drawFastVLine(x + t, y, H, COLOR_WHITE);
    gfx->drawFastVLine(x + W - 1 - t, y, H, COLOR_WHITE);
    gfx->drawFastHLine(x, y + H - 1 - t, W, COLOR_WHITE);
  }
  if (level) gfx->fillRect(x + 3, y + H - 3 - level, W - 6, level, TERM_ARCH);
}

void claudeDrink(uint32_t frame) {
  static const uint8_t LEVEL[10] = {24, 24, 24, 18, 12, 6, 6, 6, 12, 18};
  static const int16_t GX[10] = {182, 172, 156, 156, 156, 156, 172, 182, 182, 182};
  static const int16_t GY[10] = {44, 34, 30, 30, 30, 30, 34, 44, 44, 44};
  const uint8_t s = frame % 10;
  constexpr int16_t FX = 30, FY = 40;
  const char *face = s >= 2 && s <= 5 ? "[-o-]" : s == 6 || s == 7 ? "[^o^]" : "[^_^]";
  termText(face, FX, FY, 4, TERM_GREEN);
  claudeGlass(GX[s], GY[s], LEVEL[s]);
  if (s >= 3 && s <= 5) termText("glug", 186 + (s & 1) * 3, 40 + (s - 3) * 8, 1, TERM_ARCH);
  if (s == 7 || s == 8) termText("ahh~", 196, 34, 1, COLOR_MUTED);
  // v2.6.2 (Kaan): a "glug" on each sip (steps 3-5), "ahh" once the glass is down (step 7).
  static uint32_t heard = UINT32_MAX;
  if (frame != heard) {
    heard = frame;
    if (s >= 3 && s <= 5) soundPlay(SND_GLUG);
    else if (s == 7) soundPlay(SND_AHH);
  }
}

void renderClaudePage() {
  termClear();
  const ClaudeStats &c = dashboard.claude;
  const bool live = dashboard.online && c.valid;
  char title[36] = "claude";
  if (live && c.project[0]) snprintf(title, sizeof(title), "claude ~/%.24s", c.project);

  // Mascot + state.
  termBox(6, 20, 226, 122, title);
  const bool working = live && !strcmp(c.state, "working"), waiting = live && !strcmp(c.state, "waiting");
  const uint32_t frame = millis() / claudeFrameMs();
  if (working) claudeDrink(frame);
  else termText(!live ? "[x_x]" : waiting ? "[o_o]" : "[-_-]", 6 + (226 - 120) / 2, 40, 4, waiting ? TERM_AMBER : COLOR_LILAC);
  static const char SPIN[] = "|/-\\";
  char line[40];
  if (working) snprintf(line, sizeof(line), "%c working", SPIN[frame % 4]);
  else if (waiting) strlcpy(line, "? waiting", sizeof(line));
  else if (live && !strcmp(c.state, "idle")) strlcpy(line, (frame / 2) & 1 ? "z idle" : "Z idle", sizeof(line));
  else strlcpy(line, dashboard.online ? "no sessions" : "bridge offline", sizeof(line));
  centerText(line, 6 + 113, 88, 2, working ? TERM_GREEN : waiting ? TERM_AMBER : COLOR_MUTED);
  if (live) {
    if (c.age < 3600) snprintf(line, sizeof(line), "last %lus  %u sess", (unsigned long)c.age, c.sessions);
    else snprintf(line, sizeof(line), "%u sessions", c.sessions);
    centerText(line, 6 + 113, 118, 1, COLOR_MUTED);
  }

  // Usage numbers (tokens exclude cache reads; output listed on its own).
  termBox(240, 20, 234, 122, "usage");
  struct Row { const char *label; uint32_t value; } rows[] = {
      {"today", c.todayTokens}, {"out", c.todayOutput}, {"5h", c.windowTokens}, {"msgs", c.messagesToday}};
  for (uint8_t i = 0; i < 4; ++i) {
    termText(rows[i].label, 250, 30 + i * 22, 2, COLOR_MUTED);
    if (live) claudeAmount(line, sizeof(line), rows[i].value); else strlcpy(line, "--", sizeof(line));
    termText(line, 250 + 6 * 12, 30 + i * 22, 2, COLOR_WHITE);
  }
  termText("model", 250, 120, 1, COLOR_MUTED);
  termText(live && c.model[0] ? c.model : "--", 250 + 6 * 6, 120, 1, COLOR_LILAC);

  // Output per hour, last 24 h (newest on the right).
  termBox(6, 152, 468, 50, "output/h 24h");
  if (live) {
    for (uint8_t i = 0; i < CLAUDE_HISTORY; ++i) {
      const int16_t h = (c.hist[i] * 38 + 50) / 100;
      if (h) gfx->fillRect(12 + i * 19, 198 - h, 16, h, i == CLAUDE_HISTORY - 1 ? TERM_GREEN : COLOR_LILAC);
    }
    claudeAmount(line, sizeof(line), c.histMax);
    termText(line, 474 - 8 - int16_t(strlen(line)) * 6, 155, 1, COLOR_MUTED);
  }

  // HID keys for the focused Claude Code terminal.
  const bool usbReady = hidReady();
  for (uint8_t i = 0; i < 3; ++i) {
    const int16_t x = CC_KEY_X + i * (CC_KEY_W + CC_KEY_GAP);
    const bool lit = i == claudeFlash;
    gfx->fillRect(x, CC_KEY_Y, CC_KEY_W, CC_KEY_H, lit ? COLOR_LILAC : TERM_BG);
    gfx->drawRect(x, CC_KEY_Y, CC_KEY_W, CC_KEY_H, lit ? COLOR_WHITE : TERM_DIM);
    snprintf(line, sizeof(line), "[%s]", CLAUDE_KEYS[i].label);
    centerText(line, x + CC_KEY_W / 2, CC_KEY_Y + 8, 2, !usbReady ? COLOR_MUTED : lit ? TERM_BG : COLOR_WHITE);
    centerText(CLAUDE_KEYS[i].hint, x + CC_KEY_W / 2, CC_KEY_Y + 30, 1, lit ? TERM_BG : COLOR_MUTED);
  }
  termStatusBar(5, dashboard.online);
  claudeDirty = false;
  markDisplayDirty();
}

void claudeSend(uint8_t index) {
  if (index >= 3) return;
  claudeFlash = index; claudeFlashUntil = millis() + 160; claudeDirty = true;
  if (!hidReady()) { Serial.printf("CLAUDE_KEY %s NO_LINK\n", CLAUDE_KEYS[index].label); return; }
  const bool usb = hidUsbReady();
  const bool sent = hidTap(CLAUDE_KEYS[index].mods, CLAUDE_KEYS[index].usage);
  Serial.printf("CLAUDE_KEY %s %s\n", CLAUDE_KEYS[index].label, !sent ? "FAILED" : usb ? "SENT" : "WIFI");
}

void claudeTap(int16_t x, int16_t y) {
  if (y < CC_KEY_Y || y >= CC_KEY_Y + CC_KEY_H || x < CC_KEY_X) return;
  const int16_t col = (x - CC_KEY_X) / (CC_KEY_W + CC_KEY_GAP);
  if (col < 3 && (x - CC_KEY_X) % (CC_KEY_W + CC_KEY_GAP) < CC_KEY_W) claudeSend(col);
}

// Redraw on new data, on mascot frames, and once a second for the "last Ns" age.
void claudeLoop() {
  static uint32_t lastSig = 0, lastFrame = UINT32_MAX, lastPaint = 0;
  const ClaudeStats &c = dashboard.claude;
  uint32_t sig = c.todayTokens * 31 + c.sessions + uint32_t(dashboard.online) * 7 + uint32_t(c.valid) * 13 + c.histMax;
  for (const char *p = c.state; *p; ++p) sig = sig * 31 + uint8_t(*p);
  if (claudeFlash >= 0 && int32_t(millis() - claudeFlashUntil) >= 0) { claudeFlash = -1; claudeDirty = true; }
  static bool usb = false;
  if (hidReady() != usb) { usb = hidReady(); claudeDirty = true; }
  const uint32_t frame = millis() / claudeFrameMs();
  if (claudeDirty || sig != lastSig || frame != lastFrame || millis() - lastPaint >= 1000) {
    lastSig = sig; lastFrame = frame; lastPaint = millis();
    renderClaudePage();
  }
}
