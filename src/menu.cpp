// DeckIRC - menus. Opened by tapping the screen (main menu), tapping the top bar
// (window list), Fn+MIC, /menu, /windows or /list.
// Every item works by touch, by D-pad + SELECT, or by keyboard arrows + Enter.
#include "app.h"
#include <algorithm>
#include <SD.h>

// printable ASCII only (topics can carry colour codes and UTF-8)
static String plain(const String &in, int maxLen) {
  String o;
  for (size_t i = 0; i < in.length() && (int)o.length() < maxLen; i++) {
    uint8_t c = in[i];
    if (c >= 32 && c < 127) o += (char)c;
  }
  return o;
}

static String pad(String s, int n) {
  while ((int)s.length() < n) s += ' ';
  return s;
}

static bool confirm(const String &question, const char *yes) {
  return uiPickList(question, {"No, go back", yes}) == 1;
}

// ------------------------------------------------------------ people in a channel
static void peoplePicker(int w) {
  if (w < 0 || w >= (int)windows.size()) return;
  std::vector<String> nicks = windows[w]->nicks;
  if (nicks.empty()) {
    curMsg("No names yet for " + windows[w]->name + " (try /names)", C_DIM);
    return;
  }
  std::sort(nicks.begin(), nicks.end(), [](const String &a, const String &b) {
    String x = a, y = b;
    x.toLowerCase();
    y.toLowerCase();
    return x < y;
  });
  int sel = 0;
  while (true) {
    int p = uiPickList(windows[w]->name + ": " + String(nicks.size()) + " people", nicks, sel);
    if (p < 0) return;
    sel = p;
    const String n = nicks[p];
    bool ign = isIgnored(n);
    int a = uiPickList(n, {"Private chat with " + n, "Put \"" + n + "\" in my message", "Who is this? (whois)",
                           ign ? "Stop ignoring " + n : "Ignore " + n + " (hide their messages)",
                           "Back to the list"});
    if (a == 0) { winOpen(n, WIN_QUERY, true); return; }
    if (a == 1) { winSwitch(w); uiInsertText(n); return; }
    if (a == 2) { winSwitch(w); ircHandleInput("/whois " + n); return; }
    if (a == 3) { setIgnored(n, !ign); curMsg((ign ? "No longer ignoring " : "Now ignoring ") + n, C_EVENT); }
  }
}

// ------------------------------------------------------------ ignore list
void ignoreMenu() {
  while (true) {
    std::vector<String> l = ignoreList();
    std::vector<String> it = l;
    it.push_back("[ Ignore someone by nick ]");
    int p = uiPickList("Ignored people (" + String(l.size()) + ")", it);
    if (p < 0) return;
    if (p == (int)l.size()) {
      String n;
      if (uiPrompt("Ignore", "Nick to ignore. Their messages, notices and joins are hidden.", n, false))
        setIgnored(n, true);
    } else if (confirm("Stop ignoring " + l[p] + "?", "Yes, stop ignoring")) {
      setIgnored(l[p], false);
    }
  }
}

// ------------------------------------------------------------ quick replies
void quickReplies() {
  while (true) {
    std::vector<String> q = quickLoad();
    std::vector<String> it = q;
    it.push_back("[ Add a new quick reply ]");
    if (!q.empty()) it.push_back("[ Change or delete one ]");
    String where = curWin == 0 ? String("(switch to a channel first)") : windows[curWin]->name;
    int p = uiPickList("Send to " + where, it);
    if (p < 0) return;
    if (p < (int)q.size()) {
      if (curWin == 0 && q[p][0] != '/') {
        curMsg("Switch to a channel or private chat first.", C_ERROR);
        return;
      }
      ircHandleInput(q[p]);
      return;
    }
    if (p == (int)q.size()) {
      if (q.size() >= 12) { uiPickList("Only 12 quick replies fit. Delete one first.", {"OK"}); continue; }
      String v;
      if (uiPrompt("New quick reply", "The text to send. It can also be a command, e.g. /away lunch", v, false) &&
          v.length()) {
        q.push_back(v);
        quickSave(q);
      }
      continue;
    }
    int e = uiPickList("Change which one?", q);
    if (e < 0) continue;
    int a = uiPickList(q[e], {"Change the text", "Delete it", "Move it to the top", "Back"});
    if (a == 0) {
      String v = q[e];
      if (uiPrompt("Change quick reply", "The text to send.", v, false) && v.length()) q[e] = v;
    } else if (a == 1) {
      q.erase(q.begin() + e);
    } else if (a == 2) {
      String v = q[e];
      q.erase(q.begin() + e);
      q.insert(q.begin(), v);
    }
    quickSave(q);
  }
}

