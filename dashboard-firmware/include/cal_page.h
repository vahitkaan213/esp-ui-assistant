#pragma once
// v2.4 CAL page (Kaan 2026-11-23: developer desk features). Read-only, full screen.
// - next: countdown to the next meeting, or "ends in" + progress while one runs
//   (the "end meetings on time" idea from the Stream Deck iCal plugin)
// - month: small Monday-first month grid, today in Arch blue, days with events marked
// - agenda: the following events
// Data: bridge/dev_feeds.py reads the iCal URL set in the web panel; the bridge also
// posts a notification card 5 minutes before each meeting.
// Included from main.cpp after git_page.h (uses devAgo, devFit, devMix, tkText).

bool calMode = false;
bool calDirty = false;

// "45m", "2h05m", "3d"
void calSpan(char *dest, size_t n, int32_t seconds) {
  const int32_t m = (max<int32_t>(seconds, 0) + 59) / 60;
  if (m < 60) snprintf(dest, n, "%ldm", long(m));
  else if (m < 24 * 60) snprintf(dest, n, "%ldh%02ldm", long(m / 60), long(m % 60));
  else snprintf(dest, n, "%ldd", long(m / 1440));
}

void calHm(char *dest, size_t n, uint32_t epoch) {
  const time_t t = time_t(epoch); tm local{};
  localtime_r(&t, &local);
  strftime(dest, n, "%H:%M", &local);
}

void calNextBox(int32_t now) {
  const DevState &d = dashboard.dev;
  termBox(6, 20, 300, 130, "next");
  const CalEvent *ev = nullptr;
  for (uint8_t i = 0; i < d.eventCount; ++i)
    if (!d.events[i].allDay && int32_t(d.events[i].end) > now) { ev = &d.events[i]; break; }
  if (!ev) {
    tkCenter(d.eventCount ? "only all-day events" : "nothing scheduled", 156, 70, TERM_GREEN);
    tkCenter("free time", 156, 94, COLOR_MUTED);
    return;
  }
  char line[48], a[8], b[8];
  const bool running = int32_t(ev->start) <= now;
  if (running) {
    termText("NOW", 16, 32, 2, TERM_AMBER);
    const int32_t left = int32_t(ev->end) - now;
    calSpan(a, sizeof(a), left);
    snprintf(line, sizeof(line), "ends in %s", a);
    termText(line, 16, 54, 3, left < 300 ? TERM_RED : TERM_AMBER);
    const int32_t total = max<int32_t>(1, int32_t(ev->end - ev->start));
    const int16_t w = int16_t(int32_t(280) * constrain(now - int32_t(ev->start), 0, total) / total);
    gfx->drawRect(14, 84, 284, 8, TERM_DIM);
    gfx->fillRect(16, 86, w, 4, left < 300 ? TERM_RED : TERM_AMBER);
  } else {
    const int32_t until = int32_t(ev->start) - now;
    calSpan(a, sizeof(a), until);
    snprintf(line, sizeof(line), "in %s", a);
    termText(line, 16, 34, 4, until < 300 ? TERM_RED : until < 900 ? TERM_AMBER : TERM_GREEN);
  }
  devFit(line, sizeof(line), ev->title, 35);
  tkText(line, 16, 100, COLOR_WHITE);
  calHm(a, sizeof(a), ev->start); calHm(b, sizeof(b), ev->end);
  int16_t x = tkText(a, 16, 122, TERM_ARCH);
  x = tkText("-", x, 122, COLOR_MUTED);
  x = tkText(b, x, 122, TERM_ARCH);
  if (ev->where[0]) { devFit(line, sizeof(line), ev->where, (296 - x - 16) / TERM_FONT_W); tkText(line, x + 16, 122, COLOR_MUTED); }
}

