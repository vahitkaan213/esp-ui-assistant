#pragma once
// v2.1 terminal clock page ("tty-clock"), night mode and smart page order.
// Included from main.cpp after dashboard_ui.h.

bool nightActive = false;
bool clockBlinkShown = false;

// Block digits like tty-clock: each font pixel is a square cell with a 2 px gap.
void blockDigits(const char *text, int16_t left, int16_t top, int16_t cell, uint16_t color, bool colon) {
  int16_t x = left;
  for (const char *p = text; *p; ++p) {
    if (*p == ':') {
      if (colon) {
        gfx->fillRect(x, top + cell * 2, cell - 2, cell - 2, color);
        gfx->fillRect(x, top + cell * 4, cell - 2, cell - 2, color);
      }
      x += cell * 2;
      continue;
    }
    if (*p < '0' || *p > '9') { x += cell * 6; continue; }
    for (uint8_t col = 0; col < 5; ++col) {
      const uint8_t bits = DIGIT_FONT[*p - '0'][col];
      for (uint8_t row = 0; row < 7; ++row)
        if (bits & (1U << row)) gfx->fillRect(x + col * cell, top + row * cell, cell - 2, cell - 2, color);
    }
    x += cell * 6;
  }
}

void renderDashboardFrame(uint8_t) {
  termClear();
  // IPS care: the whole page drifts a few pixels over time (invisible, avoids retention).
  const uint32_t minute = time(nullptr) / 60;
  const int16_t dx = int16_t(minute % 5) - 2, dy = int16_t((minute / 5) % 3) - 1;
  clockBlinkShown = termBlink();
  if (clockReady) {
    // "HH:MM" = 4 digits x 6 cells - 1 + colon 2 cells = 25 cells -> 18 px cells, 450 x 126.
    char digits[6] = {currentHour[0], currentHour[1], ':', currentMinute[0], currentMinute[1], 0};
    blockDigits(digits, 16 + dx, 34 + dy, 18, TERM_GREEN, !clockBlinkShown);
  } else {
    centerText("waiting for ntp...", SCREEN_W / 2 + dx, 92 + dy, 2, COLOR_MUTED);
  }

  tm local{};
  const time_t now = time(nullptr);
  char line[48];
  if (now >= 1577836800 && localtime_r(&now, &local)) {
    char week[4];
    strftime(week, sizeof(week), "%V", &local);
    strftime(line, sizeof(line), "%a %d %b %Y", &local);
    int16_t x = termText(line, 16 + dx, 182 + dy, 2, COLOR_WHITE);
    snprintf(line, sizeof(line), "  W%s", week);
    termText(line, x, 182 + dy, 2, COLOR_MUTED);
    // Year progress, Divoom/TRMNL style: one glance, no network needed.
    const bool leap = (local.tm_year % 4 == 0 && local.tm_year % 100 != 0) || (local.tm_year + 1900) % 400 == 0;
    const uint16_t days = leap ? 366 : 365;
    const uint16_t permille = uint16_t((uint32_t(local.tm_yday) * 1440 + local.tm_hour * 60 + local.tm_min) * 1000 /
                                       (uint32_t(days) * 1440));
    snprintf(line, sizeof(line), "%d", local.tm_year + 1900);
    x = termText(line, 16 + dx, 238 + dy, 2, COLOR_MUTED) + 12;
    termBar(x, 238 + dy, 18, permille, 2, TERM_GREEN);
    snprintf(line, sizeof(line), "%u%%", permille / 10);
    termText(line, x + 20 * 12 + 12, 238 + dy, 2, TERM_GREEN);
  }
  // Weather, shown honestly as stale when the bridge has not refreshed it.
  if (weatherFresh()) snprintf(line, sizeof(line), "waw %+dC %s", dashboard.temperature, weatherWord());
  else strlcpy(line, "waw --C (no fresh data)", sizeof(line));
  termText(line, 16 + dx, 210 + dy, 2, weatherFresh() ? COLOR_WHITE : COLOR_MUTED);
  if (nightActive) termText("night", SCREEN_W - 8 - 30 + dx, 186 + dy, 1, TERM_GREEN);
  termStatusBar(0, dashboard.online);
  markDisplayDirty();
}

// Night mode: backlight capped (user level kept), "night" label (clock, year bar and label are green). Window comes
// from the bridge (web panel); defaults 23:00-07:00 also work offline.
void nightLoop() {
  static uint32_t lastCheck = 0;
  if (millis() - lastCheck < 1000 && lastCheck) return;
  lastCheck = millis();
  tm local{};
  const time_t now = time(nullptr);
  bool night = false;
  if (dashboard.nightEnabled && now >= 1577836800 && localtime_r(&now, &local)) {
    const uint16_t m = local.tm_hour * 60 + local.tm_min, a = dashboard.nightStart, b = dashboard.nightEnd;
    night = a == b ? false : a < b ? (m >= a && m < b) : (m >= a || m < b);
  }
  const uint8_t cap = night ? dashboard.nightLevel : 255;
  if (night != nightActive || cap != brightnessCap) {
    nightActive = night; brightnessCap = cap; applyBrightness();
    Serial.printf("NIGHT %u cap=%u\n", nightActive, brightnessCap);
    if (!settingsMode && !keyboardMode) dashboardDirty = true;
    else if (currentPageIndex() == PG_BRIGHT) renderSettings();
  }
}

// Smart page order: the bridge suggests a page for what the PC is doing (game ->
// info, music -> now playing, Claude working -> claude, pomodoro -> dashboard,
// idle -> clock). The device follows a *change* of suggestion only after 90 s
// without touches/BOOT presses, so a page chosen by hand is never yanked away.
constexpr uint32_t AUTO_QUIET_MS = 90000;
void autoPageLoop() {
  static uint32_t appliedSeq = 0;
  static bool primed = false;
  if (!dashboard.online || !dashboard.autoEnabled || !dashboard.autoPage[0]) return;
  if (!primed) { appliedSeq = dashboard.autoSeq; primed = true; return; }  // boot: keep the current page
  if (dashboard.autoSeq == appliedSeq) return;
  if (millis() - lastInteraction < AUTO_QUIET_MS || keyboardMode || touchWasDown) return;
  appliedSeq = dashboard.autoSeq;
  const int page = pageIndexOf(dashboard.autoPage);
  if (page < 0 || page == currentPageIndex()) return;
  Serial.printf("AUTO %s\n", dashboard.autoPage);
  showPage(page);
}
