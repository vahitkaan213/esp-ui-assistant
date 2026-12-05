#pragma once
// v2.5 battery (Kaan 2026-11-26): 10000 mAh Li-ion on P6 (JST 1.25 2P).
// Board schematic (JC4827W543 "Lithium battery charging" + "Extended IO" blocks):
//   charger U2 = IP5306-type charge/boost IC (VIN/LED1-3/KEY/BAT/SW/VOUT pinout), KEY only on SW1;
//   BAT -> R26 33k -> node -> R27 100k -> GND, node -> R25 0R -> GPIO5 (ADC1_CH4).
// The charger is not on I2C, so firmware CANNOT stop charging at 4.0 V: the IC charges to its
// fixed 4.2 V. What firmware does: shows the usable window 3.70-4.00 V as 0-100 %, tells Kaan
// to unplug once the cell passes 4.00 V while charging, warns at 15 %, and puts the ESP into
// deep sleep at 3.70 V so the cell is not drained further.
// Included from main.cpp after dashboard_ui.h (uses the notification card queue).
#include <esp_sleep.h>

constexpr uint8_t BAT_PIN = 5;
constexpr uint16_t BAT_EMPTY_MV = 3700, BAT_FULL_MV = 4000;  // Kaan: min 3.7 V, max 4.0 V
constexpr uint16_t BAT_ABSENT_MV = 3400;   // below this: no cell connected (see batteryLoop)
constexpr uint16_t BAT_WAKE_MV = 3750;    // after a protective sleep, boot only above this
constexpr uint16_t BAT_LOW_PCT = 15;
constexpr uint16_t BAT_HIGH_WARN_MV = 4150;  // charger kept going well past the window
constexpr uint32_t BAT_SLEEP_CHECK_US = 10ULL * 60 * 1000000;  // re-check every 10 min while asleep

RTC_DATA_ATTR uint8_t batSleptForProtection = 0;
// Calibration (serial "bc<measured mV>"): divider/ADC error from one multimeter reading, in 1/10000.
uint16_t batCal = 10000;

struct BatteryState {
  bool present = false, charging = false, lowWarned = false, fullWarned = false, highWarned = false;
  uint16_t mv = 0;          // smoothed cell voltage
  uint16_t rawMv = 0;       // last averaged reading
  uint8_t pct = 0;          // 0..100 inside the 3.70-4.00 V window
  int16_t trendMv = 0;      // change over the last ~2 min
  uint32_t lowSince = 0;
  uint16_t avgMv = 0;       // smoothed reading even when no cell is detected (battery page)
} battery;
// Battery page graph: one smoothed reading per 15 s, last 30 min (v2.5.1).
constexpr uint8_t BAT_HIST = 120;
uint16_t batHist[BAT_HIST] = {};
uint8_t batHistCount = 0;
bool batteryPageDirty = false;

uint16_t batteryReadMv() {
  uint32_t sum = 0;
  for (uint8_t i = 0; i < 16; ++i) sum += analogReadMilliVolts(BAT_PIN);
  return uint16_t(uint64_t(sum / 16) * 133 * batCal / 1000000);  // divider: (33k + 100k) / 100k, then calibration
}

// Li-ion resting voltage -> charge, rescaled so 3.70 V = 0 % and 4.00 V = 100 %.
uint8_t batteryPercent(uint16_t mv) {
  static const uint16_t MV[] = {3700, 3750, 3800, 3850, 3900, 3950, 4000};
  static const uint8_t PCT[] = {0, 21, 38, 55, 72, 87, 100};
  if (mv <= MV[0]) return 0;
  for (uint8_t i = 1; i < sizeof(MV) / sizeof(MV[0]); ++i)
    if (mv <= MV[i]) return PCT[i - 1] + (PCT[i] - PCT[i - 1]) * (mv - MV[i - 1]) / (MV[i] - MV[i - 1]);
  return 100;
}

void batteryDeepSleep(const char *why) {
  Serial.printf("BATTERY sleep %s mv=%u\n", why, battery.mv);
  Serial.flush();
  batSleptForProtection = 1;
  ledcWrite(BACKLIGHT_CHANNEL, 0);
  esp_sleep_enable_timer_wakeup(BAT_SLEEP_CHECK_US);
  esp_deep_sleep_start();
}

