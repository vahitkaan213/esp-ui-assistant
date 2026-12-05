#pragma once
// v2.4 GIT page (Kaan 2026-11-23: developer desk features). Read-only, full screen.
// - ci: latest GitHub Actions run of up to 5 repos (status light idea from desk CI lamps)
// - pull requests: review queue coloured by size (1 blue, 3 amber, 5+ red, like the
//   Stream Deck "GitHub Utilities" plugin) and the user's own open PRs
// - contributions: the yearly GitHub graph in Arch blue tones
// Data: bridge/dev_feeds.py (GitHub user/token set in the web panel).
// Included from main.cpp after tasks_page.h (uses tkText, termBox, centerText).

bool gitMode = false;
bool gitDirty = false;

uint16_t devMix(uint16_t a, uint16_t b, uint8_t t /*0..255*/) {
  const uint16_t r = (((a >> 11) & 31) * (255 - t) + ((b >> 11) & 31) * t) / 255;
  const uint16_t g = (((a >> 5) & 63) * (255 - t) + ((b >> 5) & 63) * t) / 255;
  const uint16_t bl = ((a & 31) * (255 - t) + (b & 31) * t) / 255;
  return (r << 11) | (g << 5) | bl;
}

// "45s", "12m", "3h", "5d"
void devAgo(char *dest, size_t n, int32_t seconds) {
  if (seconds < 0) strlcpy(dest, "--", n);
  else if (seconds < 60) snprintf(dest, n, "%lds", long(seconds));
  else if (seconds < 3600) snprintf(dest, n, "%ldm", long(seconds / 60));
  else if (seconds < 86400) snprintf(dest, n, "%ldh", long(seconds / 3600));
  else snprintf(dest, n, "%ldd", long(seconds / 86400));
}

// Copy at most `chars` characters, marking a cut with '~'.
void devFit(char *dest, size_t n, const char *src, size_t chars) {
  strlcpy(dest, src, min(n, chars + 1));
  if (strlen(src) > chars && chars >= 1) dest[chars - 1] = '~';
}

// Age of bridge data as of now: the bridge's age plus the time since that state
// arrived, so data keeps ageing while the bridge is unreachable (never shown as fresh).
int32_t devAge(int32_t bridgeAge) {
  return bridgeAge < 0 ? -1 : bridgeAge + int32_t((millis() - dashboard.receivedMs) / 1000);
}

int32_t devNowEpoch() {
  const time_t now = time(nullptr);
  return now >= 1577836800 ? int32_t(now) : -1;
}

void gitCiBox() {
  const DevState &d = dashboard.dev;
  char title[40] = "ci actions";
  if (d.ghError[0]) snprintf(title, sizeof(title), "ci actions  %s", d.ghError);
  termBox(6, 20, 282, 122, title, TERM_DIM, d.ghError[0] ? TERM_AMBER : TERM_ARCH);
  if (!d.ciCount) {
    tkCenter(d.ghError[0] ? d.ghError : "no workflow runs", 6 + 141, 72, COLOR_MUTED);
    return;
  }
  const int32_t now = devNowEpoch();
  char line[40], ago[8];
  for (uint8_t i = 0; i < d.ciCount; ++i) {
    const CiRun &r = d.ci[i];
    const int16_t y = 30 + i * 22;
    const char *tag = "[--]"; uint16_t color = COLOR_MUTED;
    if (!strcmp(r.state, "ok")) { tag = "[ok]"; color = TERM_GREEN; }
    else if (!strcmp(r.state, "fail")) { tag = "[!!]"; color = TERM_RED; }
    else if (!strcmp(r.state, "running")) { tag = termBlink() ? "[>>]" : "[> ]"; color = TERM_AMBER; }
    else if (!strcmp(r.state, "queued")) { tag = "[..]"; color = TERM_AMBER; }
    else if (!strcmp(r.state, "cancel")) { tag = "[x ]"; }
    if (!strcmp(r.state, "fail")) gfx->fillRect(8, y - 2, 278, 20, devMix(TERM_BG, TERM_RED, 40));
    tkText(tag, 12, y, color);
    devFit(line, sizeof(line), r.repo, 18);
    tkText(line, 12 + 5 * TERM_FONT_W, y, COLOR_WHITE);
    devAgo(ago, sizeof(ago), now > 0 && r.at ? now - int32_t(r.at) : -1);
    tkText(ago, 284 - int16_t(strlen(ago)) * TERM_FONT_W - 4, y, COLOR_MUTED);
  }
}

uint16_t gitQueueColor(int16_t n) {
  return n <= 0 ? TERM_GREEN : n < 3 ? TERM_ARCH : n < 5 ? TERM_AMBER : TERM_RED;
}

