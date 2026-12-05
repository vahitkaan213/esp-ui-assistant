#pragma once
// Full-screen INFO page: host (Steam Machine) stats from the bridge's
// "system" field. Included from main.cpp after dashboard_ui.h (uses uiText,
// centerText, CARD_EDGE and the `dashboard` state).
// Like the wallpaper page it keeps settingsMode set so popups stay suppressed.

bool infoMode = false;

void infoRate(char *dest, size_t count, int32_t kb) {
  if (kb < 0) strlcpy(dest, "--", count);
  else if (kb < 1000) snprintf(dest, count, "%ldK", long(kb));
  else snprintf(dest, count, "%ld.%ldM", long(kb / 1024), long(kb % 1024 * 10 / 1024));
}

void rightText(const char *value, int16_t right, int16_t y, uint8_t scale, uint16_t color) {
  // The classic font leaves one blank column after each glyph.
  uiText(value, right - int16_t(strlen(value)) * 6 * scale + scale, y, scale, color);
}

// One half of the screen: label + temperature, big load, extra line, sparkline.
void infoColumn(int16_t x, const char *label, int16_t load, int16_t temp, const uint8_t *hist, const char *extra) {
  constexpr int16_t W = 220;
  char value[16];
  uiText(label, x, 46, 3, COLOR_LILAC);
  if (temp >= 0) snprintf(value, sizeof(value), "%dC", temp); else strlcpy(value, "--C", sizeof(value));
  rightText(value, x + W, 46, 3, temp >= 85 ? COLOR_PINK : COLOR_WHITE);
  if (load >= 0) snprintf(value, sizeof(value), "%d%%", load); else strlcpy(value, "--", sizeof(value));
  uiText(value, x, 78, 7, COLOR_WHITE);
  if (extra[0]) uiText(extra, x, 134, 2, COLOR_LILAC);
  // Last minute of load: 40 bars, 5 px pitch, 0..100% on 44 px.
  constexpr int16_t TOP = 156, H = 44;
  gfx->drawFastHLine(x, TOP + H, W, CARD_EDGE);
  for (uint8_t i = 0; i < SYSTEM_HISTORY; ++i) {
    const int16_t h = (hist[i] * H + 50) / 100;
    if (h) gfx->fillRect(x + 10 + i * 5, TOP + H - h, 4, h, hist[i] >= 90 ? COLOR_PINK : COLOR_LILAC);
  }
}

void infoStat(int16_t x, const char *label, const char *value) {
  uiText(label, x, 216, 1, COLOR_LILAC);
  uiText(value, x, 230, 2, COLOR_WHITE);
}

void renderInfoPage() {
  termClear();  // v2.1: no picture underneath, so the v2 darkening pass is gone
  const SystemStats &st = dashboard.system;
  char text[32];
  tm local{};
  const time_t now = time(nullptr);
  if (now >= 1577836800 && localtime_r(&now, &local)) {
    strftime(text, sizeof(text), "%H:%M", &local);
  }

  if (!dashboard.online || !st.valid) {
    centerText(dashboard.online ? "no sensor data" : "bridge offline", SCREEN_W / 2, 130, 3, COLOR_MUTED);
  } else {
    char power[16] = "", mhz[16] = "";
    if (st.power >= 0) snprintf(power, sizeof(power), "PWR %dW", st.power);
    if (st.gpuMhz >= 0) snprintf(mhz, sizeof(mhz), "%d MHZ", st.gpuMhz);
    infoColumn(12, "CPU", st.cpu, st.cpuTemp, st.cpuHist, power);
    infoColumn(248, "GPU", st.gpu, st.gpuTemp, st.gpuHist, mhz);
    gfx->drawFastVLine(240, 46, 154, CARD_EDGE);

    if (st.ramUsed >= 0 && st.ramTotal > 0)
      snprintf(text, sizeof(text), "%ld.%ld/%ldG", long(st.ramUsed / 1024), long(st.ramUsed % 1024 * 10 / 1024),
               long((st.ramTotal + 512) / 1024));
    else strlcpy(text, "--", sizeof(text));
    infoStat(12, "RAM", text);
    if (st.fan >= 0) snprintf(text, sizeof(text), "%d RPM", st.fan); else strlcpy(text, "--", sizeof(text));
    infoStat(130, "FAN", text);
    infoRate(text, sizeof(text), st.netDown);
    infoStat(248, "DOWNLOAD", text);
    infoRate(text, sizeof(text), st.netUp);
    infoStat(366, "UPLOAD", text);
  }
  termStatusBar(7, dashboard.online);
  infoNeedsPaint = false;
  markDisplayDirty();
}