// First thing in setup(): if the last sleep was for a flat cell and it is still flat, sleep again
// without starting the display/Wi-Fi. Plugging the charger raises the voltage, so the next check boots.
void batteryBootGuard() {
  { Preferences p; p.begin("battery", true); batCal = constrain(p.getUShort("cal", 10000), 7000, 13000); p.end(); }
  analogReadResolution(12);
  analogSetPinAttenuation(BAT_PIN, ADC_11db);
  const uint16_t mv = batteryReadMv();
  const bool protectWake = batSleptForProtection && esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER;
  batSleptForProtection = 0;
  if (protectWake && mv > BAT_ABSENT_MV && mv < BAT_WAKE_MV) {
    battery.mv = mv;
    batSleptForProtection = 1;
    esp_sleep_enable_timer_wakeup(BAT_SLEEP_CHECK_US);
    esp_deep_sleep_start();
  }
}

void batteryNotice(const char *title, const char *text) {
  DashboardNotice n{};
  strlcpy(n.app, "battery", sizeof(n.app));
  strlcpy(n.title, title, sizeof(n.title));
  strlcpy(n.text, text, sizeof(n.text));
  if (popupQueued < 4) popupQueue[popupQueued++] = n;
  if (!popupVisible && popupAllowed()) nextPopup();
}

void batteryLoop() {
  static uint32_t lastSample = 0, lastTrend = 0;
  static uint16_t history[8] = {};  // one sample per 15 s -> 2 min trend
  static uint8_t histCount = 0;
  if (lastSample && millis() - lastSample < 1000) return;
  lastSample = millis();
  battery.rawMv = batteryReadMv();
  battery.avgMv = battery.avgMv ? uint16_t((battery.avgMv * 7u + battery.rawMv + 4) / 8) : battery.rawMv;
  {
    static uint32_t lastHist = 0;
    if (!batHistCount || millis() - lastHist >= 15000) {
      lastHist = millis();
      if (batHistCount < BAT_HIST) batHist[batHistCount++] = battery.avgMv;
      else { memmove(batHist, batHist + 1, sizeof(batHist) - sizeof(batHist[0])); batHist[BAT_HIST - 1] = battery.avgMv; }
    }
    batteryPageDirty = true;
  }
  // 2026-11-26: with no cell on P6 the charger's BAT pin reads a steady ~3.25 V. A real cell is
  // put to sleep at 3.70 V long before it gets that low, so below 3.40 V counts as "no battery".
  const bool present = battery.rawMv > BAT_ABSENT_MV && battery.rawMv < 4500;
  if (!present) { battery.present = false; battery.mv = 0; histCount = 0; return; }
  if (!battery.present || !battery.mv) battery.mv = battery.rawMv;
  battery.present = true;
  battery.mv = uint16_t((battery.mv * 7u + battery.rawMv + 4) / 8);  // ~8 s smoothing
  if (millis() - lastTrend >= 15000 || !histCount) {
    lastTrend = millis();
    if (histCount < 8) history[histCount++] = battery.mv;
    else { memmove(history, history + 1, sizeof(history) - sizeof(history[0])); history[7] = battery.mv; }
    battery.trendMv = int16_t(battery.mv) - int16_t(history[0]);
  }
  // USB host connected = VBUS present = the charger runs. A wall charger has no USB host,
  // so a rising voltage counts too.
  battery.charging = bool(USB) || (histCount >= 8 && battery.trendMv >= 12);
  battery.pct = batteryPercent(battery.mv);

  char text[120];
  if (battery.charging) {
    battery.lowWarned = false; battery.lowSince = 0;
    if (battery.mv >= BAT_FULL_MV && !battery.fullWarned) {
      battery.fullWarned = true;
      snprintf(text, sizeof(text), "%u.%02u V reached. Unplug the charger: the board charges on to 4.2 V by itself.",
               battery.mv / 1000, battery.mv % 1000 / 10);
      batteryNotice("charged to 4.0 V", text);
      soundPlay(SND_FULL);
    }
    if (battery.mv >= BAT_HIGH_WARN_MV && !battery.highWarned) {
      battery.highWarned = true;
      snprintf(text, sizeof(text), "%u.%02u V, above your 4.0 V limit. Unplug the charger.", battery.mv / 1000,
               battery.mv % 1000 / 10);
      batteryNotice("battery above 4.15 V", text);
      soundPlay(SND_FULL);
    }
    return;
  }
  if (battery.mv < BAT_FULL_MV - 50) battery.fullWarned = battery.highWarned = false;
  if (battery.pct <= BAT_LOW_PCT && !battery.lowWarned) {
    battery.lowWarned = true;
    snprintf(text, sizeof(text), "%u%% (%u.%02u V). Below 3.70 V the screen goes to sleep to protect the cell.",
             battery.pct, battery.mv / 1000, battery.mv % 1000 / 10);
    batteryNotice("battery low", text);
    soundPlay(SND_LOW_BAT);
  }
  if (battery.mv <= BAT_EMPTY_MV) {
    if (!battery.lowSince) battery.lowSince = millis();
    if (millis() - battery.lowSince >= 60000) {  // a minute below 3.70 V, not a load dip
      termClear();
      snprintf(text, sizeof(text), "battery %u.%02u V", battery.mv / 1000, battery.mv % 1000 / 10);
      centerText(text, SCREEN_W / 2, 100, 3, TERM_RED);
      centerText("sleeping to protect the cell - plug in the charger", SCREEN_W / 2, 150, 1, COLOR_WHITE);
      displayDirty = true; flushDisplay();
      delay(3000);
      batteryDeepSleep("empty");
    }
  } else battery.lowSince = 0;
}

