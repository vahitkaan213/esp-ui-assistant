#pragma once
// v2.3 tasks page (Kaan 2026-11-23): Eisenhower board, four columns like Kaan's
// reference screenshot, drawn in the hardcoded Arch terminal theme.
// v2.2 had one list with -/L/M/H priority; the same 0..3 `pri` field now holds the
// quadrant, so the bridge and saved tasks keep working:
//   pri 3 = important + urgent, 2 = important, 1 = urgent, 0 = neither (old "none").
// v2.3.1 (Kaan 10:15): text was too small and space was wasted. Only the tasks stay on
// the screen: no "+ new"/keyboard (add tasks in the web panel), no hint/message line,
// size-2 text, four 120 px columns touching each other (no gaps), coloured header
// bands, columns run to the bottom edge. The tab bar with the clock stays on top.
// Touch:
//  - tap the box on the left of a card: done / reopen;
//  - tap the card: select it -> action bar at the bottom (move < >, done, full, rm, x);
//    it disappears again when the selection is cleared;
//  - swipe a card left/right: move it to the neighbour column;
//  - swipe up/down inside a column: scroll that column.
// Delete needs two taps on "rm" within 3 s, so a stray tap never deletes.
// v2.3.2 (Kaan 10:25): size-2 text was a bit too big -> Terminus 8x16 (the Arch console
// font, include/term_font.h) for cards, headers and the action bar: 12 chars per line.
// Included from main.cpp after dashboard_ui.h (uses command(), popup, centerText).
#include "term_font.h"

// Draws printable ASCII in Terminus 8x16 straight into the canvas; returns the x after the text.
int16_t tkText(const char *s, int16_t x, int16_t y, uint16_t color) {
  uint16_t *fb = canvas->getFramebuffer();
  for (; *s; ++s, x += TERM_FONT_W) {
    const uint8_t c = uint8_t(*s);
    if (c < 32 || c > 126) continue;
    for (int16_t r = 0; r < TERM_FONT_H; ++r) {
      const int16_t py = y + r;
      if (py < 0 || py >= SCREEN_H) continue;
      const uint8_t bits = TERM_FONT[c - 32][r];
      for (int16_t b = 0; b < 8; ++b)
        if ((bits & (0x80 >> b)) && x + b >= 0 && x + b < SCREEN_W) fb[py * SCREEN_W + x + b] = color;
    }
  }
  return x;
}
void tkCenter(const char *s, int16_t cx, int16_t y, uint16_t color) { tkText(s, cx - int16_t(strlen(s)) * TERM_FONT_W / 2, y, color); }

bool tasksMode = false, tasksDirty = true;
uint8_t tasksColScroll[4] = {};
char tasksSelId[40] = "";
uint32_t tasksRmArmedUntil = 0;

constexpr int16_t TK_COLS = 4, TK_COL_W = SCREEN_W / TK_COLS;              // 120, no gaps
constexpr int16_t TK_HEAD_Y = TERM_BAR_H, TK_HEAD_H = 20;                  // coloured title band
constexpr int16_t TK_CARD_Y = TK_HEAD_Y + TK_HEAD_H;
// v2.3.3 (Kaan 10:28): card height follows the text: 1 line 26 px, 2 lines 43, 3 lines 60.
constexpr int16_t TK_LINE_STEP = 17, TK_CARD_PAD = 9;
constexpr int16_t TK_CHECK_W = 22;                                         // tap target of the done box
constexpr int16_t TK_LINE_CH = (TK_COL_W - TK_CHECK_W - 2) / TERM_FONT_W;  // 12 chars, Terminus 8x16
constexpr uint8_t TK_LINES = 3;
constexpr int16_t TK_BAR_H = 30, TK_BAR_Y = SCREEN_H - TK_BAR_H;           // action bar (selection only)
constexpr uint32_t TK_RM_MS = 3000;
// Column c shows tasks with pri == 3 - c.
const char *const TK_COL_TITLE[TK_COLS] = {"imp+urg", "imp !urg", "urg !imp", "!urg !imp"};
const char *const TK_COL_LONG[TK_COLS] = {"important + urgent", "important, not urgent", "urgent, not important", "neither"};
const uint16_t TK_COL_COLOR[TK_COLS] = {TERM_RED, TERM_ARCH, TERM_AMBER, COLOR_MUTED};
const char *const TK_ACTIONS[] = {"<", ">", "done", "full", "rm", "x"};
constexpr uint8_t TK_ACTION_COUNT = 6;
constexpr int16_t TK_ACTION_W = SCREEN_W / TK_ACTION_COUNT;                // 80 px each

