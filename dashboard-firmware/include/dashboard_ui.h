#pragma once
// Included inside main.cpp's UI namespace after the existing clock/settings.
BridgeState dashboard{};
bool dashboardPage = false, notificationPanel = false, dashboardDirty = false;
bool infoNeedsPaint = false;  // consumed by the INFO page loop
uint8_t taskOffset = 0, noticeOffset = 0;
DashboardPomo pomo{0,1500,25,5,false,false};
uint32_t pomoDeadline = 0, pomoDisplayedSecond = UINT32_MAX;
Preferences pomoPrefs;
bool pomoRestorePending = false;
uint64_t pomoRestoreUntil = 0;
bool popupVisible = false, popupBaseline = false;
DashboardNotice popup{}, popupQueue[4]{};
uint8_t popupQueued = 0;
uint32_t popupUntil = 0, lastPopupSeq = 0;
int16_t popupOffset = 0;
int16_t touchStartX = 0, touchStartY = 0;
uint32_t touchStarted = 0, lastPopupPaint = 0;
constexpr int16_t RIGHT_X = 198;
constexpr uint16_t CARD_EDGE = TERM_DIM;
// Notification card (v2.1): top of any page except Lyric Art/keyboard, 5 s.
constexpr int16_t POPUP_Y = 20, POPUP_H = 92;
constexpr uint32_t POPUP_MS = 5000;

uint32_t pomoRemaining() {
  if (!pomo.running) return pomo.remaining;
  const int32_t left = static_cast<int32_t>(pomoDeadline - millis());
  return left > 0 ? (static_cast<uint32_t>(left) + 999) / 1000 : 0;
}

void savePomo() {
  pomoPrefs.putUInt("remaining", pomoRemaining());
  pomoPrefs.putBool("running", pomo.running);
  pomoPrefs.putBool("restmode", pomo.breakMode);
  pomoPrefs.putUShort("focus", pomo.focus);
  pomoPrefs.putUShort("rest", pomo.rest);
  pomoPrefs.putULong64("until", pomo.running ? static_cast<uint64_t>(time(nullptr)) + pomoRemaining() : 0);
}

bool command(cJSON *root) {
  static uint32_t counter = 0;
  static uint32_t bootId = esp_random();
  char id[48]; snprintf(id,sizeof(id),"esp-%08lx-%lu",bootId,++counter);
  cJSON_AddStringToObject(root,"event_id",id);
  char *packed = cJSON_PrintUnformatted(root);
  const bool queued = packed && queueDashboardCommand(packed);
  cJSON_free(packed); cJSON_Delete(root);
  return queued;
}

void syncPomo() {
  pomoRestorePending = false;
  cJSON *root = cJSON_CreateObject();
  cJSON_AddStringToObject(root,"type","pomo_set");
  cJSON_AddNumberToObject(root,"remaining",pomoRemaining());
  cJSON_AddBoolToObject(root,"running",pomo.running);
  cJSON_AddStringToObject(root,"mode",pomo.breakMode ? "rest" : "focus");
  cJSON_AddNumberToObject(root,"focus",pomo.focus);
  cJSON_AddNumberToObject(root,"rest",pomo.rest);
  command(root); savePomo();
}

void uiText(const char *value,int16_t x,int16_t y,uint8_t scale,uint16_t color) {
  gfx->setTextSize(scale); gfx->setTextColor(color); gfx->setCursor(x,y); gfx->print(value);
}
void wrapped(const char *value,int16_t x,int16_t y,uint16_t width,uint8_t scale,uint8_t lines,uint16_t color) {
  const size_t columns = min(static_cast<size_t>(70), static_cast<size_t>(width / (6 * scale)));
  if (!columns) return;
  const char *cursor = value;
  for (uint8_t row = 0; row < lines && *cursor; ++row) {
    while (*cursor == ' ' || *cursor == '\n' || *cursor == '\r') ++cursor;
    size_t n = min(columns, strlen(cursor));
    for (size_t i=0;i<n;++i) if (cursor[i]=='\n' || cursor[i]=='\r') { n=i; break; }
    if (strlen(cursor)>n && n==columns) {
      size_t space=n; while(space>columns/2 && cursor[space]!=' ') --space;
      if(space>columns/2)n=space;
    }
    if (!n) { if (*cursor) ++cursor; continue; }
    char line[72]; memcpy(line,cursor,n);line[n]=0;cursor+=n;
    if(row+1==lines && *cursor && n>=3)memcpy(line+n-3,"...",3);
    uiText(line,x,y+row*9*scale,scale,color);
  }
}
void timeLabel(char *dest,size_t count,uint32_t seconds) {
  snprintf(dest,count,"%02lu%02lu",seconds/60,seconds%60);
}

