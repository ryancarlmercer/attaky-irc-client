// DeckIRC - settings: NVS storage, optional /irc.cfg import from SD, setup wizard.
#include "app.h"
#include <Preferences.h>
#include <SD.h>
#include <SPI.h>
#include <WiFi.h>

Settings cfg;
static Preferences prefs;


void cfgLoad() {
  prefs.begin("deckirc", true);
  cfg.ssid = prefs.getString("ssid", cfg.ssid);
  cfg.wifiPass = prefs.getString("wpass", cfg.wifiPass);
  cfg.server = prefs.getString("server", cfg.server);
  cfg.port = prefs.getUShort("port", cfg.port);
  cfg.tls = prefs.getBool("tls", cfg.tls);
  cfg.nick = prefs.getString("nick", cfg.nick);
  cfg.user = prefs.getString("user", cfg.user);
  cfg.realname = prefs.getString("real", cfg.realname);
  cfg.serverPass = prefs.getString("spass", cfg.serverPass);
  cfg.nickservPass = prefs.getString("nspass", cfg.nickservPass);
  cfg.channels = prefs.getString("chans", cfg.channels);
  cfg.tz = prefs.getString("tz", cfg.tz);
  cfg.brightness = prefs.getUChar("bright", cfg.brightness);
  cfg.tlsVerify = prefs.getBool("tlsv", cfg.tlsVerify);
  cfg.hideJoins = prefs.getBool("hidej", cfg.hideJoins);
  cfg.logSd = prefs.getBool("logsd", cfg.logSd);
  cfg.dimMode = prefs.getUChar("dim", cfg.dimMode);
  if (cfg.dimMode >= DIM_MODE_COUNT) cfg.dimMode = 2;
  cfg.alertLevel = prefs.getUChar("alert", cfg.alertLevel) % 3;
  cfg.alertSound = prefs.getUChar("sound", cfg.alertSound) % 3;
  cfg.ignores = prefs.getString("ign", cfg.ignores);
  cfg.tCal = prefs.getBool("tcal", cfg.tCal);
  cfg.tSwap = prefs.getBool("tsw", cfg.tSwap);
  cfg.tx0 = prefs.getShort("tx0", cfg.tx0);
  cfg.tx1 = prefs.getShort("tx1", cfg.tx1);
  cfg.ty0 = prefs.getShort("ty0", cfg.ty0);
  cfg.ty1 = prefs.getShort("ty1", cfg.ty1);
  prefs.end();
}

void cfgSave() {
  prefs.begin("deckirc", false);
  prefs.putString("ssid", cfg.ssid);
  prefs.putString("wpass", cfg.wifiPass);
  prefs.putString("server", cfg.server);
  prefs.putUShort("port", cfg.port);
  prefs.putBool("tls", cfg.tls);
  prefs.putString("nick", cfg.nick);
  prefs.putString("user", cfg.user);
  prefs.putString("real", cfg.realname);
  prefs.putString("spass", cfg.serverPass);
  prefs.putString("nspass", cfg.nickservPass);
  prefs.putString("chans", cfg.channels);
  prefs.putString("tz", cfg.tz);
  prefs.putUChar("bright", cfg.brightness);
  prefs.putBool("tlsv", cfg.tlsVerify);
  prefs.putBool("hidej", cfg.hideJoins);
  prefs.putBool("logsd", cfg.logSd);
  prefs.putUChar("dim", cfg.dimMode);
  prefs.putUChar("alert", cfg.alertLevel);
  prefs.putUChar("sound", cfg.alertSound);
  prefs.putString("ign", cfg.ignores);
  prefs.putBool("tcal", cfg.tCal);
  prefs.putBool("tsw", cfg.tSwap);
  prefs.putShort("tx0", cfg.tx0);
  prefs.putShort("tx1", cfg.tx1);
  prefs.putShort("ty0", cfg.ty0);
  prefs.putShort("ty1", cfg.ty1);
  prefs.end();
}

