/*
 * Web.ino -- Wi-Fi, the control page, timer, power-meter calibration and remote flashing for the L9 switch.
 * This tab does not draw on the LCD: the screen follows the relay state on its own (uiTick), so a
 * switch turned on from the web, the timer or the touch screen all look the same on the glass.
 *
 * Page:   http://l9-xxxxxx.local/   (xxxxxx = last 3 bytes of the MAC, so every switch has its own name)
 * Login:  Secrets.h (OTA_ADMIN_USER / OTA_ADMIN_PASS). Everything on this tab is password-gated.
 *
 * Routes: GET /            the page                       GET  /api/state   state as JSON
 *         POST /api/cmd    {"power":bool,"timer":min,"name":"..","ota":bool,"cal_watts":W,"cal_reset":true}
 *         POST /api/reboot                                POST /update      firmware upload (.ino.bin)
 *         GET  /api/log?from=N   the log (there is no USB serial)    POST /api/console  {"cmd":".."}
 *
 * SAFETY RULES BUILT IN
 *   - A reboot always leaves the relay OFF (boot arms both lines low). Nothing is restored from flash.
 *   - Any firmware update (browser or IDE) switches the relay OFF before the first byte is written.
 *   - The timer runs here on the switch, not in the browser: it still ends if Wi-Fi or the phone is gone.
 *     Turning the switch off by any route (screen, web, serial) cancels the timer.
 *   - Wi-Fi is never waited for at boot, so the screen and touch work immediately.
 *
 * The run timer, Sens On (motion turns the relay on) and the colour theme live in L9_Switch.ino, because
 * the touch screen uses them too. This tab only exposes them: {"sens":bool,"smin":1..60,"theme":0..3}.
 * Saved in NVS ("d2"): friendly name, IDE broadcast on/off, meter calibration, relay map, sens, smin, theme.
 * First flash must be over the USB wires; after that everything can be flashed over Wi-Fi.
 */

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <Update.h>
#include <Preferences.h>
#include "Secrets.h"
#include "WebPage.h"

#define D2_FW_VERSION "0.5.0"

// Refuse to build with the placeholder credentials from Secrets.example.h: a switch that guards a relay
// and accepts firmware uploads must not go on a network with a known password.
constexpr bool strEq(const char* a, const char* b) { return *a == *b && (*a == 0 || strEq(a + 1, b + 1)); }
static_assert(!strEq(OTA_ADMIN_PASS, "change-me"), "Edit Secrets.h: set OTA_ADMIN_PASS (copy Secrets.example.h to Secrets.h)");
static_assert(!strEq(WIFI_SSID, "your-wifi-name"), "Edit Secrets.h: set WIFI_SSID and WIFI_PASS");

static WebServer server(80);
// The timer, Sens On, the theme and d2Prefs live in L9_Switch.ino (the screen uses them too).
static char hostName[16];                 // l9-xxxxxx, unique per switch
static String friendlyName = "L9 switch";
static bool otaWanted = true;             // saved: broadcast to the Arduino IDE
static bool otaRunning = false;           // ArduinoOTA listener is up
static bool arduinoAdvertised = false;    // "_arduino" mDNS record is published
static bool mdnsInited = false;
static bool presSeen = false;
static uint32_t lastPresMs = 0;
static float savedScale = 1.0f;
static uint8_t savedMap = 1;
static uint32_t lastWifiTryMs = 0;
static bool wifiWasUp = false;

// ---------------------------------------------------------------------------------------------
// Saved settings
// ---------------------------------------------------------------------------------------------
static void prefsLoad() {
  d2Prefs.begin("d2", false);
  friendlyName = d2Prefs.getString("name", "L9 switch");
  otaWanted = d2Prefs.getBool("ota", true);
  const float sc = d2Prefs.getFloat("scale", 1.0f);
  const uint8_t mp = d2Prefs.getUChar("map", 1);
  d2Prefs.end();
  if (isfinite(sc) && sc > 0.01f && sc < 100.0f) cfScale = sc;
  if (mp >= 1 && mp <= 3) swMap = mp;
  savedScale = cfScale;
  savedMap = swMap;
}

