#pragma once
// v2.5.1 BATTERY page ("bat", Kaan 2026-11-26: "batarya verisini, sarj olup olmadigini gosteren
// ekran"). Read-only, full screen. Shows the raw measurement too, so a wrong/absent reading is
// visible instead of hidden. Also serves GET /battery over Wi-Fi (port 80) so the reading can be
// checked while the board runs on a charger without the PC's USB.
// <WebServer.h> is included at the top of main.cpp (it cannot be included inside the namespace).

bool batteryMode = false;
void wifiLinkRoutes();
WebServer batteryWeb(80);
bool batteryWebStarted = false;

// Kaan 2026-11-26: the page shows whatever the sensor reads, raw, never "no battery".
// (Alerts and the protective sleep still ignore readings under 3.40 V; see battery.h.)
bool batteryPageCharging() { return bool(USB) || (batHistCount >= 8 && battery.trendMv >= 12); }
const char *batteryStateText(uint16_t mv, uint8_t pct, uint16_t &color) {
  const bool charging = batteryPageCharging();
  if (charging && mv >= BAT_FULL_MV) { color = TERM_AMBER; return "CHARGED - UNPLUG"; }
  if (charging) { color = TERM_ARCH; return "CHARGING"; }
  if (pct <= BAT_LOW_PCT) { color = TERM_RED; return "LOW"; }
  color = TERM_GREEN; return "ON BATTERY";
}

void renderBatteryPage() {
  termClear();
  char text[64];
  uint16_t stateColor;
  const uint16_t mv = battery.avgMv;         // raw reading, smoothed only against ADC noise
  const uint8_t pct = batteryPercent(mv);
  const char *state = batteryStateText(mv, pct, stateColor);

  // Hero: percentage + voltage, state line under it.
  snprintf(text, sizeof(text), "%u%%", pct);
  termText(text, 20, 26, 7, stateColor);
  snprintf(text, sizeof(text), "%u.%02u V", mv / 1000, mv % 1000 / 10);
  termText(text, 250, 30, 4, COLOR_WHITE);
  termText(state, 250, 70, 2, stateColor);
  // Window bar 3.70 .. 4.00 V.
  termBar(20, 92, 30, uint16_t(pct * 10), 2, stateColor);
  termText("3.70V", 20, 112, 1, COLOR_MUTED);
  termText("4.00V", 20 + 31 * 12 - 30, 112, 1, COLOR_MUTED);

  // Last 30 min (one point per 15 s), auto-scaled, at least 100 mV tall.
  termBox(16, 130, 300, 132, "last 30 min");
  uint16_t lo = 65535, hi = 0;
  for (uint8_t i = 0; i < batHistCount; ++i) { lo = min(lo, batHist[i]); hi = max(hi, batHist[i]); }
  if (batHistCount) {
    if (hi - lo < 100) { const uint16_t mid = (hi + lo) / 2; lo = mid - 50; hi = mid + 50; }
    constexpr int16_t GX = 24, GY = 142, GW = 240, GH = 110;
    for (uint8_t i = 0; i < batHistCount; ++i) {
      const int16_t h = int16_t(uint32_t(batHist[i] - lo) * GH / (hi - lo));
      gfx->fillRect(GX + i * 2, GY + GH - h, 2, max<int16_t>(h, 1), COLOR_LILAC);
    }
    snprintf(text, sizeof(text), "%u.%02u", hi / 1000, hi % 1000 / 10); termText(text, 270, 142, 1, COLOR_MUTED);
    snprintf(text, sizeof(text), "%u.%02u", lo / 1000, lo % 1000 / 10); termText(text, 270, 246, 1, COLOR_MUTED);
  }

  // Raw details (what the ADC really sees).
  termBox(326, 130, 138, 132, "sensor");
  int16_t y = 142;
  auto row = [&](const char *label, const char *value, uint16_t color = COLOR_WHITE) {
    termText(label, 334, y, 1, COLOR_MUTED); termText(value, 334, y + 10, 1, color); y += 24;
  };
  snprintf(text, sizeof(text), "%u mV  (2 min %+d)", battery.rawMv, battery.trendMv); row("reading", text);
  snprintf(text, sizeof(text), "%u mV", analogReadMilliVolts(BAT_PIN)); row("gpio5 pin", text);
  snprintf(text, sizeof(text), "%u.%04u", batCal / 10000, batCal % 10000); row("calibration", text, batCal == 10000 ? COLOR_MUTED : COLOR_WHITE);
  row("usb host (pc)", bool(USB) ? "yes" : "no", bool(USB) ? TERM_ARCH : COLOR_MUTED);
  snprintf(text, sizeof(text), "wifi %s", WiFi.localIP().toString().c_str()); row("web: /battery", text, COLOR_MUTED);

  termStatusBar(PG_BATTERY, bridgeOnline());
  markDisplayDirty();
  batteryPageDirty = false;
}

// Constant-time comparison so response timing does not leak how much of a secret matched.
inline bool secretEquals(const String &got, const char *want) {
  const size_t n = strlen(want);
  uint8_t diff = got.length() != n;
  for (size_t i = 0; i < n; ++i) diff |= uint8_t(i < got.length() ? got[i] : 0) ^ uint8_t(want[i]);
  return diff == 0;
}
inline bool bridgeAuthorized(const String &header) {
  return header.startsWith("Bearer ") && secretEquals(header.substring(7), BRIDGE_TOKEN);
}

// GET /battery -> JSON; POST /battery/cal?mv=<measured> with "Authorization: Bearer <bridge token>" -> calibrate.
// (Previously the OTA password was sent in the URL; it no longer leaves secrets.h.)
void batteryWebLoop() {
  if (!batteryWebStarted) {
    if (WiFi.status() != WL_CONNECTED) return;
    batteryWeb.on("/battery", HTTP_GET, [] {
      char json[360];
      snprintf(json, sizeof(json),
               "{\"present\":%s,\"mv\":%u,\"avg_mv\":%u,\"raw_mv\":%u,\"pin_mv\":%u,\"pct\":%u,\"charging\":%s,"
               "\"trend_mv\":%d,\"usb_host\":%s,\"cal\":%u,\"uptime_s\":%lu,\"fw\":\"" FW_VERSION "\"}",
               battery.present ? "true" : "false", battery.mv, battery.avgMv, battery.rawMv, analogReadMilliVolts(BAT_PIN),
               battery.pct, battery.charging ? "true" : "false", battery.trendMv, bool(USB) ? "true" : "false", batCal,
               millis() / 1000);
      batteryWeb.send(200, "application/json", json);
    });
    batteryWeb.on("/battery/cal", HTTP_POST, [] {
      if (!bridgeAuthorized(batteryWeb.header("Authorization"))) { batteryWeb.send(401, "text/plain", "token"); return; }
      batteryCalibrate(batteryWeb.arg("mv").toInt());
      batteryWeb.send(200, "text/plain", String("cal=") + batCal);
    });
    wifiLinkRoutes();  // v2.7 /page and /wallpaper for the bridge (main.cpp)
    batteryWeb.begin();
    batteryWebStarted = true;
    return;
  }
  batteryWeb.handleClient();
}
