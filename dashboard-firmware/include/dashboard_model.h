#pragma once
#include <Arduino.h>

constexpr uint8_t MAX_TASKS = 20;
constexpr uint8_t MAX_NOTICES = 16;
struct DashboardTask { char id[40]; char label[164]; bool done; uint8_t pri; };  // pri 0 none, 1 L, 2 M, 3 H
struct DashboardNotice { char id[40]; char app[48]; char title[100]; char text[244]; uint32_t seq; };
struct DashboardPomo {
  uint32_t version;
  uint32_t remaining;
  uint16_t focus;
  uint16_t rest;
  bool running;
  bool breakMode;
};
// NOW PLAYING cover: raw RGB565 from the bridge (/api/art), ART_SIZE x ART_SIZE.
constexpr uint16_t ART_SIZE = 216;
constexpr uint8_t SYSTEM_HISTORY = 40;
// Bridge host stats for the SYSTEM panel. -1 means the sensor is unavailable.
struct SystemStats {
  bool valid;
  uint32_t sample;
  int16_t cpu, cpuTemp, gpu, gpuTemp, gpuMhz, power, fan;
  int32_t ramUsed, ramTotal, netDown, netUp;  // MB, KB/s
  uint8_t cpuHist[SYSTEM_HISTORY], gpuHist[SYSTEM_HISTORY];
};
// v2.1 Claude Code usage from the bridge (claude_usage.py reads ~/.claude transcripts).
constexpr uint8_t CLAUDE_HISTORY = 24;  // hourly output tokens, newest last
struct ClaudeStats {
  bool valid;
  char state[10];          // working | waiting | idle | off
  uint8_t sessions;        // transcripts written in the last 10 minutes
  uint32_t todayTokens, todayOutput, windowTokens, messagesToday, rate, age;  // rate = output tok/min
  char model[24];
  char project[28];
  uint8_t hist[CLAUDE_HISTORY];
  uint32_t histMax;
};
// v2.4 developer pages (bridge/dev_feeds.py): GitHub CI/PRs/contributions and iCal agenda.
constexpr uint8_t DEV_CI = 5, DEV_PRS = 4, DEV_EVENTS = 8;
constexpr uint16_t DEV_CONTRIB = 371;  // 53 weeks, one char '0'..'4' per day, last = today
struct CiRun { char repo[24]; char workflow[24]; char branch[20]; char state[8]; uint32_t at; };
struct PrItem { char repo[20]; char title[58]; uint16_t number; bool review; };
struct CalEvent { char title[48]; char where[32]; uint32_t start, end; bool allDay; };
struct DevState {
  bool ghConfigured, ghToken;
  char ghUser[40], ghError[24];
  int32_t ghAge;                 // s since the last GitHub poll, -1 = never
  uint8_t ciCount; CiRun ci[DEV_CI];
  int16_t reviewCount, mineCount;  // -1 unknown
  uint8_t prCount; PrItem prs[DEV_PRS];
  char contrib[DEV_CONTRIB + 1];
  int32_t contribTotal;
  bool calConfigured, calValid;
  char calError[24];
  int32_t calAge;
  uint8_t eventCount; CalEvent events[DEV_EVENTS];
};
struct BridgeState {
  uint32_t revision;
  uint32_t latestNotice;
  bool online;
  bool phoneConnected;
  uint8_t taskCount;
  uint8_t noticeCount;
  DashboardTask tasks[MAX_TASKS];
  DashboardNotice notices[MAX_NOTICES];
  DashboardPomo pomo;
  char mediaTitle[100];
  char mediaTitleArt[160];  // UTF-8 title for Lyric Art (Japanese kept; glyphs come with the lyrics)
  char mediaArtist[80];
  bool mediaAvailable;
  bool mediaPlaying;
  char mediaArt[16];      // cover id, empty when the bridge has none
  char mediaLyrics[16];   // lyrics id, empty when LRCLIB had nothing
  int32_t mediaAccent;    // RGB565 theme colour from the cover, -1 = none
  char mediaPlayer[44];   // e.g. "CHROME", "SPOTIFY - PIXEL 8 PRO"
  uint32_t mediaPositionMs, mediaLengthMs;
  uint32_t receivedMs;    // millis() when this state was decoded
  bool weatherValid;
  int16_t temperature;
  uint8_t weatherCode;
  bool weatherDay;
  uint32_t weatherUpdated;
  SystemStats system;
  // v2.1: night mode window (minutes after midnight) and smart page order.
  bool nightEnabled;
  uint16_t nightStart, nightEnd;
  uint8_t nightLevel;      // backlight cap 0..255 while night is active
  bool autoEnabled;
  char autoPage[16];       // page name the bridge suggests for the current activity
  uint32_t autoSeq;        // bumps whenever the suggestion changes
  ClaudeStats claude;
  DevState dev;
};
void beginDashboardBridge();
bool receiveDashboardState(BridgeState &state);
bool queueDashboardCommand(const char *json);
bool dashboardCommandsPending();
extern volatile int netLastActionCode, netLastStateCode, netLastStateLen, netLastDecode;
// Cover pixels if the downloaded cover matches `id`, else nullptr.
const uint16_t *dashboardArt(const char *id);
uint32_t dashboardArtVersion();
// Lyrics text ("S|U|I\n" + "ms\ttext" lines) if the downloaded lyrics match `id`.
const char *dashboardLyrics(const char *id, size_t &length);
uint32_t dashboardLyricsVersion();