bool cfgComplete() {
  return cfg.ssid.length() && cfg.server.length() && cfg.nick.length() && cfg.port;
}

static bool truthy(const String &v) {
  String l = v;
  l.toLowerCase();
  return l == "1" || l == "yes" || l == "true" || l == "on" || l == "y";
}

bool cfgSet(const String &keyIn, const String &val) {
  String k = keyIn;
  k.toLowerCase();
  k.replace("-", "_");
  if (k == "ssid" || k == "wifi" || k == "wifi_ssid") cfg.ssid = val;
  else if (k == "password" || k == "wifi_password" || k == "wpass" || k == "pass") cfg.wifiPass = val;
  else if (k == "server" || k == "host") cfg.server = val;
  else if (k == "port") cfg.port = val.toInt() > 0 ? val.toInt() : cfg.port;
  else if (k == "tls" || k == "ssl") cfg.tls = truthy(val);
  else if (k == "nick" || k == "nickname") cfg.nick = val;
  else if (k == "user" || k == "username" || k == "ident") cfg.user = val;
  else if (k == "realname" || k == "real") cfg.realname = val;
  else if (k == "server_password" || k == "spass") cfg.serverPass = val;
  else if (k == "nickserv_password" || k == "nickserv" || k == "nspass") cfg.nickservPass = val;
  else if (k == "channels" || k == "autojoin" || k == "chans") cfg.channels = val;
  else if (k == "tz" || k == "timezone") cfg.tz = val;
  else if (k == "tls_verify" || k == "verify") cfg.tlsVerify = truthy(val);
  else if (k == "hide_joins" || k == "hidejoins") cfg.hideJoins = truthy(val);
  else if (k == "log" || k == "log_sd" || k == "logging") cfg.logSd = truthy(val);
  else if (k == "dim" || k == "screen_dim") {
    int d = val.toInt();
    if (d >= 0 && d < DIM_MODE_COUNT) cfg.dimMode = d;
  } else if (k == "alert" || k == "alerts") {
    int a = val.toInt();
    if (a >= 0 && a <= 2) cfg.alertLevel = a;
  } else if (k == "sound" || k == "beep") {
    int a = val.toInt();
    if (a >= 0 && a <= 2) cfg.alertSound = a;
  } else if (k == "ignore" || k == "ignores") {
    cfg.ignores = val;
    cfg.ignores.toLowerCase();
    cfg.ignores.replace(" ", "");
  } else if (k == "brightness" || k == "bright") {
    int b = val.toInt();
    cfg.brightness = b < 10 ? 10 : (b > 255 ? 255 : b);
  } else return false;
  return true;
}

String cfgDump() {
  auto mask = [](const String &s) { return s.length() ? String("(set)") : String("(none)"); };
  String s;
  s += "ssid=" + cfg.ssid + "\n";
  s += "password=" + mask(cfg.wifiPass) + "\n";
  s += "server=" + cfg.server + "\n";
  s += "port=" + String(cfg.port) + "\n";
  s += "tls=" + String(cfg.tls ? "yes" : "no") + "\n";
  s += "nick=" + cfg.nick + "\n";
  s += "user=" + cfg.user + "\n";
  s += "realname=" + cfg.realname + "\n";
  s += "server_password=" + mask(cfg.serverPass) + "\n";
  s += "nickserv_password=" + mask(cfg.nickservPass) + "\n";
  s += "channels=" + cfg.channels + "\n";
  s += "tz=" + cfg.tz + "\n";
  s += "brightness=" + String(cfg.brightness) + "\n";
  s += "tls_verify=" + String(cfg.tlsVerify ? "yes" : "no") + "\n";
  s += "hide_joins=" + String(cfg.hideJoins ? "yes" : "no") + "\n";
  s += "log=" + String(cfg.logSd ? "yes" : "no") + "\n";
  s += "dim=" + String(cfg.dimMode) + " (" + DIM_MODES[cfg.dimMode].label + ")\n";
  s += "alert=" + String(cfg.alertLevel) + "  sound=" + String(cfg.alertSound) + "\n";
  s += "ignore=" + cfg.ignores;
  return s;
}

