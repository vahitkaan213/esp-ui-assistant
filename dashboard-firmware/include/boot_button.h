#pragma once
#include <stdint.h>

// One event per debounced press. A key held during startup must lift first.
class BootButton {
 public:
  void begin(bool down, uint32_t now) {
    rawDown = stableDown = down;
    armed = !down;
    changedAt = now;
  }
  bool update(bool down, uint32_t now) {
    if (down != rawDown) { rawDown = down; changedAt = now; }
    if (rawDown == stableDown || uint32_t(now - changedAt) < 30) return false;
    stableDown = rawDown;
    if (!stableDown) { armed = true; return false; }
    if (!armed) return false;
    armed = false;
    return true;
  }
 private:
  bool rawDown = false, stableDown = false, armed = false;
  uint32_t changedAt = 0;
};
