#pragma once
#include "boot_button.h"
#define BOOT_CHECK(expression) do { if (!(expression)) return false; } while (0)

inline bool bootButtonSelfTest() {
  BootButton button;
  button.begin(false, 0);
  // Contact bounce must not count as multiple presses.
  BOOT_CHECK(!button.update(true, 10));
  BOOT_CHECK(!button.update(false, 14));
  BOOT_CHECK(!button.update(true, 18));
  BOOT_CHECK(!button.update(true, 47));
  BOOT_CHECK(button.update(true, 48));
  BOOT_CHECK(!button.update(true, 5000)); // holding does not repeat
  BOOT_CHECK(!button.update(false, 5010));
  BOOT_CHECK(!button.update(true, 5015)); // release bounce cannot rearm
  BOOT_CHECK(!button.update(true, 5050));
  BOOT_CHECK(!button.update(false, 5100));
  BOOT_CHECK(!button.update(false, 5130));
  BOOT_CHECK(!button.update(true, 5140));
  BOOT_CHECK(button.update(true, 5170));
  // Ignore a button already held at startup.
  button.begin(true, 0);
  BOOT_CHECK(!button.update(true, 1000));
  BOOT_CHECK(!button.update(false, 1010));
  BOOT_CHECK(!button.update(false, 1040));
  BOOT_CHECK(!button.update(true, 1050));
  BOOT_CHECK(button.update(true, 1080));
  // Millisecond counter rollover must not affect debounce.
  button.begin(false, UINT32_MAX - 20);
  BOOT_CHECK(!button.update(true, UINT32_MAX - 10));
  BOOT_CHECK(!button.update(true, 18));
  BOOT_CHECK(button.update(true, 19));
  return true;
}
#undef BOOT_CHECK