bool cfgImportSD(String &msg) {
  if (!sdMount()) {
    msg = "No SD card found";
    return false;
  }
  const char *path = "/irc.cfg";
  if (!SD.exists(path)) {
    msg = "No /irc.cfg on SD";
    return false;
  }
  File f = SD.open(path, FILE_READ);
  int n = 0;
  while (f && f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (!line.length() || line[0] == '#' || line[0] == ';') continue;
    int eq = line.indexOf('=');
    if (eq < 0) continue;
    String k = line.substring(0, eq);
    String v = line.substring(eq + 1);
    k.trim();
    v.trim();
    if (cfgSet(k, v)) n++;
  }
  if (f) f.close();
  // Rename so later on-device edits are not overwritten on the next boot,
  // and the password doesn't sit in a file named like an active config.
  SD.remove("/irc.cfg.done");
  SD.rename(path, "/irc.cfg.done");
  cfgSave();
  msg = "Imported " + String(n) + " settings from SD:/irc.cfg (renamed to irc.cfg.done)";
  return true;
}

// ------------------------------------------------------------ saved server profiles
// Stored in NVS as "p0".."p7": fields separated by 0x1F.
static const int MAX_PROFILES = 8;
static const char SEP = '\x1f';

std::vector<Profile> profLoad() {
  std::vector<Profile> out;
  prefs.begin("deckprof", true);
  for (int i = 0; i < MAX_PROFILES; i++) {
    String raw = prefs.getString(("p" + String(i)).c_str(), "");
    if (!raw.length()) continue;
    std::vector<String> f;
    int st = 0;
    while (true) {
      int e = raw.indexOf(SEP, st);
      if (e < 0) { f.push_back(raw.substring(st)); break; }
      f.push_back(raw.substring(st, e));
      st = e + 1;
    }
    if (f.size() < 8) continue;
    Profile p;
    p.name = f[0]; p.server = f[1]; p.port = f[2].toInt(); p.tls = f[3] == "1";
    p.nick = f[4]; p.channels = f[5]; p.serverPass = f[6]; p.nickservPass = f[7];
    out.push_back(p);
  }
  prefs.end();
  return out;
}

void profSave(const std::vector<Profile> &list) {
  prefs.begin("deckprof", false);
  for (int i = 0; i < MAX_PROFILES; i++) {
    String key = "p" + String(i);
    if (i < (int)list.size()) {
      const Profile &p = list[i];
      String raw = p.name + SEP + p.server + SEP + String(p.port) + SEP + (p.tls ? "1" : "0") + SEP + p.nick +
                   SEP + p.channels + SEP + p.serverPass + SEP + p.nickservPass;
      prefs.putString(key.c_str(), raw);
    } else if (prefs.isKey(key.c_str())) {
      prefs.remove(key.c_str());
    }
  }
  prefs.end();
}

// ------------------------------------------------------------ ignore list
std::vector<String> ignoreList() {
  std::vector<String> out;
  int st = 0;
  const String &l = cfg.ignores;
  while (st < (int)l.length()) {
    int e = l.indexOf(',', st);
    if (e < 0) e = l.length();
    if (e > st) out.push_back(l.substring(st, e));
    st = e + 1;
  }
  return out;
}

bool isIgnored(const String &nick) {
  if (!cfg.ignores.length() || !nick.length()) return false;
  String n = nick;
  n.toLowerCase();
  for (auto &x : ignoreList())
    if (x == n) return true;
  return false;
}

bool setIgnored(const String &nick, bool on) {
  String n = nick;
  n.toLowerCase();
  n.trim();
  if (!n.length() || isIgnored(n) == on) return false;
  std::vector<String> l = ignoreList();
  if (on) {
    l.push_back(n);
  } else {
    for (size_t i = 0; i < l.size(); i++)
      if (l[i] == n) { l.erase(l.begin() + i); break; }
  }
  cfg.ignores = "";
  for (auto &x : l) cfg.ignores += (cfg.ignores.length() ? "," : "") + x;
  cfgSave();
  return true;
}