void calMonthBox(const tm &today) {
  char title[20];
  strftime(title, sizeof(title), "%b %Y", &today);
  termBox(312, 20, 162, 130, title);
  static const char *const WD[7] = {"M", "T", "W", "T", "F", "S", "S"};
  constexpr int16_t X0 = 318, CW = 22, Y0 = 32, RH = 16;
  for (uint8_t i = 0; i < 7; ++i) termText(WD[i], X0 + i * CW + 8, Y0, 1, i >= 5 ? TERM_AMBER : COLOR_MUTED);
  tm first = today; first.tm_mday = 1; first.tm_hour = 12; mktime(&first);
  const int firstCol = (first.tm_wday + 6) % 7;  // Monday = 0
  static const uint8_t DAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const int year = today.tm_year + 1900;
  const int monthDays = DAYS[today.tm_mon] + (today.tm_mon == 1 && ((year % 4 == 0 && year % 100) || year % 400 == 0));
  // Days of this month that have an event in the feed (only the next ~8 days are known).
  uint32_t marked = 0;
  for (uint8_t i = 0; i < dashboard.dev.eventCount; ++i) {
    const time_t t = time_t(dashboard.dev.events[i].start); tm e{};
    localtime_r(&t, &e);
    if (e.tm_mon == today.tm_mon && e.tm_year == today.tm_year) marked |= 1UL << e.tm_mday;
  }
  char num[4];
  for (int day = 1; day <= monthDays; ++day) {
    const int cell = firstCol + day - 1;
    const int16_t x = X0 + (cell % 7) * CW, y = Y0 + 14 + (cell / 7) * RH;
    snprintf(num, sizeof(num), "%2d", day);
    const bool isToday = day == today.tm_mday;
    if (isToday) gfx->fillRect(x + 2, y - 3, 18, 13, TERM_ARCH);
    termText(num, x + 5, y, 1, isToday ? TERM_BG : day < today.tm_mday ? TERM_DIM : COLOR_WHITE);
    if (marked & (1UL << day)) gfx->fillRect(x + 9, y + 10, 4, 2, isToday ? COLOR_WHITE : TERM_GREEN);
  }
}

void calAgendaBox(int32_t now, const tm &today) {
  const DevState &d = dashboard.dev;
  char title[32] = "agenda";
  const int32_t age = devAge(d.calAge);
  const bool stale = !dashboard.online || age > 1800;
  char ago[8]; devAgo(ago, sizeof(ago), age);
  if (d.calError[0]) snprintf(title, sizeof(title), "agenda  %s %s", d.calError, ago);
  else if (!dashboard.online) snprintf(title, sizeof(title), "agenda  offline %s", ago);
  else if (stale) snprintf(title, sizeof(title), "agenda  stale %s", ago);
  termBox(6, 160, 468, 106, title, TERM_DIM, d.calError[0] || stale ? TERM_AMBER : TERM_ARCH);
  // Skip the event already shown in "next".
  bool skipped = false;
  uint8_t row = 0;
  char line[64], day[12], hm[8];
  for (uint8_t i = 0; i < d.eventCount && row < 5; ++i) {
    const CalEvent &ev = d.events[i];
    if (int32_t(ev.end) <= now) continue;
    if (!skipped && !ev.allDay) { skipped = true; continue; }
    const time_t t = time_t(ev.start); tm e{};
    localtime_r(&t, &e);
    const bool sameDay = e.tm_yday == today.tm_yday && e.tm_year == today.tm_year;
    if (sameDay) strlcpy(day, "today ", sizeof(day)); else strftime(day, sizeof(day), "%a %d", &e);
    if (ev.allDay) strlcpy(hm, "all-d", sizeof(hm)); else calHm(hm, sizeof(hm), ev.start);
    const int16_t y = 170 + row * 19;
    const bool running = !ev.allDay && int32_t(ev.start) <= now;
    int16_t x = tkText(day, 14, y, sameDay ? TERM_ARCH : COLOR_MUTED);
    x = tkText(hm, x + 8, y, running ? TERM_AMBER : COLOR_WHITE);
    devFit(line, sizeof(line), ev.title, (466 - x - 12) / TERM_FONT_W);
    tkText(line, x + 12, y, sameDay ? COLOR_WHITE : COLOR_MUTED);
    ++row;
  }
  if (!row) tkCenter("no more events this week", 240, 204, COLOR_MUTED);
}

void renderCalPage() {
  termClear();
  const DevState &d = dashboard.dev;
  const int32_t now = devNowEpoch();
  tm today{};
  const time_t t = time(nullptr);
  if (!d.calConfigured || now < 0 || !localtime_r(&t, &today)) {
    termBox(6, 20, 468, 246, "cal");
    tkCenter(!dashboard.online ? "bridge offline" : now < 0 ? "waiting for time" : "calendar not set up", 240, 110, COLOR_WHITE);
    if (dashboard.online && now >= 0) tkCenter("web panel > Gelistirici: iCal address", 240, 138, COLOR_MUTED);
  } else {
    calNextBox(now);
    calMonthBox(today);
    calAgendaBox(now, today);
  }
  termStatusBar(13, dashboard.online);  // PG_CAL
  calDirty = false;
  markDisplayDirty();
}

void calLoop() {
  static uint32_t lastPaint = 0;
  if (calDirty || millis() - lastPaint >= 1000) { lastPaint = millis(); renderCalPage(); }
}
