#pragma once
// v2.6 COOK TIMER page ("cook", Kaan 2026-11-26: "cook timer page"). Full screen, one kitchen
// countdown. Keeps running on every other page; when it ends it rings (SND_TIMER every 2.5 s
// for up to 60 s, forced: it is an alarm the user set) and shows a notification card. Any
// touch or the BOOT button stops the ringing. The page is never opened automatically.
// Serial-started timers ring silently (serial test commands stay silent, see Kurallar.md).
// Included from main.cpp after battery_page.h.

bool cookMode = false, cookDirty = false;
enum class CookState : uint8_t { Idle, Running, Paused, Ringing };
CookState cookState = CookState::Idle;
uint32_t cookSetMs = 5 * 60000UL;   // duration picked with the buttons
uint32_t cookLeftMs = 5 * 60000UL;  // remaining while paused/idle
uint32_t cookEndAt = 0, cookRingSince = 0, cookLastRing = 0;
bool cookSilent = false;
Preferences cookPrefs;

constexpr uint32_t COOK_MAX_MS = 180UL * 60000UL;  // 3 h
constexpr int16_t COOK_ADJ_Y = 150, COOK_ADJ_H = 36;
constexpr int16_t COOK_CTRL_Y = 208, COOK_CTRL_H = 52;
struct CookAdjust { const char *label; int32_t ms; };
constexpr CookAdjust COOK_ADJ[] = {{"-1m", -60000}, {"+30s", 30000}, {"+1m", 60000}, {"+5m", 300000}, {"+10m", 600000}};
constexpr uint8_t COOK_ADJ_COUNT = sizeof(COOK_ADJ) / sizeof(COOK_ADJ[0]);
int64_t cookClamp(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }
constexpr int16_t COOK_ADJ_W = 84, COOK_ADJ_GAP = 7, COOK_ADJ_X0 = 16;

bool cookActive() { return cookState == CookState::Running || cookState == CookState::Ringing; }
uint32_t cookRemainingMs() {
  if (cookState == CookState::Running) {
    const int32_t left = int32_t(cookEndAt - millis());
    return left > 0 ? uint32_t(left) : 0;
  }
  return cookState == CookState::Ringing ? 0 : cookLeftMs;
}

void beginCook() {
  cookPrefs.begin("cook", false);
  cookSetMs = constrain(cookPrefs.getULong("last", 5 * 60000UL), 30000UL, COOK_MAX_MS);
  cookLeftMs = cookSetMs;
}

void cookStart(bool silent) {
  if (cookState == CookState::Ringing || !cookLeftMs) cookLeftMs = cookSetMs;
  if (cookState == CookState::Idle) cookPrefs.putULong("last", cookSetMs);
  cookEndAt = millis() + cookLeftMs;
  cookSilent = silent;
  cookState = CookState::Running;
  cookDirty = true;
}
void cookPause() { cookLeftMs = cookRemainingMs(); cookState = CookState::Paused; cookDirty = true; }
void cookReset() { cookState = CookState::Idle; cookLeftMs = cookSetMs; cookDirty = true; }
void cookStopRing() { if (cookState == CookState::Ringing) cookReset(); }

void cookAdjust(int32_t ms) {
  if (cookState == CookState::Running) {  // add/remove time on the fly
    const int64_t left = int64_t(cookRemainingMs()) + ms;
    cookEndAt = millis() + uint32_t(cookClamp(left, 1000, COOK_MAX_MS));
  } else {
    const int64_t base = int64_t(cookState == CookState::Paused ? cookLeftMs : cookSetMs) + ms;
    const uint32_t next = uint32_t(cookClamp(base, 30000, COOK_MAX_MS));
    if (cookState == CookState::Paused) cookLeftMs = next;
    else { cookSetMs = next; cookLeftMs = next; cookState = CookState::Idle; }
  }
  cookDirty = true;
}

void cookFormat(char *out, size_t size, uint32_t ms) {
  const uint32_t s = (ms + 999) / 1000;  // count down like a kitchen timer: 0:01 is the last second
  if (s >= 3600) snprintf(out, size, "%lu:%02lu:%02lu", s / 3600, s / 60 % 60, s % 60);
  else snprintf(out, size, "%02lu:%02lu", s / 60, s % 60);
}

void cookButton(int16_t x, int16_t y, int16_t w, int16_t h, const char *label, uint8_t scale, uint16_t color) {
  gfx->drawRect(x, y, w, h, color);
  centerText(label, x + w / 2, y + (h - 8 * scale) / 2, scale, color);
}