static void prefsSaveName() {
  d2Prefs.begin("d2", false);
  d2Prefs.putString("name", friendlyName);
  d2Prefs.end();
}

static void prefsSaveOta() {
  d2Prefs.begin("d2", false);
  d2Prefs.putBool("ota", otaWanted);
  d2Prefs.end();
}

// Calibration and relay map can also change from the serial console, so they are saved when they
// differ from what is stored. Flash is only written on a real change.
static void prefsAutosave() {
  static uint32_t last = 0;
  if (millis() - last < 1000) return;
  last = millis();
  if (fabsf(cfScale - savedScale) > 1e-6f || swMap != savedMap) {
    d2Prefs.begin("d2", false);
    d2Prefs.putFloat("scale", cfScale);
    d2Prefs.putUChar("map", swMap);
    d2Prefs.end();
    savedScale = cfScale;
    savedMap = swMap;
  }
}

// ---------------------------------------------------------------------------------------------
// Tiny JSON helpers (flat objects only, which is all the page sends)
// ---------------------------------------------------------------------------------------------
static int jFind(const String& b, const char* key) {
  const String k = String("\"") + key + "\"";
  int i = b.indexOf(k);
  if (i < 0) return -1;
  i = b.indexOf(':', i + k.length());
  if (i < 0) return -1;
  i++;
  while (i < (int)b.length() && (b[i] == ' ' || b[i] == '\t')) i++;
  return i;
}

static bool jBool(const String& b, const char* key, bool& out) {
  const int i = jFind(b, key);
  if (i < 0) return false;
  if (b.startsWith("true", i)) { out = true; return true; }
  if (b.startsWith("false", i)) { out = false; return true; }
  return false;
}

static bool jNum(const String& b, const char* key, float& out) {
  const int i = jFind(b, key);
  if (i < 0 || i >= (int)b.length()) return false;
  const char c = b[i];
  if (!((c >= '0' && c <= '9') || c == '-' || c == '.')) return false;
  out = b.substring(i).toFloat();
  return true;
}

static bool jStr(const String& b, const char* key, String& out) {
  int i = jFind(b, key);
  if (i < 0 || i >= (int)b.length() || b[i] != '"') return false;
  i++;
  const int e = b.indexOf('"', i);
  if (e < 0) return false;
  out = b.substring(i, e);
  return out.indexOf('\\') < 0;     // no escapes: a name with a quote or backslash is refused
}

static String cleanName(const String& s) {
  String o;
  for (size_t i = 0; i < s.length() && o.length() < 24; i++) {
    const char c = s[i];
    if (c >= 32 && c < 127 && c != '"' && c != '\\' && c != '<' && c != '>' && c != '&') o += c;
  }
  o.trim();
  return o;
}

// ---------------------------------------------------------------------------------------------
// Safety: relay off, timer cancelled. Used before any firmware write and before a reboot.
// ---------------------------------------------------------------------------------------------
static void safeRelayOff(const char* why) {
  lockMode = 0;                    // a firmware update or reboot always wins over a lock: the relay must go off
  timerCancel();
  if (relayArmed && (relay1 || relay2 || swOn)) {
    dlog.printf("[web] relay OFF (%s)\n", why);
    setSwitch(false);
  }
}

// ---------------------------------------------------------------------------------------------
// Arduino IDE network port: the "_arduino" mDNS record is what
// the IDE lists; removing it hides the switch from Tools > Port. Applied live, no reboot.
// ---------------------------------------------------------------------------------------------
static void otaSync() {
  if (WiFi.status() != WL_CONNECTED || !mdnsInited) return;
  if (otaWanted && !otaRunning) {
    ArduinoOTA.setMdnsEnabled(true);
    ArduinoOTA.begin();                 // opens UDP 3232 and re-registers the _arduino service
    otaRunning = true;
    dlog.println(F("[ota] broadcasting to the Arduino IDE"));
  } else if (!otaWanted && otaRunning) {
    MDNS.disableArduino();              // drop the record the IDE scans for
    ArduinoOTA.setMdnsEnabled(false);   // so end() does not mdns_free() the whole responder
    ArduinoOTA.end();
    otaRunning = false;
    dlog.println(F("[ota] hidden from the Arduino IDE"));
  }
}