// Fit the existing digit glyphs with one scale for both axes. Removing the
// colon gives its width to the digits without stretching their proportions.
void fittedDigits(const char *value,int16_t x,int16_t y,int16_t w,int16_t h) {
  const int16_t count = strlen(value);
  if (!count) return;
  const int16_t logicalW = count * 6 - 1;
  // Round width scale up before the final pixel floor so a width-limited
  // number reaches its right boundary instead of stopping one pixel early.
  const int32_t scale = min((int32_t(w) * 1024 + logicalW - 1) / logicalW, int32_t(h) * 1024 / 7);
  const int16_t left = x + (w - logicalW * scale / 1024) / 2;
  const int16_t top = y + (h - 7 * scale / 1024) / 2;
  for (int16_t i=0;i<count;++i) {
    for (uint8_t col=0;col<5;++col) {
      const uint8_t bits = value[i]>='0' && value[i]<='9' ? DIGIT_FONT[value[i]-'0'][col] :
                           value[i]=='-' && col>=1 && col<=3 ? 0x08 : 0;
      for (uint8_t row=0;row<7;++row) if(bits & (1U<<row)) {
        const int16_t x0 = left + (i*6+col)*scale/1024;
        const int16_t x1 = left + (i*6+col+1)*scale/1024;
        const int16_t y0 = top + row*scale/1024;
        const int16_t y1 = top + (row+1)*scale/1024;
        gfx->fillRect(x0,y0,x1-x0,y1-y0,COLOR_WHITE);
      }
    }
  }
}

void panelDots() {
  gfx->fillCircle(325,262,4,notificationPanel ? CARD_EDGE : COLOR_LILAC);
  gfx->fillCircle(345,262,4,notificationPanel ? COLOR_LILAC : CARD_EDGE);
}

void playbackIcon(int16_t x,int16_t y,bool paused,uint16_t color) {
  if(paused)gfx->fillTriangle(x,y,x,y+14,x+12,y+7,color);
  else {gfx->fillRect(x,y,4,14,color);gfx->fillRect(x+8,y,4,14,color);}
}

// Weather word for the terminal pages; "--" when the bridge value is older than 30 min.
bool weatherFresh() {
  const time_t now=time(nullptr);
  return dashboard.weatherValid && now>=dashboard.weatherUpdated && now-dashboard.weatherUpdated<1800;
}
const char *weatherWord() {
  const uint8_t code=dashboard.weatherCode;
  if(!weatherFresh())return "no data";
  if(code>=95)return "storm";
  if((code>=71 && code<=77) || code==85 || code==86)return "snow";
  if((code>=51 && code<=67) || (code>=80 && code<=82))return "rain";
  if(code==45 || code==48)return "fog";
  if(code>=2)return "cloudy";
  return dashboard.weatherDay?"sunny":"clear";
}
void weatherHeader() {
  char line[24];
  if(weatherFresh())snprintf(line,sizeof(line),"waw %+dC %s",dashboard.temperature,weatherWord());
  else strlcpy(line,"waw --C stale",sizeof(line));
  uiText(line,4,18,2,weatherFresh()?COLOR_WHITE:COLOR_MUTED);
}

void mediaCommand(const char *type) {
  if(!dashboard.online || !dashboard.mediaAvailable)return;
  cJSON *root=cJSON_CreateObject();cJSON_AddStringToObject(root,"type",type);command(root);
}