// ------------------------------------------------------------ quick replies
static const char *QUICK_DEFAULTS[] = {"brb", "back", "lol", "ok", "thanks!", "gotta go, bye all"};

std::vector<String> quickLoad() {
  std::vector<String> out;
  prefs.begin("deckirc", true);
  bool has = prefs.isKey("quick");
  String raw = prefs.getString("quick", "");
  prefs.end();
  if (!has) {
    for (auto *q : QUICK_DEFAULTS) out.push_back(q);
    return out;
  }
  int st = 0;
  while (st < (int)raw.length()) {
    int e = raw.indexOf(SEP, st);
    if (e < 0) e = raw.length();
    if (e > st) out.push_back(raw.substring(st, e));
    st = e + 1;
  }
  return out;
}

void quickSave(const std::vector<String> &list) {
  String raw;
  for (size_t i = 0; i < list.size() && i < 12; i++) {
    if (i) raw += SEP;
    raw += list[i];
  }
  prefs.begin("deckirc", false);
  prefs.putString("quick", raw);
  prefs.end();
}

// ------------------------------------------------------------ network presets
struct ServerPreset {
  const char *name, *host;
  uint16_t port;
  bool tls;
};
static const ServerPreset SERVERS[] = {
  {"Undernet", "irc.undernet.org", 6667, false},
  {"Libera.Chat", "irc.libera.chat", 6697, true},
  {"OFTC", "irc.oftc.net", 6697, true},
  {"EFnet", "irc.efnet.org", 6667, false},
  {"DALnet", "irc.dal.net", 6697, true},
  {"Rizon", "irc.rizon.net", 6697, true},
  {"IRCnet", "open.ircnet.net", 6667, false},
  {"QuakeNet", "irc.quakenet.org", 6667, false},
};

static String padTo(String s, int n) {
  while ((int)s.length() < n) s += ' ';
  return s;
}

int pickServerPreset(const String &title, String &server, uint16_t &port, bool &tls) {
  const int N = sizeof(SERVERS) / sizeof(SERVERS[0]);
  std::vector<String> items;
  int start = N;
  for (int i = 0; i < N; i++) {
    items.push_back(padTo(SERVERS[i].name, 12) + padTo(SERVERS[i].host, 19) + String(SERVERS[i].port) +
                    (SERVERS[i].tls ? " TLS" : " plain"));
    if (server.equalsIgnoreCase(SERVERS[i].host)) start = i;
  }
  items.push_back("[ type a different server name ]");
  int p = uiPickList(title, items, start);
  if (p < 0) return 0;
  if (p < N) {
    server = SERVERS[p].host;
    port = SERVERS[p].port;
    tls = SERVERS[p].tls;
    return 1;
  }
  String v = server;
  if (!uiPrompt("Server name", "Type the server hostname, e.g. irc.undernet.org", v, false)) return 0;
  v.trim();
  if (!v.length()) return 0;
  server = v;
  return 2;
}

