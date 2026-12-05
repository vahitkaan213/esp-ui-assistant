#pragma once
#include <stdint.h>
#include <string.h>

enum class KbdAction { Key, Shift, Ctrl, Alt, Gui, Symbols };
struct KbdKey {
  int16_t x=0,y=0,w=0,h=0;
  char label[8]={};
  uint8_t usage=0,modifiers=0;
  KbdAction action=KbdAction::Key;
};
constexpr int KBD_KEYS=50;

char kbdShiftChar(char c) {
  if(c>='a' && c<='z')return c-'a'+'A';
  const char *plain="1234567890-=[]\\;',./`";
  const char *shift="!@#$%^&*()_+{}|:\"<>?~";
  const char *found=strchr(plain,c);
  return found?shift[found-plain]:c;
}

bool kbdMapChar(char c,uint8_t &usage,uint8_t &modifiers) {
  modifiers=0;
  if(!c)return false;
  if(c>='A' && c<='Z') {modifiers=2;c=c-'A'+'a';}
  if(c>='a' && c<='z') {usage=4+c-'a';return true;}
  if(c>='1' && c<='9') {usage=0x1E + c-'1';return true;}
  if(c=='0') {usage=0x27;return true;}
  const char *plain="-=[]\\;',./`";
  const char *shift="_+{}|:\"<>?~";
  const uint8_t codes[]={0x2D,0x2E,0x2F,0x30,0x31,0x33,0x34,0x36,0x37,0x38,0x35};
  const char *found=strchr(plain,c);
  if(found) {usage=codes[found-plain];return true;}
  found=strchr(shift,c);
  if(found) {usage=codes[found-shift];modifiers=2;return true;}
  const char *numberShift="!@#$%^&*()";
  found=strchr(numberShift,c);
  if(found) {usage=0x1E + (found-numberShift);modifiers=2;return true;}
  return false;
}

KbdKey kbdKey(int index,uint8_t modifiers,bool symbols) {
  KbdKey k;
  if(index<0 || index>=KBD_KEYS)return k;
  char c=0;
  if(index<10) {k.x=4+index*47;k.y=32;k.w=44;k.h=38;c="1234567890"[index];}
  else if(index<20) {k.x=4+(index-10)*47;k.y=74;k.w=44;k.h=38;c=(symbols?"[]{}<>\\|~`":"qwertyuiop")[index-10];}
  else if(index<29) {k.x=27+(index-20)*47;k.y=116;k.w=44;k.h=38;c=(symbols?"-_=+;:'\"?":"asdfghjkl")[index-20];}
  else if(index==29) {k.x=4;k.y=158;k.w=64;k.h=38;strcpy(k.label,"SHIFT");k.action=KbdAction::Shift;}
  else if(index<37) {k.x=72+(index-30)*42;k.y=158;k.w=39;k.h=38;c=(symbols?",./?\\|~":"zxcvbnm")[index-30];}
  else if(index==37) {k.x=370;k.y=158;k.w=106;k.h=38;strcpy(k.label,"BACK");k.usage=0x2A;}
  else {
    k.h=32;
    if(index<44) {
      k.y=200;
      const int16_t xs[]={4,64,120,164,332,408},ws[]={56,52,40,164,72,68};
      k.x=xs[index-38];k.w=ws[index-38];
      switch(index) {
        case 38:strcpy(k.label,symbols?"ABC":"123?");k.action=KbdAction::Symbols;break;
        case 39:strcpy(k.label,"CTRL");k.action=KbdAction::Ctrl;break;
        case 40:strcpy(k.label,"ALT");k.action=KbdAction::Alt;break;
        case 41:strcpy(k.label,"SPACE");k.usage=0x2C;break;
        case 42:strcpy(k.label,"ENTER");k.usage=0x28;break;
        case 43:strcpy(k.label,"ESC");k.usage=0x29;break;
      }
    } else {
      k.y=236;
      const int16_t xs[]={4,64,132,216,300,384},ws[]={56,64,80,80,80,92};
      const char *labels[]={"GUI","TAB","<","v","^",">"};
      const uint8_t usages[]={0,0x2B,0x50,0x51,0x52,0x4F};
      k.x=xs[index-44];k.w=ws[index-44];strcpy(k.label,labels[index-44]);k.usage=usages[index-44];
      if(index==44)k.action=KbdAction::Gui;
    }
  }
  if(c) {
    if(modifiers&2)c=kbdShiftChar(c);
    k.label[0]=c;k.label[1]=0;kbdMapChar(c,k.usage,k.modifiers);
  }
  return k;
}

int kbdHit(int16_t x,int16_t y) {
  for(int i=0;i<KBD_KEYS;++i) {
    const KbdKey k=kbdKey(i,0,false);
    if(x>=k.x && x<k.x+k.w && y>=k.y && y<k.y+k.h)return i;
  }
  return -1;
}
