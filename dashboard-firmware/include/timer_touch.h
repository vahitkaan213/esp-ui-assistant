#pragma once
#include <stdint.h>

enum class TimerAction { None, Toggle, Break, Reset };

class TimerTouch {
 public:
  static bool inside(int16_t x,int16_t y) { return x>=0 && x<198 && y>=160 && y<240; }
  bool active() const { return held; }
  void cancel() { held = false; }
  TimerAction sample(uint8_t count,int16_t x,int16_t y,int16_t x2,int16_t y2,uint32_t now) {
    if (!count) {
      TimerAction result = TimerAction::None;
      if (held && !invalid) {
        const uint32_t duration = now - started;
        if (multi) {
          if (twoReports>=2 && duration<700) result=TimerAction::Reset;
        } else if (oneReports>=2) result=duration>=700 ? TimerAction::Break : TimerAction::Toggle;
      }
      held=false;
      return result;
    }
    if (!held) {
      held=true; invalid=false; multi=false; oneReports=twoReports=0;
      started=now; startX=x; startY=y;
    }
    if (count>2 || !inside(x,y) || (count==2 && !inside(x2,y2))) invalid=true;
    if (count==2) {
      const int16_t cx=(x+x2)/2, cy=(y+y2)/2;
      if (!multi) { multi=true; centerX=cx; centerY=cy; ax=x;ay=y;bx=x2;by=y2; }
      if (distance(cx,centerX)>20 || distance(cy,centerY)>20) invalid=true;
      const bool same=near(x,y,ax,ay) && near(x2,y2,bx,by);
      const bool swapped=near(x,y,bx,by) && near(x2,y2,ax,ay);
      if(!same && !swapped)invalid=true;
      if (twoReports<2) ++twoReports;
    } else if (count==1 && !multi) {
      if (distance(x,startX)>18 || distance(y,startY)>18) invalid=true;
      if (oneReports<2) ++oneReports;
    }
    return TimerAction::None;
  }
 private:
  static int16_t distance(int16_t a,int16_t b) { return a>b ? a-b : b-a; }
  static bool near(int16_t x,int16_t y,int16_t a,int16_t b) {return distance(x,a)<=18 && distance(y,b)<=18;}
  bool held=false, invalid=false, multi=false;
  uint8_t oneReports=0,twoReports=0;
  uint32_t started=0;
  int16_t startX=0,startY=0,centerX=0,centerY=0;
  int16_t ax=0,ay=0,bx=0,by=0;
};
