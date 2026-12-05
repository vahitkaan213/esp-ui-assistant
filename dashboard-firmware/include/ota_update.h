#pragma once
// v2.5 Wi-Fi firmware update (Kaan 2026-11-26: the device runs standalone on its battery).
// ArduinoOTA with a password (secrets.h OTA_PASSWORD); host side: tools/ota_upload.py or
// `pio run -e ota -t upload`. Needs the two-slot partition table (min_spiffs.csv), which one
// USB flash installs; after that USB is optional. Included from main.cpp after terminal_theme.h.
#include <ArduinoOTA.h>
#include <ESPmDNS.h>

#ifndef FW_VERSION
#define FW_VERSION "2.6.0"
#endif
constexpr char OTA_HOSTNAME[] = "esp-ui";
bool otaStarted = false, otaRunning = false;
uint8_t otaShownPct = 255;

void otaScreen(const char *title, uint8_t pct, uint16_t color) {
  termClear();
  centerText(title, SCREEN_W / 2, 70, 3, color);
  termBar(SCREEN_W / 2 - 6 * 2 * 17, 130, 32, uint16_t(pct) * 10, 2, color);
  char text[48];
  snprintf(text, sizeof(text), "%u%%   v" FW_VERSION " -> new", pct);
  centerText(text, SCREEN_W / 2, 170, 2, COLOR_WHITE);
  centerText("do not unplug or turn off", SCREEN_W / 2, 210, 1, COLOR_MUTED);
  displayDirty = true;
  flushDisplay();
}

void otaLoop() {
  if (!otaStarted) {
    if (WiFi.status() != WL_CONNECTED) return;
    ArduinoOTA.setHostname(OTA_HOSTNAME);
    ArduinoOTA.setPassword(OTA_PASSWORD);
    ArduinoOTA.onStart([] {
      otaRunning = true; otaShownPct = 255;
      Serial.println("OTA start");
      otaScreen("wifi update", 0, TERM_ARCH);
    });
    ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
      esp_task_wdt_reset();  // handle() blocks the loop for the whole transfer
      const uint8_t pct = total ? uint8_t(uint64_t(done) * 100 / total) : 0;
      if (pct != otaShownPct && (pct % 2 == 0 || pct == 100)) { otaShownPct = pct; otaScreen("wifi update", pct, TERM_ARCH); }
    });
    ArduinoOTA.onEnd([] {
      Serial.println("OTA done, rebooting");
      otaScreen("update ok - rebooting", 100, TERM_GREEN);
    });
    ArduinoOTA.onError([](ota_error_t error) {
      otaRunning = false;
      Serial.printf("OTA error %u\n", unsigned(error));
      otaScreen("update failed", otaShownPct == 255 ? 0 : otaShownPct, TERM_RED);
      delay(2500);
      renderCurrentPage();
    });
    ArduinoOTA.begin();
    otaStarted = true;
    Serial.printf("OTA ready: %s.local / %s\n", OTA_HOSTNAME, WiFi.localIP().toString().c_str());
    return;
  }
  ArduinoOTA.handle();
}