// ------------------------------------------------------------ saved logs
static std::vector<String> listDir(const String &path, bool wantDirs) {
  std::vector<String> out;
  File d = SD.open(path);
  if (!d || !d.isDirectory()) return out;
  File e = d.openNextFile();
  while (e && out.size() < 300) {
    String n = e.name();
    int sl = n.lastIndexOf('/');
    if (sl >= 0) n = n.substring(sl + 1);
    if (e.isDirectory() == wantDirs && n.length() && n[0] != '.') out.push_back(n);
    e.close();
    e = d.openNextFile();
  }
  d.close();
  return out;
}

void logBrowser() {
  logFlush(true);
  if (!sdMount()) { uiPickList("No SD card found.", {"OK"}); return; }
  std::vector<String> servers = listDir("/irclogs", true);
  if (servers.empty()) {
    uiPickList("No logs yet - turn on 'Log chats to SD card' in the menu.", {"OK"});
    return;
  }
  std::sort(servers.begin(), servers.end());
  while (true) {
    String srv;
    if (servers.size() == 1) {
      srv = servers[0];
    } else {
      int p = uiPickList("Logs: which server?", servers);
      if (p < 0) return;
      srv = servers[p];
    }
    String dir = "/irclogs/" + srv;
    std::vector<String> files = listDir(dir, false);
    // newest day first, then by window name: "<window>_<YYYY-MM-DD>.log"
    auto dayOf = [](const String &f) {
      int u = f.lastIndexOf('_');
      return u >= 0 ? f.substring(u + 1) : f;
    };
    std::sort(files.begin(), files.end(), [&](const String &a, const String &b) {
      String da = dayOf(a), db = dayOf(b);
      return da != db ? da > db : a < b;
    });
    std::vector<String> items;
    for (auto &f : files) {
      int u = f.lastIndexOf('_');
      String day = dayOf(f);
      if (day.endsWith(".log")) day.remove(day.length() - 4);
      items.push_back(pad(day, 12) + (u > 0 ? f.substring(0, u) : f));
    }
    if (items.empty()) { uiPickList("No log files for " + srv, {"OK"}); return; }
    int sel = 0;
    while (true) {
      int p = uiPickList("Logs: " + srv, items, sel);
      if (p < 0) break;
      sel = p;
      File f = SD.open(dir + "/" + files[p], FILE_READ);
      if (!f) continue;
      const size_t MAXV = 32 * 1024;   // show the newest 32 KB of big files
      size_t sz = f.size(), want = sz > MAXV ? MAXV : sz;
      char *buf = (char *)malloc(want + 1);
      if (!buf) { f.close(); uiPickList("Not enough memory to open that log.", {"OK"}); continue; }
      f.seek(sz - want);
      size_t n = f.read((uint8_t *)buf, want);
      f.close();
      size_t off = 0;
      if (want < sz) while (off < n && buf[off] != '\n') off++;   // start at a whole line
      uiTextViewer(items[p], buf + off, n - off);
      free(buf);
    }
    if (servers.size() == 1) return;
  }
}

// ------------------------------------------------------------ channel browser
static void findChannels() {
  if (!ircConnected()) {
    curMsg("Connect to a server first.", C_ERROR);
    return;
  }
  String q;
  if (!uiPrompt("Find channels", "Words to look for in channel names and topics.\n\n"
                "Leave it empty to list the busiest channels (3 or more people).\n"
                "Big networks take a few seconds; the results open by themselves.", q, false))
    return;
  ircStartList(q);
}