// ------------------------------------------------------------ setup wizard
struct TzChoice {
  const char *name, *posix;
};
static const TzChoice TZS[] = {
  {"UTC", "UTC0"},
  {"US Eastern", "EST5EDT,M3.2.0,M11.1.0"},
  {"US Central", "CST6CDT,M3.2.0,M11.1.0"},
  {"US Mountain", "MST7MDT,M3.2.0,M11.1.0"},
  {"US Arizona", "MST7"},
  {"US Pacific", "PST8PDT,M3.2.0,M11.1.0"},
  {"US Alaska", "AKST9AKDT,M3.2.0,M11.1.0"},
  {"US Hawaii", "HST10"},
  {"UK / Ireland", "GMT0BST,M3.5.0/1,M10.5.0"},
  {"Central Europe", "CET-1CEST,M3.5.0,M10.5.0/3"},
  {"Eastern Europe", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
  {"Brazil (Sao Paulo)", "<-03>3"},
  {"India", "IST-5:30"},
  {"China / Singapore", "CST-8"},
  {"Japan / Korea", "JST-9"},
  {"Australia East", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
  {"New Zealand", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
};

bool runSetupWizard() {
  Settings s = cfg;

  // 1. WiFi network
  uiSplash("Scanning WiFi...", "");
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(100);
  int n = WiFi.scanNetworks();
  std::vector<String> items;
  std::vector<bool> open;
  for (int i = 0; i < n; i++) {
    String name = WiFi.SSID(i);
    if (!name.length()) continue;
    bool dup = false;
    for (auto &it : items) if (it.startsWith(name + "  (")) dup = true;
    if (dup) continue;
    bool isOpen = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
    items.push_back(name + "  (" + String(WiFi.RSSI(i)) + " dBm" + (isOpen ? ", open" : "") + ")");
    open.push_back(isOpen);
  }
  WiFi.scanDelete();
  items.push_back("[ type a network name ]");
  int pick = uiPickList("Setup 1/6: choose WiFi network", items);
  if (pick < 0) return false;
  bool isOpen = false;
  if (pick == (int)items.size() - 1) {
    if (!uiPrompt("Setup 1/6: WiFi network name", "Type the SSID exactly (case matters).", s.ssid, false))
      return false;
  } else {
    s.ssid = items[pick].substring(0, items[pick].lastIndexOf("  ("));
    isOpen = open[pick];
  }
  if (!isOpen) {
    if (!uiPrompt("Setup 2/6: WiFi password", "Password for " + s.ssid +
                  "\n\nShift+letter = capital, Shift+number = !@#$%^&*()\n"
                  "Fn+key = symbols (see README). Tap Shift/Fn once to latch it for one key.",
                  s.wifiPass, true))
      return false;
  } else {
    s.wifiPass = "";
  }

  // 3. server
  int ps = pickServerPreset("Setup 3/6: IRC network", s.server, s.port, s.tls);
  if (ps == 0) return false;
  if (ps == 2) {   // custom host: ask about TLS and port
    int t = uiPickList("Setup 3/6: use TLS (encrypted)?",
                       {"No - plain text (port 6667 usually)", "Yes - TLS (port 6697 usually)"});
    if (t < 0) return false;
    bool newTls = t == 1;
    if (newTls != s.tls) s.port = newTls ? 6697 : 6667;
    s.tls = newTls;
    String port = String(s.port);
    if (!uiPrompt("Setup 3/6: port", "Server port number.", port, false)) return false;
    if (port.toInt() > 0) s.port = port.toInt();
  }

  // 4. identity
  if (!uiPrompt("Setup 4/6: nickname", "Your IRC nickname.", s.nick, false)) return false;
  if (!uiPrompt("Setup 4/6: NickServ password", "Optional. Leave empty if your nick is not registered.\n"
                "If set, DeckIRC sends IDENTIFY to NickServ after connecting.",
                s.nickservPass, true))
    return false;

  // 5. channels
  if (!uiPrompt("Setup 5/6: channels to join", "Comma separated, e.g. #attaky,#cyberdeck\nLeave empty to join none.",
                s.channels, false))
    return false;

  // 6. timezone
  std::vector<String> tzItems;
  int curTz = 0;
  for (size_t i = 0; i < sizeof(TZS) / sizeof(TZS[0]); i++) {
    tzItems.push_back(TZS[i].name);
    if (s.tz == TZS[i].posix) curTz = i;
  }
  (void)curTz;
  int tz = uiPickList("Setup 6/6: timezone (for timestamps)", tzItems);
  if (tz >= 0) s.tz = TZS[tz].posix;

  s.server.trim();
  s.nick.trim();
  s.nick.replace(" ", "_");
  cfg = s;
  cfgSave();
  return true;
}