void performTimerAction(TimerAction action) {
  if(action==TimerAction::None)return;
  if(action==TimerAction::Toggle) {
    if(pomo.running) {pomo.remaining=pomoRemaining();pomo.running=false;}
    else {pomo.running=true;pomoDeadline=millis()+pomo.remaining*1000;}
  } else if(action==TimerAction::Break) {
    pomo.breakMode=true;pomo.rest=5;pomo.remaining=300;
    pomo.running=true;pomoDeadline=millis()+300000;
  } else {
    pomo.running=false;pomo.remaining=(pomo.breakMode?pomo.rest:pomo.focus)*60;
  }
  syncPomo();dashboardDirty=true;
}

void renderSecondPage() {
  termClear();
  weatherHeader();
  char clock[5];snprintf(clock,sizeof(clock),"%s%s",currentHour,currentMinute);
  fittedDigits(clock,4,36,190,98);
  gfx->drawFastVLine(RIGHT_X+4,20,244,TERM_DIM);
  if(dashboard.mediaTitle[0]) {
    wrapped(dashboard.mediaTitle,10,142,180,2,1,COLOR_LILAC);
  } else centerText("NOW PLAYING",99,142,2,COLOR_LILAC);
  char timer[12];timeLabel(timer,sizeof(timer),pomoRemaining());
  fittedDigits(timer,4,162,190,76);
  const uint16_t mediaColor=dashboard.online && dashboard.mediaAvailable ? COLOR_LILAC : COLOR_MUTED;
  gfx->fillRect(24,251,3,16,mediaColor);
  gfx->fillTriangle(40,251,40,267,28,259,mediaColor);
  playbackIcon(93,252,!dashboard.mediaPlaying,mediaColor);
  gfx->fillTriangle(158,251,158,267,170,259,mediaColor);
  gfx->fillRect(171,251,3,16,mediaColor);

  uiText("$",214,34,2,TERM_GREEN);
  uiText(notificationPanel?"journalctl":"todo ls",238,34,2,COLOR_WHITE);
  char count[16];
  if(notificationPanel)snprintf(count,sizeof(count),"%u",dashboard.noticeCount);
  else {uint8_t open=0;for(uint8_t i=0;i<dashboard.taskCount;++i)if(!dashboard.tasks[i].done)++open;
    snprintf(count,sizeof(count),"%u",open);}
  centerText(count,448,34,2,COLOR_LILAC);
  if(notificationPanel) {
    if(!dashboard.noticeCount) {
      centerText("-- no entries --",335,132,2,COLOR_MUTED);
    }
    for(uint8_t row=0;row<3 && noticeOffset+row<dashboard.noticeCount;++row) {
      const auto &n=dashboard.notices[noticeOffset+row];const int16_t y=66+row*60;
      wrapped(n.app,214,y,216,2,1,TERM_GREEN);
      gfx->drawLine(446,y+3,456,y+13,COLOR_MUTED);
      gfx->drawLine(446,y+13,456,y+3,COLOR_MUTED);
      wrapped(n.title[0]?n.title:n.text,214,y+20,242,2,2,COLOR_WHITE);
    }
  } else {
    if(!dashboard.taskCount) {
      centerText("# nothing to do",335,132,2,COLOR_MUTED);
    }
    for(uint8_t row=0;row<4 && taskOffset+row<dashboard.taskCount;++row) {
      const auto &t=dashboard.tasks[taskOffset+row];const int16_t y=67+row*44;
      uiText(t.done?"[x]":"[ ]",210,y+2,2,t.done?TERM_GREEN:COLOR_LILAC);
      wrapped(t.label,254,y+2,214,2,2,t.done?COLOR_MUTED:COLOR_WHITE);
    }
  }
  panelDots();
  termStatusBar(2,dashboard.online);
  markDisplayDirty();
}

#include "popup_glass.h"