void gitPrBox() {
  const DevState &d = dashboard.dev;
  termBox(294, 20, 180, 122, "pull requests");
  char line[40];
  tkText("review", 302, 32, COLOR_MUTED);
  if (d.reviewCount >= 0) snprintf(line, sizeof(line), "%d", d.reviewCount); else strlcpy(line, "--", sizeof(line));
  termText(line, 466 - int16_t(strlen(line)) * 18, 28, 3, d.reviewCount >= 0 ? gitQueueColor(d.reviewCount) : COLOR_MUTED);
  tkText("mine", 302, 60, COLOR_MUTED);
  if (d.mineCount >= 0) snprintf(line, sizeof(line), "%d", d.mineCount); else strlcpy(line, "--", sizeof(line));
  tkText(line, 466 - int16_t(strlen(line)) * TERM_FONT_W, 60, COLOR_WHITE);
  gfx->drawFastHLine(300, 82, 168, TERM_DIM);
  if (!d.prCount) { termText(d.reviewCount == 0 ? "inbox zero" : "", 302, 92, 1, TERM_GREEN); return; }
  for (uint8_t i = 0; i < d.prCount && i < 4; ++i) {
    const PrItem &pr = d.prs[i];
    const int16_t y = 88 + i * 12;
    char num[10]; snprintf(num, sizeof(num), "#%u", pr.number);
    const int16_t x = termText(num, 302, y, 1, pr.review ? gitQueueColor(d.reviewCount) : TERM_ARCH);
    devFit(line, sizeof(line), pr.title, (466 - x - 4) / 6);
    termText(line, x + 4, y, 1, COLOR_WHITE);
  }
}

void gitContribBox() {
  const DevState &d = dashboard.dev;
  char title[48];
  if (d.contribTotal >= 0) snprintf(title, sizeof(title), "contributions %ld last year", long(d.contribTotal));
  else strlcpy(title, "contributions", sizeof(title));
  const int32_t age = devAge(d.ghAge);
  const bool stale = !dashboard.online || age > 1800;
  termBox(6, 152, 468, 114, title);
  const size_t days = strlen(d.contrib);
  if (!days) { tkCenter(d.ghError[0] ? d.ghError : "loading", 240, 200, COLOR_MUTED); return; }
  // Columns are weeks (Sunday on top, like GitHub); the last column ends today.
  int dow = 6;
  const time_t now = time(nullptr);
  tm local{};
  if (now >= 1577836800 && localtime_r(&now, &local)) dow = local.tm_wday;
  constexpr int16_t CELL = 7, PITCH = 8, WEEKS = 53;
  const int16_t x0 = 6 + (468 - WEEKS * PITCH) / 2, y0 = 166;
  static const uint8_t LEVEL_MIX[5] = {0, 100, 160, 210, 255};
  const uint16_t empty = devMix(TERM_BG, TERM_DIM, 120);  // grey, clearly apart from level 1 blue
  for (size_t i = 0; i < days; ++i) {
    const int32_t back = int32_t(days - 1 - i);            // days before today
    const int32_t slot = (WEEKS - 1) * 7 + dow - back;      // grid index, column-major
    if (slot < 0) continue;
    const uint8_t lvl = uint8_t(constrain(d.contrib[i] - '0', 0, 4));
    const uint16_t color = lvl ? devMix(TERM_BG, TERM_ARCH, LEVEL_MIX[lvl]) : empty;
    gfx->fillRect(x0 + (slot / 7) * PITCH, y0 + (slot % 7) * PITCH, CELL, CELL, color);
  }
  // Today outlined.
  gfx->drawRect(x0 + (WEEKS - 1) * PITCH - 1, y0 + dow * PITCH - 1, CELL + 2, CELL + 2, COLOR_WHITE);
  // Streak: consecutive active days ending today (or yesterday if today is still empty).
  int32_t streak = 0;
  for (int32_t i = int32_t(days) - 1; i >= 0; --i) {
    if (d.contrib[i] > '0') ++streak;
    else if (i == int32_t(days) - 1) continue;
    else break;
  }
  char line[40];
  snprintf(line, sizeof(line), "streak %ldd", long(streak));
  tkText(line, 14, 228, streak ? TERM_GREEN : COLOR_MUTED);
  tkText("less", 300, 228, COLOR_MUTED);
  for (uint8_t l = 0; l < 5; ++l) gfx->fillRect(338 + l * 12, 232, 9, 9, l ? devMix(TERM_BG, TERM_ARCH, LEVEL_MIX[l]) : empty);
  tkText("more", 400, 228, COLOR_MUTED);
  char ago[8]; devAgo(ago, sizeof(ago), age);
  snprintf(line, sizeof(line), "@%.20s  %s%s", d.ghUser, !dashboard.online ? "offline " : age > 1800 ? "stale " : "", ago);
  termText(line, 14, 250, 1, stale ? TERM_AMBER : COLOR_MUTED);
  if (!d.ghToken) termText("public only", 466 - 11 * 6, 250, 1, COLOR_MUTED);
}

void renderGitPage() {
  termClear();
  const DevState &d = dashboard.dev;
  if (!d.ghConfigured) {
    termBox(6, 20, 468, 246, "git");
    tkCenter(dashboard.online ? "github not set up" : "bridge offline", 240, 110, COLOR_WHITE);
    if (dashboard.online) tkCenter("web panel > Gelistirici: GitHub user", 240, 138, COLOR_MUTED);
  } else {
    gitCiBox();
    gitPrBox();
    gitContribBox();
  }
  termStatusBar(12, dashboard.online);  // PG_GIT
  gitDirty = false;
  markDisplayDirty();
}

// Redraw on new data and once a second (blinking running marker, ages).
void gitLoop() {
  static uint32_t lastPaint = 0;
  if (gitDirty || millis() - lastPaint >= 1000) { lastPaint = millis(); renderGitPage(); }
}