// ---------------------------------------------------------------------------------------------
// State JSON
// ---------------------------------------------------------------------------------------------
static String stateJson(const String& msg) {
  const bool up = WiFi.status() == WL_CONNECTED;
  const int32_t left = timerLeftSec();
  const float w = isfinite(meterWatts) ? meterWatts : 0;
  String j;
  j.reserve(420);
  j += "{\"fw\":\"" D2_FW_VERSION "\",\"name\":\"" + friendlyName + "\",\"host\":\"" + String(hostName) + "\",";
  j += "\"ip\":\"" + WiFi.localIP().toString() + "\",\"wifi\":" + (up ? "true" : "false") + ",";
  j += "\"rssi\":" + String(up ? WiFi.RSSI() : 0) + ",";
  j += "\"on\":" + String(swOn ? "true" : "false") + ",\"armed\":" + (relayArmed ? "true" : "false") + ",";
  j += "\"timer\":" + String(left) + ",\"tmin\":" + String(timerActive ? timerMin : 0) + ",";
  j += "\"sens\":" + String(sensOn ? "true" : "false") + ",\"smin\":" + String(sensMin) + ",\"theme\":" + String(themeIdx) + ",";
  j += "\"lock\":" + String(lockMode) + ",\"sense\":" + String(senseNowFlag() ? "true" : "false") + ",";
  j += "\"watts\":" + String(w, 2) + ",\"hz\":" + String(meterHz, 3) + ",\"pulses\":" + String((unsigned long)cfPulses) + ",";
  j += "\"cal\":" + String(cfScale, 5) + ",";
  j += "\"presence\":" + String(radarLevel ? "true" : "false") + ",";
  j += "\"pres_age\":" + String(presSeen ? (long)((millis() - lastPresMs) / 1000) : -1L) + ",";
  j += "\"ota\":" + String(otaWanted ? "true" : "false") + ",";
  j += "\"up\":" + String(millis() / 1000) + ",\"heap\":" + String(ESP.getFreeHeap()) + ",";
  j += "\"flash\":" + String(ESP.getFlashChipSize() / 1048576);
  if (msg.length()) j += ",\"msg\":\"" + msg + "\"";
  j += "}";
  return j;
}

// ---------------------------------------------------------------------------------------------
// HTTP handlers (all gated by the admin login)
// ---------------------------------------------------------------------------------------------
static bool authed() {
  if (server.authenticate(OTA_ADMIN_USER, OTA_ADMIN_PASS)) return true;
  server.requestAuthentication(BASIC_AUTH, "L9 switch");
  return false;
}

static void sendJson(int code, const String& s) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", s);
}

static void hRoot() {
  if (!authed()) return;
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html", D2_PAGE);
}

static void hState() {
  if (!authed()) return;
  sendJson(200, stateJson(""));
}