// v2.1: solid terminal card instead of the blurred glass (no full-frame blur per change).
void renderPopup() {
  const uint32_t started=micros();
  const int16_t x=8+popupOffset,w=464;
  gfx->fillRect(x,POPUP_Y,w,POPUP_H,TERM_BG);
  gfx->drawRect(x,POPUP_Y,w,POPUP_H,COLOR_LILAC);
  gfx->drawRect(x+1,POPUP_Y+1,w-2,POPUP_H-2,COLOR_LILAC);
  gfx->fillRect(x+10,POPUP_Y-3,6*13+6,8,TERM_BG);
  termText("notify-send",x+13,POPUP_Y-3,1,COLOR_LILAC);
  termText(">",x+12,POPUP_Y+10,1,TERM_GREEN);
  popupWrapped(popup.app,x+24,POPUP_Y+8,420,1,TERM_GREEN);
  if(popup.title[0]) {
    popupWrapped(popup.title,x+12,POPUP_Y+28,436,1,COLOR_WHITE);
    popupWrapped(popup.text,x+12,POPUP_Y+46,436,3,COLOR_MUTED);
  } else popupWrapped(popup.text,x+12,POPUP_Y+28,436,4,COLOR_WHITE);
  lastPopupRenderUs=micros()-started;
  maxPopupRenderUs=max(maxPopupRenderUs,lastPopupRenderUs);
}

void renderActivePage() {
  if(keyboardMode)renderKeyboardPage();else if(dashboardPage)renderSecondPage();else renderDashboardFrame(0);
  dashboardDirty=false;  // the notification card is added in flushDisplay()
}

void nextPopup() {
  if(!popupQueued)return;
  popup=popupQueue[0];for(uint8_t i=1;i<popupQueued;++i)popupQueue[i-1]=popupQueue[i];
  --popupQueued;popupVisible=true;popupOffset=0;popupUntil=millis()+POPUP_MS;dashboardDirty=true;
  if(settingsMode)renderCurrentPage();
}
void closePopup() {
  popupVisible=false;popupOffset=0;dashboardDirty=true;
  if(popupQueued)nextPopup();
  else if(settingsMode)renderCurrentPage();
}

void updateDashboard() {
  if(pomoRestorePending && time(nullptr)>=1577836800) {
    const uint64_t now=time(nullptr);
    if(pomoRestoreUntil>now) {pomo.remaining=pomoRestoreUntil-now;pomo.running=true;pomoDeadline=millis()+pomo.remaining*1000;}
    else {pomo.breakMode=!pomo.breakMode;pomo.remaining=(pomo.breakMode?pomo.rest:pomo.focus)*60;pomo.running=false;}
    pomoRestorePending=false;if(dashboardPage)dashboardDirty=true;
  }
  static BridgeState received;
  if(receiveDashboardState(received)) {
    if(dashboardCommandsPending()) {
      if(dashboard.online!=received.online) {dashboard.online=received.online;if(dashboardPage)dashboardDirty=true;}
    } else {
    // The INFO page (info_page.h) redraws when host stats change.
    infoNeedsPaint=received.system.sample!=dashboard.system.sample || received.system.valid!=dashboard.system.valid ||
                   received.online!=dashboard.online;
    const bool changed=received.revision!=dashboard.revision || received.online!=dashboard.online ||
       received.phoneConnected!=dashboard.phoneConnected || received.weatherValid!=dashboard.weatherValid;
    dashboard=received;
    taskOffset=min(taskOffset,static_cast<uint8_t>(dashboard.taskCount>4?dashboard.taskCount-4:0));
    noticeOffset=min(noticeOffset,static_cast<uint8_t>(dashboard.noticeCount>3?dashboard.noticeCount-3:0));
    if(dashboard.online && !popupBaseline) {lastPopupSeq=dashboard.latestNotice;popupBaseline=true;}
    if(dashboard.online && popupBaseline && dashboard.latestNotice>lastPopupSeq) {
      for(int i=dashboard.noticeCount-1;i>=0;--i)if(dashboard.notices[i].seq>lastPopupSeq && popupQueued<4)
        popupQueue[popupQueued++]=dashboard.notices[i];
      lastPopupSeq=dashboard.latestNotice;
      soundPlay(SND_NOTIFY);  // v2.5: one sound per batch of new notifications
      if(!popupVisible && popupAllowed())nextPopup();
    }
    if(dashboard.online && dashboard.pomo.version!=pomo.version) {
      pomoRestorePending=false;pomo=dashboard.pomo;pomoDeadline=millis()+pomo.remaining*1000;savePomo();
      if(dashboardPage)dashboardDirty=true;
    }
    if(changed && dashboardPage)dashboardDirty=true;
    }
  }
  const uint32_t left=pomoRemaining();
  if(pomo.running && !left) {
    pomo.running=false;pomo.breakMode=!pomo.breakMode;
    pomo.remaining=(pomo.breakMode?pomo.rest:pomo.focus)*60;
    soundPlay(SND_TIMER);  // v2.5: pomodoro phase finished
    syncPomo();dashboardDirty=dashboardPage;
  }
  if(left!=pomoDisplayedSecond) {pomoDisplayedSecond=left;if(dashboardPage)dashboardDirty=true;}
  if(popupVisible && static_cast<int32_t>(millis()-popupUntil)>=0 && !touchWasDown)closePopup();
  if(popupAllowed() && !popupVisible && popupQueued)nextPopup();
}