void renderCookPage() {
  termClear();
  char text[16];
  const uint32_t left = cookRemainingMs();
  const bool ringing = cookState == CookState::Ringing;
  const uint16_t color = ringing ? (termBlink() ? TERM_RED : TERM_AMBER)
                         : cookState == CookState::Running ? TERM_GREEN
                         : cookState == CookState::Paused ? TERM_AMBER : COLOR_WHITE;
  cookFormat(text, sizeof(text), left);
  centerText(text, SCREEN_W / 2, 26, strlen(text) > 5 ? 7 : 9, color);

  const char *state = ringing ? "DONE - tap to stop" : cookState == CookState::Running ? "cooking"
                      : cookState == CookState::Paused ? "paused" : "set the time, then start";
  centerText(state, SCREEN_W / 2, 104, 2, ringing ? TERM_RED : COLOR_MUTED);
  const uint32_t total = max<uint32_t>(cookSetMs, 1);
  const uint16_t done = cookState == CookState::Idle ? 0 : ringing ? 1000 : uint16_t(1000 - uint64_t(min(left, total)) * 1000 / total);
  termBar(SCREEN_W / 2 - 6 * 33, 126, 31, done, 2, ringing ? TERM_RED : TERM_ARCH);

  for (uint8_t i = 0; i < COOK_ADJ_COUNT; ++i)
    cookButton(COOK_ADJ_X0 + i * (COOK_ADJ_W + COOK_ADJ_GAP), COOK_ADJ_Y, COOK_ADJ_W, COOK_ADJ_H, COOK_ADJ[i].label, 2,
               ringing ? TERM_DIM : COLOR_LILAC);

  const char *main = ringing ? "stop" : cookState == CookState::Running ? "pause"
                     : cookState == CookState::Paused ? "resume" : "start";
  cookButton(16, COOK_CTRL_Y, 290, COOK_CTRL_H, main, 3, ringing ? TERM_RED : cookState == CookState::Running ? TERM_AMBER : TERM_GREEN);
  cookButton(318, COOK_CTRL_Y, 146, COOK_CTRL_H, "reset", 2, cookState == CookState::Idle ? TERM_DIM : COLOR_WHITE);

  termStatusBar(PG_COOK, bridgeOnline());
  markDisplayDirty();
  cookDirty = false;
}

void cookTap(int16_t x, int16_t y) {
  if (cookState == CookState::Ringing) { cookStopRing(); soundPlay(SND_OFF, true); return; }
  if (y >= COOK_ADJ_Y - 6 && y < COOK_ADJ_Y + COOK_ADJ_H + 6) {
    const int16_t i = (x - COOK_ADJ_X0 + COOK_ADJ_GAP / 2) / (COOK_ADJ_W + COOK_ADJ_GAP);
    if (i < 0 || i >= COOK_ADJ_COUNT) return;
    cookAdjust(COOK_ADJ[i].ms);
    soundPlay(SND_CLICK, true);
  } else if (y >= COOK_CTRL_Y - 8) {
    if (x < 312) {
      if (cookState == CookState::Running) { cookPause(); soundPlay(SND_OFF, true); }
      else { cookStart(false); soundPlay(SND_ON, true); }
    } else if (cookState != CookState::Idle) { cookReset(); soundPlay(SND_OFF, true); }
  } else return;
  char t[16]; cookFormat(t, sizeof(t), cookRemainingMs());
  Serial.printf("COOK state=%u left=%s set=%lus\n", unsigned(cookState), t, cookSetMs / 1000);
}

// Runs every loop on every page.
void cookLoop() {
  static uint32_t shownSecond = UINT32_MAX;
  if (cookState == CookState::Running && !cookRemainingMs()) {
    cookState = CookState::Ringing;
    cookRingSince = millis(); cookLastRing = 0;
    char t[16]; cookFormat(t, sizeof(t), cookSetMs);
    DashboardNotice n{};
    strlcpy(n.app, "cook", sizeof(n.app));
    strlcpy(n.title, "Timer done", sizeof(n.title));
    snprintf(n.text, sizeof(n.text), "%s is up - tap to stop", t);
    if (popupQueued < 4) popupQueue[popupQueued++] = n;
    if (!popupVisible && popupAllowed()) nextPopup();
    Serial.println("COOK done");
    cookDirty = true;
  }
  if (cookState == CookState::Ringing) {
    if (millis() - cookRingSince >= 60000) { cookReset(); return; }  // give up after a minute
    if (!cookSilent && (!cookLastRing || millis() - cookLastRing >= 2500)) { cookLastRing = millis(); soundPlay(SND_TIMER, true); }
    if (cookMode) cookDirty = true;  // blink
  }
  const uint32_t second = cookRemainingMs() / 1000;
  if (cookMode && second != shownSecond) { shownSecond = second; cookDirty = true; }
}