static void hCmd() {
  if (!authed()) return;
  const String b = server.arg("plain");
  String msg;
  bool bv;
  float fv;
  String sv;

  if (jStr(b, "name", sv)) {
    sv = cleanName(sv);
    if (sv.length()) { friendlyName = sv; prefsSaveName(); msg = "Name saved"; }
    else msg = "Name not accepted";
  }
  if (jBool(b, "ota", bv)) {
    otaWanted = bv;
    prefsSaveOta();
    otaSync();
    msg = bv ? "Broadcasting to the Arduino IDE" : "Hidden from the Arduino IDE";
  }
  if (jNum(b, "cal_watts", fv)) {
    const float raw = (meterHz > 0) ? rawWatts(fFromHz(meterHz)) : 0;
    if (fv > 0 && raw > 0) { cfScale = fv / raw; msg = "Calibrated: " + String(raw, 1) + " W read as " + String(fv, 1) + " W"; }
    else msg = "No reading yet. Run the load first (watts update every few seconds).";
  }
  if (jBool(b, "cal_reset", bv) && bv) { cfScale = 1.0f; msg = "Calibration reset"; }
  if (jBool(b, "sens", bv)) {
    sensOn = bv;
    settingsSave();
    uiDirty = true;
    msg = bv ? "Sens On enabled" : "Sens On disabled";
  }
  if (jNum(b, "smin", fv)) {
    if (fv >= 1 && fv <= 60) { sensMin = (uint8_t)fv; settingsSave(); uiDirty = true; msg = "Sens On run time: " + String(sensMin) + " min"; }
    else msg = "Run time must be 1 to 60 minutes";
  }
  if (jNum(b, "theme", fv)) {
    if (fv >= 0 && fv <= 3) { themeApply((uint8_t)fv); settingsSave(); msg = String("Theme: ") + THEMES[themeIdx].name; }
    else msg = "Unknown theme";
  }
  if (jNum(b, "lock", fv)) {
    if (!relayArmed) msg = "Relay not armed";
    else if (fv >= 0 && fv <= 2) {
      lockSet((uint8_t)fv);
      msg = fv == 1 ? "Locked ON: the screen, this page and Sens On cannot change it" :
            (fv == 2 ? "Locked OFF: the screen, this page and Sens On cannot change it" : "Unlocked");
    } else msg = "Unknown lock mode";
  }
  const bool lockedNow = lockMode != 0;
  if (lockedNow && (jBool(b, "power", bv) || jNum(b, "timer", fv))) {
    msg = String("Locked ") + (lockMode == 1 ? "ON" : "OFF") + ": unlock first";
  } else if (jBool(b, "power", bv)) {
    if (!relayArmed) msg = "Relay not armed";
    else if (!bv) manualOff();
    else if (!swOn) { timerCancel(); setSwitch(true); }
  }
  if (!lockedNow && jNum(b, "timer", fv)) {
    if (fv <= 0) {
      if (timerActive) msg = "Timer cancelled";
      timerCancel();
    } else if (!relayArmed) {
      msg = "Relay not armed";
    } else {
      if (fv > 1440) fv = 1440;
      timerStart((uint16_t)fv, false);
      msg = "Timer set: off in " + String((int)fv) + " min";
    }
  }
  sendJson(200, stateJson(msg));
}

static void hReboot() {
  if (!authed()) return;
  safeRelayOff("reboot");
  sendJson(200, "{\"ok\":true,\"msg\":\"rebooting\"}");
  delay(300);
  ESP.restart();
}

// Firmware upload from the page (browser -> flash). The relay goes off before the first byte.
static bool updOk = false, updAuthed = false, updFail = false;
static String updMsg;

static void hUpdate() {
  HTTPUpload& u = server.upload();
  if (u.status == UPLOAD_FILE_START) {
    updAuthed = server.authenticate(OTA_ADMIN_USER, OTA_ADMIN_PASS);
    updOk = false; updFail = false; updMsg = "";
    if (!updAuthed) return;
    safeRelayOff("firmware upload");
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) { updFail = true; updMsg = Update.errorString(); }
  } else if (u.status == UPLOAD_FILE_WRITE) {
    if (updAuthed && !updFail && Update.write(u.buf, u.currentSize) != u.currentSize) {
      updFail = true; updMsg = Update.errorString();
    }
  } else if (u.status == UPLOAD_FILE_END) {
    if (!updAuthed) return;
    if (!updFail && !Update.end(true)) { updFail = true; updMsg = Update.errorString(); }
    if (!updFail) updOk = true;
  } else if (u.status == UPLOAD_FILE_ABORTED) {
    Update.abort(); updFail = true; updMsg = "aborted";
  }
}

static void hUpdateDone() {
  if (!updAuthed) { authed(); return; }
  const bool ok = updOk && !Update.hasError();
  sendJson(ok ? 200 : 500, String("{\"ok\":") + (ok ? "true" : "false") + ",\"msg\":\"" +
                               (ok ? "Rebooting" : (updMsg.length() ? updMsg : String("update failed"))) + "\"}");
  if (ok) { delay(400); ESP.restart(); }
}