inline uint8_t tasksColOf(const DashboardTask &t) { return 3 - min<uint8_t>(t.pri, 3); }
inline int16_t tasksColX(uint8_t c) { return c * TK_COL_W; }
int8_t tasksColAt(int16_t x) { return x >= 0 && x < SCREEN_W ? int8_t(x / TK_COL_W) : -1; }

// Tasks of one column: open first, then done (bridge order kept inside each group).
uint8_t tasksInCol(uint8_t col, uint8_t *out) {
  uint8_t n = 0;
  for (uint8_t pass = 0; pass < 2; ++pass)
    for (uint8_t i = 0; i < dashboard.taskCount; ++i)
      if (tasksColOf(dashboard.tasks[i]) == col && dashboard.tasks[i].done == bool(pass)) out[n++] = i;
  return n;
}

int tasksSelIndex() {
  if (!tasksSelId[0]) return -1;
  for (uint8_t i = 0; i < dashboard.taskCount; ++i) if (!strcmp(dashboard.tasks[i].id, tasksSelId)) return i;
  tasksSelId[0] = 0;  // the task is gone (deleted elsewhere)
  return -1;
}
bool tasksRmArmed() { return int32_t(millis() - tasksRmArmedUntil) < 0; }

// Word-wraps a title into TK_LINES lines of TK_LINE_CH chars; the last ends in ".." if cut.
uint8_t tasksWrap(const char *s, char (*lines)[TK_LINE_CH + 1]) {
  uint8_t n = 0;
  while (*s && n < TK_LINES) {
    while (*s == ' ') ++s;
    size_t len = strlen(s), cut = len <= size_t(TK_LINE_CH) ? len : TK_LINE_CH;
    if (len > size_t(TK_LINE_CH)) { size_t sp = TK_LINE_CH; while (sp > 2 && s[sp] != ' ') --sp; if (s[sp] == ' ') cut = sp; }
    memcpy(lines[n], s, cut); lines[n][cut] = 0;
    s += cut; ++n;
  }
  while (*s == ' ') ++s;
  if (*s && n == TK_LINES) {  // more text than fits: mark the cut
    const size_t l = strlen(lines[n - 1]);
    if (l >= size_t(TK_LINE_CH) - 1) { lines[n - 1][TK_LINE_CH - 2] = '.'; lines[n - 1][TK_LINE_CH - 1] = '.'; lines[n - 1][TK_LINE_CH] = 0; }
    else strcat(lines[n - 1], "..");
  }
  return n;
}

int16_t tasksCardH(const DashboardTask &t) {
  char lines[TK_LINES][TK_LINE_CH + 1];
  const uint8_t n = tasksWrap(t.label, lines);
  return TK_CARD_PAD + TK_LINE_STEP * max<uint8_t>(n, 1);
}

// First scroll position from which the rest of the column fits on screen.
uint8_t tasksLastScroll(const uint8_t *ids, uint8_t n) {
  int16_t room = SCREEN_H - TK_CARD_Y;
  uint8_t s = n;
  while (s > 0 && (room -= tasksCardH(dashboard.tasks[ids[s - 1]])) >= 0) --s;
  return s;
}

void tasksCard(const DashboardTask &t, int16_t x, int16_t y, int16_t h, uint16_t accent, bool selected) {
  if (selected) {
    gfx->fillRect(x + 1, y + 1, TK_COL_W - 1, h - 1, 0x18E3);  // dim terminal highlight
    gfx->drawRect(x + 1, y + 1, TK_COL_W - 1, h - 1, accent);
  }
  // Done box: green tick when done, column colour when open.
  const uint16_t box = t.done ? TERM_GREEN : accent;
  gfx->drawRect(x + 5, y + 7, 13, 13, box); gfx->drawRect(x + 6, y + 8, 11, 11, box);
  if (t.done)
    for (int8_t w = 0; w < 2; ++w) { gfx->drawLine(x + 8, y + 13 + w, x + 10, y + 16 + w, box); gfx->drawLine(x + 10, y + 16 + w, x + 15, y + 10 + w, box); }
  char lines[TK_LINES][TK_LINE_CH + 1];
  const uint8_t n = tasksWrap(t.label, lines);
  const uint16_t ink = t.done ? COLOR_MUTED : COLOR_WHITE;
  for (uint8_t l = 0; l < n; ++l) {
    const int16_t ly = y + 4 + l * TK_LINE_STEP;
    tkText(lines[l], x + TK_CHECK_W, ly, ink);
    if (t.done) gfx->drawFastHLine(x + TK_CHECK_W, ly + 8, int16_t(strlen(lines[l])) * TERM_FONT_W - 1, COLOR_MUTED);
  }
}

