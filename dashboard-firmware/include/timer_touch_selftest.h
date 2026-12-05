#pragma once
#include "timer_touch.h"
#define TIMER_CHECK(expression) do { if (!(expression)) return false; } while (0)
inline bool timerTouchSelfTest() {
  TimerTouch t;
  auto sample=[&](uint8_t n,int16_t x,int16_t y,int16_t x2,int16_t y2,uint32_t ms) {
    return t.sample(n,x,y,x2,y2,ms);
  };
  sample(1,80,180,0,0,0);sample(1,80,180,0,0,20);
  TIMER_CHECK(sample(0,0,0,0,0,150)==TimerAction::Toggle);
  TIMER_CHECK(sample(0,0,0,0,0,200)==TimerAction::None);
  sample(1,80,180,0,0,300);sample(1,80,180,0,0,320);
  TIMER_CHECK(sample(0,0,0,0,0,1050)==TimerAction::Break);
  sample(1,60,180,0,0,1100);sample(2,60,180,130,180,1120);
  sample(2,60,180,130,180,1140);sample(1,130,180,0,0,1160);
  TIMER_CHECK(sample(0,0,0,0,0,1180)==TimerAction::Reset);
  // One noisy dual-contact report must not reset or toggle the timer.
  sample(2,60,180,130,180,1200);
  TIMER_CHECK(sample(0,0,0,0,0,1280)==TimerAction::None);
  // Swipes, a second finger outside the timer, and long two-finger holds cancel.
  sample(1,40,180,0,0,1300);sample(1,90,180,0,0,1320);
  TIMER_CHECK(sample(0,0,0,0,0,1350)==TimerAction::None);
  sample(2,60,180,240,180,1400);sample(2,60,180,130,180,1420);
  TIMER_CHECK(sample(0,0,0,0,0,1450)==TimerAction::None);
  sample(2,60,180,130,180,1500);sample(2,60,180,130,180,1520);
  TIMER_CHECK(sample(0,0,0,0,0,2300)==TimerAction::None);
  sample(2,60,180,130,180,2310);sample(2,35,180,155,180,2330);
  TIMER_CHECK(sample(0,0,0,0,0,2350)==TimerAction::None);
  sample(1,80,180,0,0,2400);sample(1,80,180,0,0,2420);t.cancel();
  TIMER_CHECK(sample(0,0,0,0,0,2450)==TimerAction::None);
  sample(2,60,180,130,180,2500);sample(2,130,180,60,180,2520);
  TIMER_CHECK(sample(0,0,0,0,0,2600)==TimerAction::Reset);
  // Millisecond rollover still recognizes a short tap.
  sample(1,80,180,0,0,UINT32_MAX-20);sample(1,80,180,0,0,UINT32_MAX-1);
  TIMER_CHECK(sample(0,0,0,0,0,30)==TimerAction::Toggle);
  return true;
}
#undef TIMER_CHECK