void dashboardTap(int16_t x,int16_t y) {
  if(popupVisible) {popupVisible=false;popupQueued=0;popupOffset=0;dashboardDirty=true;return;}
  if(!dashboardPage)return;
  if(x<190 && y>=134 && y<160) {
    mediaCommand("media_toggle");
  } else if(x<198 && y>=240 && y<272) {
    mediaCommand(x<66 ? "media_previous" : x<132 ? "media_toggle" : "media_next");
  } else if(x>=RIGHT_X && y>=65 && y<243) {
    if(notificationPanel) {
      const uint8_t index=noticeOffset+(y-66)/60;
      if(index<dashboard.noticeCount) {
        if(x>438) {
          cJSON *root=cJSON_CreateObject();cJSON_AddStringToObject(root,"type","notification_dismiss");
          cJSON_AddStringToObject(root,"id",dashboard.notices[index].id);
          if(command(root)) {for(uint8_t i=index+1;i<dashboard.noticeCount;++i)dashboard.notices[i-1]=dashboard.notices[i];--dashboard.noticeCount;}
        } else {popup=dashboard.notices[index];popupOffset=0;popupVisible=true;popupUntil=millis()+15000;}
      }
    } else {
      const uint8_t index=taskOffset+(y-67)/44;
      if(y>=67 && index<dashboard.taskCount) {
        auto &t=dashboard.tasks[index];
        cJSON *root=cJSON_CreateObject();cJSON_AddStringToObject(root,"type","task_toggle");
        cJSON_AddStringToObject(root,"id",t.id);cJSON_AddBoolToObject(root,"done",!t.done);
        if(command(root))t.done=!t.done;
      }
    }
  }
  dashboardDirty=true;
}

void dashboardSwipe(int16_t dx,int16_t dy) {
  if(popupVisible) {if(abs(dx)>40)closePopup();else{popupOffset=0;dashboardDirty=true;}return;}
  if(settingsMode)return;
  if(abs(dx)>42 && abs(dx)>abs(dy)*1.3f) {
    // Swipes only change the list subpanel, never the main page.
    if(dashboardPage && touchStartX>=RIGHT_X) {notificationPanel=dx<0;dashboardDirty=true;}
  } else if(dashboardPage && touchStartX>=RIGHT_X && abs(dy)>28 && abs(dy)>abs(dx)) {
    uint8_t &offset=notificationPanel?noticeOffset:taskOffset;
    const uint8_t count=notificationPanel?dashboard.noticeCount:dashboard.taskCount;
    const uint8_t visible=notificationPanel?3:4;
    if(dy<0 && offset+visible<count)++offset;else if(dy>0 && offset)--offset;
    dashboardDirty=true;
  }
}

void beginDashboardUI() {
  pomoPrefs.begin("pomodoro",false);
  pomo.remaining=pomoPrefs.getUInt("remaining",1500);pomo.breakMode=pomoPrefs.getBool("restmode",false);
  pomo.focus=pomoPrefs.getUShort("focus",25);pomo.rest=pomoPrefs.getUShort("rest",5);
  pomoRestorePending=pomoPrefs.getBool("running",false);
  pomoRestoreUntil=pomoPrefs.getULong64("until",0);
  // Resume the saved deadline once the system clock is valid; live hub
  // configuration takes precedence when it becomes available.
  pomo.running=false;
  beginDashboardBridge();
}