void renderTaskBoard() {
  const int sel = tasksSelIndex();
  uint8_t ids[MAX_TASKS];
  char label[16];
  for (uint8_t c = 0; c < TK_COLS; ++c) {
    const int16_t x = tasksColX(c);
    const uint16_t accent = TK_COL_COLOR[c];
    const uint8_t n = tasksInCol(c, ids);
    const uint8_t maxScroll = tasksLastScroll(ids, n);
    if (tasksColScroll[c] > maxScroll) tasksColScroll[c] = maxScroll;
    // Header band: column colour, bands of neighbouring columns touch.
    gfx->fillRect(x, TK_HEAD_Y, TK_COL_W, TK_HEAD_H, accent);
    tkText(TK_COL_TITLE[c], x + 5, TK_HEAD_Y + 1, TERM_BG);
    snprintf(label, sizeof(label), "%u", n);
    tkText(label, x + TK_COL_W - 5 - int16_t(strlen(label)) * TERM_FONT_W, TK_HEAD_Y + 1, TERM_BG);
    if (c) gfx->drawFastVLine(x, TK_CARD_Y, SCREEN_H - TK_CARD_Y, TERM_DIM);
    int16_t y = TK_CARD_Y;
    for (uint8_t k = tasksColScroll[c]; k < n; ++k) {
      const uint8_t i = ids[k];
      const int16_t h = tasksCardH(dashboard.tasks[i]);
      if (y + h > SCREEN_H) break;  // only whole cards
      tasksCard(dashboard.tasks[i], x, y, h, accent, int(i) == sel);
      gfx->drawFastHLine(x + 1, y + h - 1, TK_COL_W - 1, TERM_DIM);
      y += h;
    }
    // Thin scroll indicator on the column's right edge when it overflows.
    if (maxScroll) {
      const int16_t track = SCREEN_H - TK_CARD_Y, h = max<int16_t>(10, track * (n - maxScroll) / n);
      gfx->fillRect(x + TK_COL_W - 3, TK_CARD_Y + (track - h) * tasksColScroll[c] / maxScroll, 2, h, accent);
    }
  }

  // Action bar for the selected card (only while something is selected).
  if (sel >= 0) {
    gfx->fillRect(0, TK_BAR_Y, SCREEN_W, TK_BAR_H, TERM_BG);
    gfx->drawFastHLine(0, TK_BAR_Y, SCREEN_W, TK_COL_COLOR[tasksColOf(dashboard.tasks[sel])]);
    for (uint8_t a = 0; a < TK_ACTION_COUNT; ++a) {
      const int16_t bx = a * TK_ACTION_W, bw = TK_ACTION_W;
      const char *text = TK_ACTIONS[a];
      uint16_t color = COLOR_WHITE;
      if (a == 2) { text = dashboard.tasks[sel].done ? "reopen" : "done"; color = TERM_GREEN; }
      if (a == 4) { color = TERM_RED; if (tasksRmArmed()) { text = "rm?"; gfx->fillRect(bx + 1, TK_BAR_Y + 1, bw - 1, TK_BAR_H - 1, 0x6000); color = COLOR_WHITE; } }
      if ((a == 0 && tasksColOf(dashboard.tasks[sel]) == 0) || (a == 1 && tasksColOf(dashboard.tasks[sel]) == TK_COLS - 1)) color = TERM_DIM;
      if (a) gfx->drawFastVLine(bx, TK_BAR_Y + 1, TK_BAR_H - 1, TERM_DIM);
      tkCenter(text, bx + bw / 2, TK_BAR_Y + 7, color);
    }
  }
}

void renderTasksPage() {
  termClear();
  renderTaskBoard();
  termStatusBar(11, dashboard.online);
  tasksDirty = false;
  markDisplayDirty();
}

void tasksCommand(const char *type, const char *id, const char *key = nullptr, int value = 0) {
  cJSON *root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "type", type);
  if (id) cJSON_AddStringToObject(root, "id", id);
  if (key && !strcmp(key, "done")) cJSON_AddBoolToObject(root, key, value);
  else if (key) cJSON_AddNumberToObject(root, key, value);
  command(root);
}

void tasksRemoveLocal(uint8_t index) {
  for (uint8_t i = index + 1; i < dashboard.taskCount; ++i) dashboard.tasks[i - 1] = dashboard.tasks[i];
  --dashboard.taskCount;
}

void tasksToggle(DashboardTask &t) {
  t.done = !t.done;
  tasksCommand("task_toggle", t.id, "done", t.done);
}