void showListResults() {
  std::vector<ChanInfo> &r = ircListResults();
  if (r.empty()) {
    curMsg("No channels found.", C_NOTICE);
    return;
  }
  std::vector<String> items;
  for (auto &c : r) items.push_back(pad(plain(c.name, 22), 23) + pad(String(c.users), 5) + plain(c.topic, 40));
  int sel = 0;
  while (true) {
    int p = uiPickList(String(r.size()) + " channels - tap one", items, sel);
    if (p < 0) break;
    sel = p;
    const ChanInfo &c = r[p];
    std::vector<String> opts = {"Join " + plain(c.name, 40), "Back to the list", "", "Topic:"};
    String t = plain(c.topic, 400);
    for (int i = 0; i < (int)t.length(); i += 50) opts.push_back("  " + t.substring(i, i + 50));
    if (uiPickList(plain(c.name, 30) + "  (" + String(c.users) + " people)", opts) == 0) {
      ircHandleInput("/join " + c.name);
      break;
    }
  }
  uiMarkAll();
  r.clear();
  r.shrink_to_fit();
}

// ------------------------------------------------------------ window list
void windowPicker() {
  std::vector<String> it;
  std::vector<int> act;   // >= 0 window index, -1 people, -2 find channels, -3 close window
  Window *W = windows[curWin];
  if (W->type == WIN_CHANNEL) {
    it.push_back("[ People in " + W->name + " (" + String(W->nicks.size()) + ") ]");
    act.push_back(-1);
  }
  int start = 0;
  for (size_t i = 0; i < windows.size(); i++) {
    Window *x = windows[i];
    String mark = x->activity >= 3 ? "  ** highlight" : x->activity == 2 ? "  * new" : "";
    if ((int)i == curWin) { mark = "  (you are here)"; start = it.size(); }
    it.push_back(pad(String(i + 1), 3) + x->name + mark);
    act.push_back(i);
  }
  it.push_back("[ Find channels to join ]");
  act.push_back(-2);
  if (curWin != 0) {
    it.push_back("[ Close " + W->name + " ]");
    act.push_back(-3);
  }
  int p = uiPickList("Windows", it, start);
  uiMarkAll();
  if (p < 0) return;
  int a = act[p];
  if (a >= 0) winSwitch(a);
  else if (a == -1) peoplePicker(curWin);
  else if (a == -2) findChannels();
  else if (a == -3 && confirm("Close " + W->name + "?", "Yes, close it")) ircHandleInput("/close");
}

// ------------------------------------------------------------ saved servers
// Returns true when it started a connection (the menu should close).
static bool savedServers(const String &server, uint16_t port, bool tls) {
  int sel = 0;
  while (true) {
    std::vector<Profile> list = profLoad();
    std::vector<String> it;
    for (auto &p : list)
      it.push_back(pad(p.name, 16) + p.server + ":" + String(p.port) + (p.tls ? " TLS" : "") + "  " + p.nick);
    it.push_back("[ Save the current settings as a new entry ]");
    int p = uiPickList("Saved servers", it, sel);
    if (p < 0) return false;
    sel = p;

    Profile cur;
    cur.server = server; cur.port = port; cur.tls = tls;
    cur.nick = cfg.nick; cur.channels = cfg.channels;
    cur.serverPass = cfg.serverPass; cur.nickservPass = cfg.nickservPass;

    if (p == (int)list.size()) {   // save new
      if (list.size() >= 8) { uiPickList("Only 8 saved servers fit. Delete one first.", {"OK"}); continue; }
      String name = server;
      int dot = name.indexOf('.');
      if (name.startsWith("irc.") && name.indexOf('.', 4) > 0) name = name.substring(4, name.indexOf('.', 4));
      else if (dot > 0) name = name.substring(0, dot);
      if (!uiPrompt("Name for this entry", "A short name, e.g. Undernet.", name, false)) continue;
      name.trim();
      cur.name = name.length() ? name : server;
      list.push_back(cur);
      profSave(list);
      continue;
    }

    Profile &pr = list[p];
    int a = uiPickList(pr.name, {"Connect to " + pr.server, "Replace with the current settings", "Rename",
                                 "Delete", "Back"});
    if (a == 0) {
      cfg.nick = pr.nick.length() ? pr.nick : cfg.nick;
      cfg.channels = pr.channels;
      cfg.serverPass = pr.serverPass;
      cfg.nickservPass = pr.nickservPass;
      cfgSave();
      uiMarkAll();
      winSwitch(0);
      ircHandleInput("/server " + pr.server + " " + String(pr.port) + (pr.tls ? " tls" : " plain"));
      return true;
    } else if (a == 1) {
      cur.name = pr.name;
      pr = cur;
      profSave(list);
    } else if (a == 2) {
      String n = pr.name;
      if (uiPrompt("Rename", "New name for " + pr.name, n, false) && n.length()) {
        pr.name = n;
        profSave(list);
      }
    } else if (a == 3) {
      if (confirm("Delete " + pr.name + "?", "Yes, delete it")) {
        list.erase(list.begin() + p);
        profSave(list);
        sel = 0;
      }
    }
  }
}

