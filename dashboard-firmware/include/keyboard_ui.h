#pragma once
uint8_t keyboardModifiers=0;
bool keyboardSymbols=false,keyboardDirty=true,keyboardConnected=false;
int keyboardCandidate=-1,keyboardHeld=-1;
uint8_t keyboardSamples=0;
bool keyboardBlocked=false,keyboardReportDown=false,keyboardConsumeModifiers=false;
uint32_t keyboardLastSample=0;

void keyboardEndContact() {
  if(keyboardReportDown && USB)usbKeyboard.releaseAll();
  if(keyboardConsumeModifiers)keyboardModifiers=0;
  keyboardReportDown=false;keyboardConsumeModifiers=false;
  keyboardCandidate=keyboardHeld=-1;keyboardSamples=0;
  keyboardDirty=true;
}

void keyboardReset() {
  keyboardEndContact();keyboardModifiers=0;keyboardSymbols=false;keyboardBlocked=false;
}

void keyboardTouchSample(int8_t count,int16_t x,int16_t y,uint32_t now) {
  keyboardLastSample=now;
  if(!count) {keyboardEndContact();keyboardBlocked=false;return;}
  if(count!=1) {keyboardEndContact();keyboardBlocked=true;return;}
  if(keyboardBlocked)return;
  const int hit=kbdHit(x,y);
  if(keyboardHeld>=0) {
    if(hit!=keyboardHeld) {keyboardEndContact();keyboardBlocked=true;}
    return;
  }
  if(hit<0) {keyboardEndContact();keyboardBlocked=true;return;}
  if(hit!=keyboardCandidate) {keyboardCandidate=hit;keyboardSamples=1;return;}
  if(++keyboardSamples<2)return;
  keyboardHeld=hit;
  const KbdKey k=kbdKey(hit,keyboardModifiers,keyboardSymbols);
  switch(k.action) {
    case KbdAction::Shift:keyboardModifiers^=2;break;
    case KbdAction::Ctrl:keyboardModifiers^=1;break;
    case KbdAction::Alt:keyboardModifiers^=4;break;
    case KbdAction::Gui:keyboardModifiers^=8;break;
    case KbdAction::Symbols:keyboardSymbols=!keyboardSymbols;break;
    case KbdAction::Key:
      if(keyboardMode && k.usage && hidUsbReady()) {  // USB: held until the finger lifts (host repeats)
        KeyReport report{};report.modifiers=keyboardModifiers|k.modifiers;report.keys[0]=k.usage;
        usbKeyboard.sendReport(&report);keyboardReportDown=true;keyboardConsumeModifiers=true;
      } else if(keyboardMode && k.usage && hidReady()) {  // v2.7 Wi-Fi: one tap per press
        hidTap(keyboardModifiers|k.modifiers,k.usage);keyboardConsumeModifiers=true;
      }
      break;
  }
  keyboardDirty=true;
}

void keyboardLoop() {
  const bool connected=hidReady();
  static bool usbShown=false;
  if(hidUsbReady()!=usbShown) {usbShown=hidUsbReady();keyboardDirty=true;}  // USB <-> WIFI header
  if(connected!=keyboardConnected) {
    keyboardConnected=connected;
    if(!connected) {
      const bool active=keyboardHeld>=0 || keyboardCandidate>=0 || keyboardBlocked;
      keyboardReset();keyboardBlocked=active;
    }
    keyboardDirty=true;
  }
  if((keyboardHeld>=0 || keyboardCandidate>=0) && millis()-keyboardLastSample>TOUCH_LOST_MS) {
    keyboardEndContact();keyboardBlocked=true;
  }
}

void renderKeyboardPage() {
  gfx->draw16bitRGBBitmap(0,0,backgroundPixels(),SCREEN_W,SCREEN_H);
  // v2.4 (Kaan 2026-11-23): tmux tab bar on this page too; header sits below it.
  centerText(hidUsbReady()?"USB KEYBOARD":"WIFI KEYBOARD",82,16,2,COLOR_WHITE);
  centerText("US",377,16,2,COLOR_LILAC);
  centerText(hidUsbReady()?"USB":"NET",435,16,2,keyboardConnected?COLOR_WHITE:COLOR_MUTED);
  gfx->fillCircle(467,22,4,keyboardConnected?0x97F3:COLOR_MUTED);
  for(int i=0;i<KBD_KEYS;++i) {
    const KbdKey k=kbdKey(i,keyboardModifiers,keyboardSymbols);
    const bool selected=i==keyboardHeld ||
      (k.action==KbdAction::Shift && (keyboardModifiers&2)) ||
      (k.action==KbdAction::Ctrl && (keyboardModifiers&1)) ||
      (k.action==KbdAction::Alt && (keyboardModifiers&4)) ||
      (k.action==KbdAction::Gui && (keyboardModifiers&8)) ||
      (k.action==KbdAction::Symbols && keyboardSymbols);
    gfx->fillRoundRect(k.x,k.y,k.w,k.h,5,selected?0x5A4F:0x1083);
    gfx->drawRoundRect(k.x,k.y,k.w,k.h,5,selected?COLOR_LILAC:0x39A9);
    centerText(k.label,k.x+k.w/2,k.y+(k.h-14)/2,2,COLOR_WHITE);
  }
  termStatusBar(10,bridgeOnline());
  keyboardDirty=false;markDisplayDirty();
}

bool keyboardLayoutSelfTest() {
  for(int i=0;i<KBD_KEYS;++i) {
    const KbdKey k=kbdKey(i,0,false);
    if(k.w<=0 || k.h<=0 || k.x<0 || k.y<0 || k.x+k.w>SCREEN_W || k.y+k.h>SCREEN_H)return false;
    if(kbdHit(k.x+k.w/2,k.y+k.h/2)!=i)return false;
    for(int j=i+1;j<KBD_KEYS;++j) {
      const KbdKey other=kbdKey(j,0,false);
      if(k.x<other.x+other.w && k.x+k.w>other.x && k.y<other.y+other.h && k.y+k.h>other.y)return false;
    }
    for(int mode=0;mode<4;++mode) {
      const KbdKey variant=kbdKey(i,mode&1?2:0,mode&2);
      if(variant.action==KbdAction::Key && !variant.usage)return false;
    }
  }
  uint8_t usage=0,mod=0;
  if(!kbdMapChar('q',usage,mod) || usage!=0x14 || mod!=0)return false;
  if(!kbdMapChar('Q',usage,mod) || usage!=0x14 || mod!=2)return false;
  if(!kbdMapChar('!',usage,mod) || usage!=0x1E || mod!=2)return false;
  if(!kbdMapChar('?',usage,mod) || usage!=0x38 || mod!=2)return false;
  return kbdHit(0,0)==-1 && kbdHit(479,271)==-1;
}