// ---- Log & console: the replacement for the USB serial port (see the Log block in L9_Switch.ino) ----
// GET /api/log?from=N   the log text written since byte N, plain text; X-Log-Next is the N to ask for next.
//                       The page only asks while its tab is visible and its Log card is open.
// POST /api/console     {"cmd":"relay on"}: runs one console command (the same ones `help` lists). The
//                       output lands in the log. Behind the same admin login as everything else here.
static void hLog() {
  if (!authed()) return;
  const uint32_t from = (uint32_t)strtoul(server.arg("from").c_str(), nullptr, 10);
  uint32_t next = 0;
  const String text = dlog.since(from, &next);
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("X-Log-Next", String((unsigned long)next));
  server.send(200, "text/plain; charset=utf-8", text);
}

static void hConsole() {
  if (!authed()) return;
  String cmd;
  if (!jStr(server.arg("plain"), "cmd", cmd)) {
    sendJson(400, "{\"ok\":false,\"msg\":\"no command (quotes and backslashes are not allowed)\"}");
    return;
  }
  cmd.trim();
  if (!cmd.length() || cmd.length() > 120) {
    sendJson(400, "{\"ok\":false,\"msg\":\"empty or too long (max 120 characters)\"}");
    return;
  }
  dlog.printf("> %s\n", cmd.c_str());
  handleCommand(cmd);
  sendJson(200, "{\"ok\":true}");
}

static void hNotFound() { server.send(404, "text/plain", "not found"); }

// ---------------------------------------------------------------------------------------------
// Called from setup() / loop() in L9_Switch.ino
// ---------------------------------------------------------------------------------------------
void webSetup() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(hostName, sizeof(hostName), "l9-%02x%02x%02x", mac[3], mac[4], mac[5]);
  prefsLoad();

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setHostname(hostName);
  WiFi.begin(WIFI_SSID, WIFI_PASS);          // not waited for: the screen and touch must come up first
  lastWifiTryMs = millis();

  ArduinoOTA.setHostname(hostName);
  ArduinoOTA.setPassword(OTA_ADMIN_PASS);
  // Any IDE upload: relay off first. onStart runs before the first byte is written.
  ArduinoOTA.onStart([]() { safeRelayOff("IDE upload"); });

  const char* hdr[] = {"Authorization"};
  server.collectHeaders(hdr, 1);
  server.on("/", HTTP_GET, hRoot);
  server.on("/api/state", HTTP_GET, hState);
  server.on("/api/cmd", HTTP_POST, hCmd);
  server.on("/api/reboot", HTTP_POST, hReboot);
  server.on("/api/log", HTTP_GET, hLog);
  server.on("/api/console", HTTP_POST, hConsole);
  server.on("/update", HTTP_POST, hUpdateDone, hUpdate);
  server.onNotFound(hNotFound);
  server.begin();
  dlog.printf("[web] %s  page at http://%s.local/  (fw %s)\n", friendlyName.c_str(), hostName, D2_FW_VERSION);
}

void webLoop() {
  const bool up = WiFi.status() == WL_CONNECTED;
  if (up) {
    if (!wifiWasUp) {
      wifiWasUp = true;
      dlog.printf("[wifi] connected, IP %s, RSSI %d dBm\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
    }
    if (!mdnsInited) {
      if (MDNS.begin(hostName)) {
        MDNS.addService("http", "tcp", 80);
        mdnsInited = true;
        dlog.printf("[mDNS] ready at http://%s.local/\n", hostName);
      }
    }
    otaSync();
  } else {
    if (wifiWasUp) {
      wifiWasUp = false;
      mdnsInited = false;      // rejoin: mDNS and the OTA listener are re-created on reconnect
      otaRunning = false;
      dlog.println(F("[wifi] lost, retrying"));
    }
    if (millis() - lastWifiTryMs >= 8000) {
      lastWifiTryMs = millis();
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
  }

  server.handleClient();
  if (otaRunning) ArduinoOTA.handle();

  if (radarLevel) { presSeen = true; lastPresMs = millis(); }
  prefsAutosave();
}