// ------------------------------------------------------------ main menu
enum {
  MI_SERVER, MI_TLS, MI_VERIFY, MI_PORT, MI_NICK, MI_CHANNELS, MI_SAVED, MI_FIND, MI_WINDOWS,
  MI_QUICK, MI_CONNECT, MI_DISCONNECT, MI_JOINS, MI_IGNORE, MI_ALERT, MI_SOUND, MI_LOG, MI_LOGVIEW,
  MI_DIM, MI_BRIGHT, MI_TOUCH, MI_SETUP, MI_EXIT, MI_CLOSE
};

void menuRun() {
  String server = cfg.server;
  uint16_t port = cfg.port;
  bool tls = cfg.tls;
  int sel = 0;

  while (true) {
    bool pending = !server.equalsIgnoreCase(cfg.server) || port != cfg.port || tls != cfg.tls;
    std::vector<String> it;
    it.push_back("Server:       " + server);
    it.push_back(String("Encryption:   ") + (tls ? "TLS on" : "off (plain text)"));
    it.push_back(String("Check certs:  ") + (cfg.tlsVerify ? "yes" : "no") + (tls ? "" : "  (only used with TLS)"));
    it.push_back("Port:         " + String(port));
    it.push_back("Nick:         " + cfg.nick);
    it.push_back("Channels:     " + (cfg.channels.length() ? cfg.channels : String("(none)")));
    it.push_back("Saved servers...");
    it.push_back("Find channels to join...");
    it.push_back("Windows and people...");
    it.push_back("Quick replies...");
    it.push_back(pending ? ">> Save and connect to the new server" : "Reconnect now");
    it.push_back("Disconnect");
    it.push_back(String("Join/part/quit lines: ") + (cfg.hideJoins ? "hidden" : "shown"));
    it.push_back("Ignored people (" + String(ignoreList().size()) + ")...");
    static const char *ALERTS[] = {"highlights + private msgs", "every message", "off"};
    static const char *SOUNDS[] = {"off", "quiet", "loud"};
    it.push_back(String("Alerts:       ") + ALERTS[cfg.alertLevel]);
    it.push_back(String("Alert sound:  ") + SOUNDS[cfg.alertSound]);
    it.push_back(String("Log chats to SD card: ") + (cfg.logSd ? "on" : "off"));
    it.push_back("Read saved logs...");
    it.push_back(String("Screen: ") + DIM_MODES[cfg.dimMode].label);
    it.push_back("Brightness:   " + String(cfg.brightness * 100 / 255) + "%");
    it.push_back("Calibrate touchscreen");
    it.push_back("Full setup (WiFi, nick, timezone...)");
    it.push_back("Exit to Launcher");
    it.push_back(pending ? "Close menu (saves server changes)" : "Close menu");

    String title = String("Menu - ") + (ircConnected() ? "online " : "offline ") + cfg.server;
    int p = uiPickList(title, it, sel);
    if (p < 0 || p == MI_CLOSE) break;
    sel = p;

    switch (p) {
      case MI_SERVER:
        pickServerPreset("Choose an IRC network", server, port, tls);
        break;
      case MI_TLS:
        tls = !tls;
        if (tls && port == 6667) port = 6697;
        else if (!tls && port == 6697) port = 6667;
        break;
      case MI_VERIFY:
        cfg.tlsVerify = !cfg.tlsVerify;
        cfgSave();
        break;
      case MI_PORT: {
        String v = String(port);
        if (uiPrompt("Port", "Server port. Usually 6667 for plain text, 6697 for TLS.", v, false)) {
          long n = v.toInt();
          if (n > 0 && n < 65536) port = n;
        }
        break;
      }
      case MI_NICK: {
        String v = cfg.nick;
        if (uiPrompt("Nickname", "Your IRC nickname.", v, false)) {
          v.trim();
          v.replace(" ", "_");
          if (v.length()) {
            cfg.nick = v;
            cfgSave();
            if (ircConnected()) ircHandleInput("/nick " + v);
          }
        }
        break;
      }
      case MI_CHANNELS: {
        String v = cfg.channels;
        if (uiPrompt("Channels", "Channels to join on connect, comma separated, e.g. #chat,#help\n"
                     "Used the next time you connect (use /join to join one now).", v, false)) {
          v.trim();
          v.replace(" ", "");
          cfg.channels = v;
          cfgSave();
        }
        break;
      }
      case MI_SAVED:
        if (savedServers(server, port, tls)) return;
        break;
      case MI_FIND:
        uiMarkAll();
        findChannels();
        return;
      case MI_WINDOWS:
        windowPicker();
        return;
      case MI_CONNECT:
        uiMarkAll();
        winSwitch(0);
        if (pending) ircHandleInput("/server " + server + " " + String(port) + (tls ? " tls" : " plain"));
        else ircHandleInput("/connect");
        return;
      case MI_DISCONNECT:
        uiMarkAll();
        winSwitch(0);
        ircHandleInput("/quit");
        return;
      case MI_QUICK:
        uiMarkAll();
        quickReplies();
        return;
      case MI_IGNORE:
        ignoreMenu();
        break;
      case MI_ALERT: {
        int c = uiPickList("Wake the screen, light the LED and beep for",
                           {"Highlights and private messages", "Every message", "Nothing (alerts off)"},
                           cfg.alertLevel);
        if (c >= 0) { cfg.alertLevel = c; cfgSave(); }
        break;
      }
      case MI_SOUND: {
        int c = uiPickList("Alert sound (Media I/O speaker)", {"Off", "Quiet", "Loud"}, cfg.alertSound);
        if (c >= 0) {
          cfg.alertSound = c;
          cfgSave();
          hwBeep(c);   // let them hear it
        }
        break;
      }
      case MI_LOGVIEW:
        logBrowser();
        break;
      case MI_JOINS:
        cfg.hideJoins = !cfg.hideJoins;
        cfgSave();
        break;
      case MI_LOG:
        cfg.logSd = !cfg.logSd;
        if (cfg.logSd && !sdMount()) {
          cfg.logSd = false;
          uiPickList("No SD card found - logging stays off.", {"OK"});
        }
        if (!cfg.logSd) logFlush(true);
        cfgSave();
        break;
      case MI_DIM: {
        std::vector<String> d;
        for (int i = 0; i < DIM_MODE_COUNT; i++) d.push_back(DIM_MODES[i].label);
        int c = uiPickList("Turn the screen down when idle", d, cfg.dimMode);
        if (c >= 0) {
          cfg.dimMode = c;
          cfgSave();
        }
        break;
      }
      case MI_BRIGHT: {
        static const uint8_t lv[] = {40, 90, 150, 200, 255};
        int b = uiPickList("Brightness", {"15%", "35%", "60%", "80%", "100%"}, 3);
        if (b >= 0) {
          cfg.brightness = lv[b];
          hwBacklight(cfg.brightness);
          cfgSave();
        }
        break;
      }
      case MI_TOUCH:
        uiTouchCalibrate();
        break;
      case MI_SETUP:
        uiMarkAll();
        ircHandleInput("/setup");
        return;
      case MI_EXIT:
        if (confirm("Leave DeckIRC and go back to the Launcher?", "Yes, exit")) {
          uiMarkAll();
          ircHandleInput("/exit");
          return;
        }
        break;
    }
  }

  uiMarkAll();
  bool pending = !server.equalsIgnoreCase(cfg.server) || port != cfg.port || tls != cfg.tls;
  if (pending) {
    winSwitch(0);
    ircHandleInput("/server " + server + " " + String(port) + (tls ? " tls" : " plain"));
  }
}
