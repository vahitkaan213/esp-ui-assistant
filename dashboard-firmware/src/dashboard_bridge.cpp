#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <cJSON.h>
#include <mbedtls/md.h>
#include "dashboard_model.h"
#include "bridge_config.h"

// Diagnostics for serial 'I' (2026-11-23: online=0 for a while after boot).
volatile int netLastActionCode = 0, netLastStateCode = 0, netLastStateLen = 0, netLastDecode = -1;

namespace {
struct Command { char json[768]; };
QueueHandle_t incoming = nullptr, outgoing = nullptr;
volatile bool sending = false;
char host[64] = {};
uint16_t port = BRIDGE_PORT;

const char *str(cJSON *obj, const char *key) {
  cJSON *value = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsString(value) ? value->valuestring : "";
}
uint32_t number(cJSON *obj, const char *key, uint32_t fallback = 0) {
  cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsNumber(v) && v->valuedouble >= 0 ? static_cast<uint32_t>(v->valuedouble) : fallback;
}
bool flag(cJSON *obj, const char *key) { return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(obj, key)); }
int32_t optional(cJSON *obj, const char *key) {
  cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsNumber(v) && v->valuedouble >= 0 ? static_cast<int32_t>(v->valuedouble) : -1;
}
void history(uint8_t (&dest)[SYSTEM_HISTORY], cJSON *array) {
  // Right-align the newest samples; missing older samples read as 0.
  const int start = cJSON_GetArraySize(array) - SYSTEM_HISTORY;
  for (int i = 0; i < SYSTEM_HISTORY; ++i) {
    cJSON *v = start + i >= 0 ? cJSON_GetArrayItem(array, start + i) : nullptr;
    dest[i] = cJSON_IsNumber(v) ? static_cast<uint8_t>(constrain(v->valueint, 0, 100)) : 0;
  }
}
template <size_t N> void text(char (&dest)[N], const char *src) { strlcpy(dest, src, N); }