void tasksMove(DashboardTask &t, int8_t dir) {
  const int8_t col = int8_t(tasksColOf(t)) + dir;
  if (col < 0 || col >= TK_COLS) return;
  t.pri = 3 - col;  // optimistic; the bridge confirms on the next state poll
  tasksCommand("task_priority", t.id, "pri", t.pri);
}

void tasksAction(uint8_t a) {
  const int sel = tasksSelIndex();
  if (sel < 0) return;
  DashboardTask &t = dashboard.tasks[sel];
  if (a != 4) tasksRmArmedUntil = 0;
  switch (a) {
    case 0: tasksMove(t, -1); break;
    case 1: tasksMove(t, +1); break;
    case 2: tasksToggle(t); break;
    case 3:  // whole title in the notification card
      memset(&popup, 0, sizeof(popup));
      strlcpy(popup.app, TK_COL_LONG[tasksColOf(t)], sizeof(popup.app));
      strlcpy(popup.text, t.label, sizeof(popup.text));
      popupOffset = 0; popupVisible = true; popupUntil = millis() + 8000;
      break;
    case 4:
      if (tasksRmArmed()) {
        tasksCommand("task_delete", t.id);
        tasksRemoveLocal(sel);
        tasksSelId[0] = 0; tasksRmArmedUntil = 0;
      } else tasksRmArmedUntil = millis() + TK_RM_MS;
      break;
    default: tasksSelId[0] = 0; break;
  }
}

// Card under (x, y), or -1. Returns the task index.
int tasksCardAt(int16_t x, int16_t y) {
  const int8_t c = tasksColAt(x);
  if (c < 0 || y < TK_CARD_Y) return -1;
  uint8_t ids[MAX_TASKS];
  const uint8_t n = tasksInCol(c, ids);
  int16_t top = TK_CARD_Y;
  for (uint8_t k = tasksColScroll[c]; k < n; ++k) {
    const int16_t h = tasksCardH(dashboard.tasks[ids[k]]);
    if (top + h > SCREEN_H) break;
    if (y < top + h) return ids[k];
    top += h;
  }
  return -1;
}

void tasksTap(int16_t x, int16_t y) {
  tasksDirty = true;
  if (tasksSelIndex() >= 0 && y >= TK_BAR_Y) { tasksAction(uint8_t(min<int16_t>(x / TK_ACTION_W, TK_ACTION_COUNT - 1))); return; }
  tasksRmArmedUntil = 0;
  const int8_t c = tasksColAt(x);
  const int i = tasksCardAt(x, y);
  if (i < 0) { tasksSelId[0] = 0; return; }
  DashboardTask &t = dashboard.tasks[i];
  if (x < tasksColX(c) + TK_CHECK_W) { tasksToggle(t); return; }
  if (!strcmp(tasksSelId, t.id)) tasksSelId[0] = 0;  // tap again: deselect
  else strlcpy(tasksSelId, t.id, sizeof(tasksSelId));
}

void tasksSwipe(int16_t startX, int16_t startY, int16_t dx, int16_t dy) {
  tasksDirty = true;
  const int8_t c = tasksColAt(startX);
  if (c < 0) return;
  if (abs(dy) > abs(dx)) {  // vertical: scroll this column by 2 cards
    uint8_t ids[MAX_TASKS];
    const uint8_t n = tasksInCol(c, ids), last = tasksLastScroll(ids, n);
    tasksColScroll[c] = dy < 0 ? min<uint8_t>(last, tasksColScroll[c] + 2) : (tasksColScroll[c] > 2 ? tasksColScroll[c] - 2 : 0);
    return;
  }
  if (abs(dx) < 40) return;  // threshold: short drags do nothing
  const int i = tasksCardAt(startX, startY);
  if (i < 0) return;
  DashboardTask &t = dashboard.tasks[i];
  strlcpy(tasksSelId, t.id, sizeof(tasksSelId));  // keep it selected so it can be moved again
  tasksMove(t, dx > 0 ? 1 : -1);
}

void tasksLoop() {
  static uint32_t lastSig = 0, lastMinute = 0;
  static bool lastArmed = false;
  uint32_t sig = dashboard.revision * 31 + dashboard.taskCount * 7 + uint32_t(dashboard.online);
  const bool armed = tasksRmArmed();
  const uint32_t minute = time(nullptr) / 60;  // keeps the clock in the tab bar current
  if (tasksDirty || sig != lastSig || armed != lastArmed || minute != lastMinute) {
    lastSig = sig; lastArmed = armed; lastMinute = minute;
    renderTasksPage();
  }
}
