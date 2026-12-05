#pragma once
// v2.7 (Kaan 2026-11-26: "Wi-Fi ile de calisacak hale getir"): one way to send a key.
// Plugged into a PC by USB -> USB HID as before. Otherwise (battery / charger) -> the
// bridge types it through a virtual keyboard (bridge/hid_inject.py). Same HID codes on
// both paths. Over Wi-Fi a key is a tap (press + release): no auto-repeat while held.
// Declared in main.cpp before keyboard_ui.h; included after dashboard_ui.h (command()).

bool hidUsbReady() { return bool(USB) && usbKeyboardStatus.ready(); }
bool hidReady() { return hidUsbReady() || dashboard.online; }

bool hidTap(uint8_t mods, uint8_t key, uint16_t consumer) {
  if (hidUsbReady()) {
    KeyReport report{}; report.modifiers = mods;
    if (consumer) {
      if (mods) { usbKeyboard.sendReport(&report); delay(8); }
      usbConsumer.press(consumer); delay(8); usbConsumer.release();
      if (mods) { delay(8); usbKeyboard.releaseAll(); }
    } else {
      report.keys[0] = key;
      usbKeyboard.sendReport(&report); delay(8); usbKeyboard.releaseAll();
    }
    return true;
  }
  if (!dashboard.online) return false;
  cJSON *root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "type", "hid");
  cJSON_AddNumberToObject(root, "mods", mods);
  cJSON_AddNumberToObject(root, "key", key);
  cJSON_AddNumberToObject(root, "consumer", consumer);
  return command(root);
}