bool decode(const String &body, BridgeState &state) {
  cJSON *root = cJSON_Parse(body.c_str());
  if (!cJSON_IsObject(root)) { cJSON_Delete(root); return false; }
  memset(&state, 0, sizeof(state));
  state.revision = number(root, "rev");
  state.latestNotice = number(root, "seq");
  cJSON *item = nullptr;
  cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(root, "tasks")) {
    if (state.taskCount >= MAX_TASKS) break;
    auto &t = state.tasks[state.taskCount++];
    text(t.id, str(item, "id")); text(t.label, str(item, "label")); t.done = flag(item, "done"); t.pri = uint8_t(min<uint32_t>(number(item, "pri"), 3));
  }
  cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(root, "notifications")) {
    if (state.noticeCount >= MAX_NOTICES) break;
    auto &n = state.notices[state.noticeCount++];
    text(n.id, str(item, "id")); text(n.app, str(item, "app_label"));
    text(n.title, str(item, "title_label")); text(n.text, str(item, "text_label")); n.seq = number(item, "seq");
  }
  cJSON *p = cJSON_GetObjectItemCaseSensitive(root, "pomo");
  state.pomo = {number(p, "version"), number(p, "remaining", 1500),
      static_cast<uint16_t>(number(p, "focus", 25)), static_cast<uint16_t>(number(p, "rest", 5)),
      flag(p, "running"), strcmp(str(p, "mode"), "rest") == 0};
  state.phoneConnected = flag(cJSON_GetObjectItemCaseSensitive(root, "phone"), "connected");
  cJSON *m = cJSON_GetObjectItemCaseSensitive(root, "media");
  text(state.mediaTitle, str(m, "title_label")); text(state.mediaArtist, str(m, "artist_label"));
  state.mediaAvailable = strlen(str(m, "service")) > 0; state.mediaPlaying = flag(m, "playing");
  text(state.mediaArt, str(m, "art")); text(state.mediaPlayer, str(m, "player_label"));
  text(state.mediaLyrics, str(m, "lyrics")); text(state.mediaTitleArt, str(m, "title_art"));
  cJSON *accent = cJSON_GetObjectItemCaseSensitive(m, "accent");
  state.mediaAccent = cJSON_IsNumber(accent) ? static_cast<int32_t>(accent->valuedouble) : -1;
  state.mediaPositionMs = number(m, "position_ms"); state.mediaLengthMs = number(m, "length_ms");
  state.receivedMs = millis();
  cJSON *weather = cJSON_GetObjectItemCaseSensitive(root, "weather");
  cJSON *temperature = cJSON_GetObjectItemCaseSensitive(weather, "temperature");
  state.weatherValid = flag(weather, "valid") && cJSON_IsNumber(temperature);
  state.temperature = state.weatherValid ? static_cast<int16_t>(temperature->valueint) : 0;
  state.weatherCode = number(weather, "code"); state.weatherDay = flag(weather, "day");
  state.weatherUpdated = number(weather, "updated");
  cJSON *sys = cJSON_GetObjectItemCaseSensitive(root, "system");
  auto &st = state.system;
  st.valid = flag(sys, "valid"); st.sample = number(sys, "sample");
  st.cpu = optional(sys, "cpu"); st.cpuTemp = optional(sys, "cpu_temp");
  st.gpu = optional(sys, "gpu"); st.gpuTemp = optional(sys, "gpu_temp");
  st.gpuMhz = optional(sys, "gpu_mhz"); st.power = optional(sys, "power"); st.fan = optional(sys, "fan");
  st.ramUsed = optional(sys, "ram_used"); st.ramTotal = optional(sys, "ram_total");
  st.netDown = optional(sys, "net_down"); st.netUp = optional(sys, "net_up");
  history(st.cpuHist, cJSON_GetObjectItemCaseSensitive(sys, "cpu_hist"));
  history(st.gpuHist, cJSON_GetObjectItemCaseSensitive(sys, "gpu_hist"));
  // Night mode: defaults (23:00-07:00, ~4%) also apply while the bridge is unreachable.
  cJSON *night = cJSON_GetObjectItemCaseSensitive(root, "night");
  cJSON *nightOn = cJSON_GetObjectItemCaseSensitive(night, "enabled");
  state.nightEnabled = cJSON_IsBool(nightOn) ? cJSON_IsTrue(nightOn) : true;
  state.nightStart = min<uint32_t>(number(night, "start", 23 * 60), 1439);
  state.nightEnd = min<uint32_t>(number(night, "end", 7 * 60), 1439);
  state.nightLevel = constrain(number(night, "level", 10), 1, 255);
  cJSON *autoPage = cJSON_GetObjectItemCaseSensitive(root, "auto");
  state.autoEnabled = flag(autoPage, "enabled");
  text(state.autoPage, str(autoPage, "page")); state.autoSeq = number(autoPage, "seq");
  cJSON *cc = cJSON_GetObjectItemCaseSensitive(root, "claude");
  auto &c = state.claude;
  c.valid = flag(cc, "valid");
  text(c.state, c.valid ? str(cc, "state") : "off");
  c.sessions = min<uint32_t>(number(cc, "sessions"), 99);
  c.todayTokens = number(cc, "today_tokens"); c.todayOutput = number(cc, "today_output");
  c.windowTokens = number(cc, "window_tokens"); c.messagesToday = number(cc, "messages_today");
  c.rate = number(cc, "rate"); c.age = number(cc, "age", UINT32_MAX); c.histMax = number(cc, "hist_max");
  text(c.model, str(cc, "model")); text(c.project, str(cc, "project"));
  cJSON *ch = cJSON_GetObjectItemCaseSensitive(cc, "hist");
  const int chStart = cJSON_GetArraySize(ch) - CLAUDE_HISTORY;
  for (int i = 0; i < CLAUDE_HISTORY; ++i) {
    cJSON *v = chStart + i >= 0 ? cJSON_GetArrayItem(ch, chStart + i) : nullptr;
    c.hist[i] = cJSON_IsNumber(v) ? static_cast<uint8_t>(constrain(v->valueint, 0, 100)) : 0;
  }
  // v2.4 developer feeds.
  cJSON *dev = cJSON_GetObjectItemCaseSensitive(root, "dev");
  cJSON *gh = cJSON_GetObjectItemCaseSensitive(dev, "gh");
  auto &dv = state.dev;
  dv.ghConfigured = flag(gh, "configured"); dv.ghToken = flag(gh, "token");
  text(dv.ghUser, str(gh, "user")); text(dv.ghError, str(gh, "error"));
  cJSON *ghAge = cJSON_GetObjectItemCaseSensitive(gh, "age");
  dv.ghAge = cJSON_IsNumber(ghAge) ? int32_t(ghAge->valuedouble) : -1;
  cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(gh, "ci")) {
    if (dv.ciCount >= DEV_CI) break;
    auto &r = dv.ci[dv.ciCount++];
    text(r.repo, str(item, "repo")); text(r.workflow, str(item, "workflow"));
    text(r.branch, str(item, "branch")); text(r.state, str(item, "state")); r.at = number(item, "at");
  }
  cJSON *prs = cJSON_GetObjectItemCaseSensitive(gh, "prs");
  cJSON *rc = cJSON_GetObjectItemCaseSensitive(prs, "review"), *mc = cJSON_GetObjectItemCaseSensitive(prs, "mine");
  dv.reviewCount = cJSON_IsNumber(rc) ? int16_t(constrain(rc->valueint, -1, 9999)) : -1;
  dv.mineCount = cJSON_IsNumber(mc) ? int16_t(constrain(mc->valueint, -1, 9999)) : -1;
  cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(prs, "items")) {
    if (dv.prCount >= DEV_PRS) break;
    auto &pr = dv.prs[dv.prCount++];
    text(pr.repo, str(item, "repo")); text(pr.title, str(item, "title"));
    pr.number = uint16_t(min<uint32_t>(number(item, "number"), 65535)); pr.review = flag(item, "review");
  }
  text(dv.contrib, str(gh, "contrib"));
  cJSON *ct = cJSON_GetObjectItemCaseSensitive(gh, "contrib_total");
  dv.contribTotal = cJSON_IsNumber(ct) ? int32_t(ct->valuedouble) : -1;
  cJSON *cal = cJSON_GetObjectItemCaseSensitive(dev, "cal");
  dv.calConfigured = flag(cal, "configured"); dv.calValid = flag(cal, "valid");
  text(dv.calError, str(cal, "error"));
  cJSON *calAge = cJSON_GetObjectItemCaseSensitive(cal, "age");
  dv.calAge = cJSON_IsNumber(calAge) ? int32_t(calAge->valuedouble) : -1;
  cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(cal, "events")) {
    if (dv.eventCount >= DEV_EVENTS) break;
    auto &e = dv.events[dv.eventCount++];
    text(e.title, str(item, "title")); text(e.where, str(item, "where"));
    e.start = number(item, "start"); e.end = number(item, "end"); e.allDay = flag(item, "all_day");
  }
  cJSON_Delete(root);
  return true;
}