// Tab bar cell (terminal_theme.h): small battery outline + percentage, right-aligned at `right`.
// Returns the x where it starts so the caller can place the next item.
int16_t termBatteryCell(int16_t right) {
  if (!battery.present) return right;
  char text[8];
  snprintf(text, sizeof(text), "%u%%", battery.pct);
  const int16_t tw = int16_t(strlen(text)) * 6;
  const int16_t x = right - tw - 16;
  const uint16_t color = battery.charging ? TERM_ARCH : battery.mv >= BAT_FULL_MV ? TERM_GREEN
                         : battery.pct <= BAT_LOW_PCT ? TERM_RED : battery.pct <= 30 ? TERM_AMBER : TERM_GREEN;
  gfx->drawRect(x, TERM_BAR_Y + 3, 11, 6, color);
  gfx->fillRect(x + 11, TERM_BAR_Y + 5, 1, 2, color);
  const int16_t fill = (battery.pct * 9 + 50) / 100;
  if (fill) gfx->fillRect(x + 1, TERM_BAR_Y + 4, fill, 4, color);
  termText(text, x + 15, TERM_BAR_Y + 2, 1, battery.charging ? TERM_ARCH : COLOR_WHITE);
  return x;
}

// Brightness page ("bri"): one status line under the slider.
void renderBatteryLine() {
  gfx->fillRect(0, 232, SCREEN_W, 30, COLOR_BG);
  char text[80];
  if (!battery.present) snprintf(text, sizeof(text), "battery: not detected");
  else snprintf(text, sizeof(text), "battery %u%%  %u.%02u V  %s  (window 3.70-4.00 V)", battery.pct, battery.mv / 1000,
                battery.mv % 1000 / 10, battery.charging ? (battery.mv >= BAT_FULL_MV ? "charged - unplug" : "charging") : "on battery");
  centerText(text, SCREEN_W / 2, 240, 1, !battery.present ? COLOR_MUTED : battery.charging && battery.mv >= BAT_FULL_MV ? TERM_AMBER
             : battery.pct <= BAT_LOW_PCT ? TERM_RED : COLOR_WHITE);
}

// "bc<mV>": Kaan measured the cell with a multimeter; scale the reading to match. "bc0" resets.
void batteryCalibrate(uint32_t measuredMv) {
  const uint32_t before = batCal;
  batCal = 10000;
  const uint16_t raw = batteryReadMv();
  if (measuredMv && raw > 1000) batCal = constrain(measuredMv * 10000 / raw, 7000, 13000);
  Preferences p; p.begin("battery", false); p.putUShort("cal", batCal); p.end();
  battery.mv = batteryReadMv();  // restart smoothing at the corrected value
  battery.lowWarned = battery.fullWarned = battery.highWarned = false;
  Serial.printf("BATTERY cal %lu -> %u (raw %u mV, measured %lu mV)\n", (unsigned long)before, batCal, raw, (unsigned long)measuredMv);
}