// Cover and lyrics double buffers in PSRAM: the network task fills the back
// buffer, then publishes it by switching `front` (the UI reads only the front).
struct Blob {
  const char *path;
  size_t capacity;
  bool exact;                 // cover must be exactly `capacity` bytes
  uint8_t *buffers[2];
  volatile uint8_t front;
  size_t length[2];
  char frontId[16], failedId[16];
  uint32_t failedAt;
  volatile uint32_t version;
};
Blob artBlob{"/api/art", size_t(ART_SIZE) * ART_SIZE * 2, true, {nullptr, nullptr}, 0, {0, 0}, "", "", 0, 0};
// Lyrics: UTF-8 text, optionally followed by NUL + a CJK glyph pack (bridge/now_playing.py).
Blob lyricsBlob{"/api/lyrics", 400 * 1024, false, {nullptr, nullptr}, 0, {0, 0}, "", "", 0, 0};

bool downloadBlob(Blob &blob, const char *id) {
  const uint8_t back = blob.front ^ 1;
  // +1 keeps room for a terminating NUL (lyrics are text).
  if (!blob.buffers[back]) blob.buffers[back] = static_cast<uint8_t *>(heap_caps_malloc(blob.capacity + 1, MALLOC_CAP_SPIRAM));
  if (!blob.buffers[back]) return false;
  WiFiClient client; HTTPClient http;
  String url = "http://" + String(host) + ":" + String(port) + blob.path + "?id=" + id;
  http.setConnectTimeout(600); http.setTimeout(1500);
  if (!http.begin(client, url)) return false;
  http.addHeader("Authorization", "Bearer " + String(BRIDGE_TOKEN));
  bool ok = false; size_t got = 0;
  const int size = http.GET() == 200 ? http.getSize() : -1;
  if (size > 0 && size_t(size) <= blob.capacity && (!blob.exact || size_t(size) == blob.capacity)) {
    WiFiClient *stream = http.getStreamPtr();
    const uint32_t until = millis() + 4000 + size / 40;  // big glyph packs: allow ~40 KB/s
    while (got < size_t(size) && http.connected() && millis() < until) {
      const size_t n = stream->available();
      if (n) got += stream->readBytes(blob.buffers[back] + got, min(n, size_t(size) - got)); else vTaskDelay(1);
    }
    ok = got == size_t(size);
  }
  http.end();
  if (ok) {
    blob.buffers[back][got] = 0; blob.length[back] = got;
    strlcpy(blob.frontId, id, sizeof(blob.frontId)); blob.front = back; ++blob.version;
  }
  return ok;
}

// Fetch a new id once; a failed id is retried after 5 s.
void syncBlob(Blob &blob, const char *id) {
  if (!id[0] || !strcmp(id, blob.frontId)) return;
  if (!strcmp(id, blob.failedId) && millis() - blob.failedAt < 5000) return;
  if (!downloadBlob(blob, id)) { strlcpy(blob.failedId, id, sizeof(blob.failedId)); blob.failedAt = millis(); }
}

bool discover() {
  WiFiUDP udp;
  if (!udp.begin(8767)) return false;
  char nonce[24], request[100];
  snprintf(nonce, sizeof(nonce), "%08lx%08lx", esp_random(), millis());
  snprintf(request, sizeof(request), "{\"type\":\"esp-dashboard-discover\",\"nonce\":\"%s\"}", nonce);
  udp.beginPacket(IPAddress(255,255,255,255), 8766); udp.print(request); udp.endPacket();
  const uint32_t start = millis();
  bool found = false;
  while (millis() - start < 450 && !found) {
    if (udp.parsePacket()) {
      char response[512] = {};
      const int n = udp.read(response, sizeof(response) - 1);
      cJSON *root = cJSON_ParseWithLength(response, n);
      if (root && strcmp(str(root, "nonce"), nonce) == 0) {
        const char *ip = str(root, "host");
        const uint16_t candidatePort = number(root, "port", 8765);
        char signedMessage[140], digest[65]; unsigned char hash[32];
        snprintf(signedMessage, sizeof(signedMessage), "%s|%s|%u", nonce, ip, candidatePort);
        mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
            reinterpret_cast<const unsigned char *>(BRIDGE_TOKEN), strlen(BRIDGE_TOKEN),
            reinterpret_cast<const unsigned char *>(signedMessage), strlen(signedMessage), hash);
        for (int i = 0; i < 32; ++i) snprintf(digest + i * 2, 3, "%02x", hash[i]);
        IPAddress parsed;
        if (parsed.fromString(ip) && candidatePort && strcmp(digest, str(root, "signature")) == 0) {
          strlcpy(host, ip, sizeof(host)); port = candidatePort; found = true;
        }
      }
      cJSON_Delete(root);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  udp.stop(); return found;
}

int request(const char *path, const char *post, String &body) {
  WiFiClient client; HTTPClient http;
  String url = "http://" + String(host) + ":" + String(port) + path;
  http.setConnectTimeout(400); http.setTimeout(650);
  if (!http.begin(client, url)) return -1;
  http.addHeader("Authorization", "Bearer " + String(BRIDGE_TOKEN));
  http.addHeader("X-ESP-Device", "JC4827W543");
  int code;
  if (post) { http.addHeader("Content-Type", "application/json"); code = http.POST(post); }
  else code = http.GET();
  if (code == 200 && http.getSize() < 48000) body = http.getString();
  http.end(); return code;
}

void worker(void *) {
  auto *state = new BridgeState{};
  strlcpy(host, BRIDGE_HOST, sizeof(host));
  Preferences cache; cache.begin("dashcache", false);
  String cached = cache.getString("tasks", "");
  if (cached.length() && decode(cached, *state)) xQueueOverwrite(incoming, state);
  String lastCache = cached;
  bool pending = false;
  Command command{};
  unsigned long lastDiscovery = 0;
  while (true) {
    bool online = false;
    if (WiFi.status() == WL_CONNECTED) {
      if (!pending) pending = xQueueReceive(outgoing, &command, 0) == pdTRUE;
      sending = pending;
      String body;
      if (pending) {
        const int code = request("/api/action", command.json, body);
        netLastActionCode = code;
        if (code == 200 || code == 400) { pending = false; sending = false; online = true; }
      }
      if (!pending && uxQueueMessagesWaiting(outgoing) == 0) {
        body = "";
        netLastStateCode = request("/api/state", nullptr, body); netLastStateLen = body.length();
        netLastDecode = netLastStateCode == 200 ? decode(body, *state) : -1;
        if (netLastStateCode == 200 && netLastDecode == 1) {
          online = true; state->online = true;
          xQueueOverwrite(incoming, state);
          syncBlob(artBlob, state->mediaArt);
          syncBlob(lyricsBlob, state->mediaLyrics);
          // Cache only tasks and timer configuration; avoid writing every
          // notification or every ticking second into flash.
          cJSON *root = cJSON_Parse(body.c_str());
          cJSON *save = cJSON_CreateObject();
          cJSON_AddItemToObject(save, "tasks", cJSON_Duplicate(cJSON_GetObjectItem(root,"tasks"), true));
          cJSON *p = cJSON_Duplicate(cJSON_GetObjectItem(root,"pomo"), true);
          if (p) { cJSON_ReplaceItemInObject(p,"remaining",cJSON_CreateNumber(state->pomo.breakMode ? state->pomo.rest*60 : state->pomo.focus*60));
            cJSON_ReplaceItemInObject(p,"running",cJSON_CreateBool(false)); cJSON_AddItemToObject(save,"pomo",p); }
          char *packed = cJSON_PrintUnformatted(save);
          if (packed && lastCache != packed) { cache.putString("tasks", packed); lastCache = packed; }
          cJSON_free(packed); cJSON_Delete(save); cJSON_Delete(root);
        }
      }
      if (!online && millis() - lastDiscovery > 10000) { lastDiscovery = millis(); discover(); }
    }
    if (state->online != online) { state->online = online; xQueueOverwrite(incoming, state); }
    // Wait up to 650 ms, but wake at once when the UI queues a command
    // (media keys, task toggles) so actions are not delayed by the poll period.
    // Offline or retrying a failed send: plain backoff (never a busy loop).
    static Command peeked;
    if (WiFi.status() != WL_CONNECTED || pending) vTaskDelay(pdMS_TO_TICKS(pending ? 250 : 650));
    else xQueuePeek(outgoing, &peeked, pdMS_TO_TICKS(650));
  }
}
}

void beginDashboardBridge() {
  incoming = xQueueCreate(1, sizeof(BridgeState));
  outgoing = xQueueCreate(12, sizeof(Command));
  if (!incoming || !outgoing || xTaskCreatePinnedToCore(worker, "dashboard-network", 10240, nullptr, 1, nullptr, 0) != pdPASS)
    Serial.println("Dashboard bridge initialization failed");
}
bool receiveDashboardState(BridgeState &state) {
  return incoming && xQueueReceive(incoming, &state, 0) == pdTRUE;
}
bool queueDashboardCommand(const char *json) {
  if (!outgoing || strlen(json) >= sizeof(Command::json)) return false;
  Command command{}; strlcpy(command.json, json, sizeof(command.json));
  return xQueueSend(outgoing, &command, 0) == pdTRUE;
}
const uint16_t *dashboardArt(const char *id) {
  return id[0] && !strcmp(id, artBlob.frontId) ? reinterpret_cast<uint16_t *>(artBlob.buffers[artBlob.front]) : nullptr;
}
uint32_t dashboardArtVersion() { return artBlob.version; }
const char *dashboardLyrics(const char *id, size_t &length) {
  if (!id[0] || strcmp(id, lyricsBlob.frontId)) return nullptr;
  length = lyricsBlob.length[lyricsBlob.front];
  return reinterpret_cast<const char *>(lyricsBlob.buffers[lyricsBlob.front]);
}
uint32_t dashboardLyricsVersion() { return lyricsBlob.version; }
bool dashboardCommandsPending() { return sending || (outgoing && uxQueueMessagesWaiting(outgoing)); }
