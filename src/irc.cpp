// DeckIRC - WiFi + IRC protocol + slash commands.
#include "app.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>
#include <algorithm>

// Espressif's default root-CA bundle, already linked in from the prebuilt mbedTLS library
extern const uint8_t crtBundleStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t crtBundleEnd[] asm("_binary_x509_crt_bundle_end");

enum State { ST_IDLE, ST_WAIT_NET, ST_REGISTERING, ST_ONLINE };

static WiFiClient plainClient;
static WiFiClientSecure tlsClient;
static Client *cli = nullptr;
static State st = ST_IDLE;
static bool manualOff = false;
static uint32_t nextAttempt = 0, backoff = 5000;
static String myNick;
static String rx;
static uint32_t lastRx = 0, pingSent = 0;
static uint32_t wifiStart = 0;
static bool wifiWasUp = false, wifiHintShown = false;
static std::vector<String> rejoin;
static String namesChan, namesShow;

// channel browser (async LIST)
static std::vector<ChanInfo> listRes;
static String listFilter;
static bool listActive = false, listReady = false, listUsedMin = false;
static uint32_t listSeen = 0;
static const size_t LIST_KEEP = 150;   // keep the biggest matching channels

const String &ircNick() { return myNick; }
bool ircConnected() { return st == ST_ONLINE; }

// ------------------------------------------------------------ helpers
struct Msg {
  String prefix, nick, cmd;
  std::vector<String> params;
  String p(size_t i) const { return i < params.size() ? params[i] : String(); }
  String from(size_t i) const {
    String s;
    for (size_t k = i; k < params.size(); k++) {
      if (s.length()) s += ' ';
      s += params[k];
    }
    return s;
  }
};

static void parseLine(const String &line, Msg &m) {
  int n = line.length(), i = 0;
  if (n && line[0] == '@') {          // IRCv3 tags: ignored
    int sp = line.indexOf(' ');
    if (sp < 0) return;
    i = sp + 1;
  }
  while (i < n && line[i] == ' ') i++;
  if (i < n && line[i] == ':') {
    int sp = line.indexOf(' ', i);
    if (sp < 0) return;
    m.prefix = line.substring(i + 1, sp);
    i = sp + 1;
  }
  while (i < n && line[i] == ' ') i++;
  int sp = line.indexOf(' ', i);
  if (sp < 0) {
    m.cmd = line.substring(i);
  } else {
    m.cmd = line.substring(i, sp);
    i = sp + 1;
    while (i < n) {
      while (i < n && line[i] == ' ') i++;
      if (i >= n) break;
      if (line[i] == ':') { m.params.push_back(line.substring(i + 1)); break; }
      int e = line.indexOf(' ', i);
      if (e < 0) { m.params.push_back(line.substring(i)); break; }
      m.params.push_back(line.substring(i, e));
      i = e + 1;
    }
  }
  m.cmd.toUpperCase();
  int bang = m.prefix.indexOf('!');
  m.nick = bang >= 0 ? m.prefix.substring(0, bang) : m.prefix;
}

static void sendRaw(const String &line) {
  if (!cli || !cli->connected()) return;
  // one write per line (two writes could go out as two TCP/TLS packets)
  char buf[516];
  size_t n = line.length() > 510 ? 510 : line.length();
  memcpy(buf, line.c_str(), n);
  buf[n++] = '\r';
  buf[n++] = '\n';
  cli->write((const uint8_t *)buf, n);
#ifdef DECKIRC_DEBUG
  if (line.startsWith("PASS ") || line.indexOf("IDENTIFY") >= 0) DLOG(">> (hidden)\n");
  else DLOG(">> %s\n", line.c_str());
#endif
}

static bool isMe(const String &n) { return strIEq(n, myNick); }

static String stripNickPrefix(const String &n) {
  int i = 0;
  while (i < (int)n.length() && strchr("~&@%+!", n[i])) i++;
  return n.substring(i);
}

static int findNick(Window *w, const String &n) {
  for (size_t i = 0; i < w->nicks.size(); i++)
    if (strIEq(w->nicks[i], n)) return i;
  return -1;
}

static void addNick(Window *w, const String &n) {
  if (findNick(w, n) < 0 && w->nicks.size() < 1500) w->nicks.push_back(n);
}

static bool removeNick(Window *w, const String &n) {
  int i = findNick(w, n);
  if (i < 0) return false;
  w->nicks.erase(w->nicks.begin() + i);
  return true;
}

static bool containsWord(const String &text, const String &word) {
  if (!word.length()) return false;
  String t = text, w = word;
  t.toLowerCase();
  w.toLowerCase();
  int idx = 0;
  while ((idx = t.indexOf(w, idx)) >= 0) {
    bool startOk = idx == 0 || !isalnum((uint8_t)t[idx - 1]);
    int end = idx + w.length();
    bool endOk = end >= (int)t.length() || !isalnum((uint8_t)t[end]);
    if (startOk && endOk) return true;
    idx = end;
  }
  return false;
}

// ------------------------------------------------------------ connection
static void startWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(cfg.ssid.c_str(), cfg.wifiPass.c_str());
  wifiStart = millis();
  wifiHintShown = false;
  statusMsg("Connecting to WiFi \"" + cfg.ssid + "\"...", C_EVENT);
  uiSetConnState("wifi..");
}

static void onDisconnected(const String &reason) {
  if (cli) cli->stop();
  bool wasUp = st == ST_ONLINE || st == ST_REGISTERING;
  st = ST_WAIT_NET;
  rx = "";
  pingSent = 0;
  listActive = false;   // an unfinished channel search is abandoned
  for (size_t i = 1; i < windows.size(); i++) {
    Window *w = windows[i];
    if (w->type == WIN_CHANNEL && w->joined) {
      bool have = false;
      for (auto &r : rejoin) if (strIEq(r, w->name)) have = true;
      if (!have) rejoin.push_back(w->name);
      w->joined = false;
      w->nicks.clear();
      winAdd(i, "", "Disconnected", C_ERROR, C_ERROR, 1);
    }
  }
  uiSetConnState("offline");
  if (wasUp || reason.length()) statusMsg("Disconnected" + (reason.length() ? ": " + reason : String("")), C_ERROR);
  if (manualOff) {
    statusMsg("Type /connect to reconnect.", C_DIM);
  } else {
    nextAttempt = millis() + backoff;
    statusMsg("Reconnecting in " + String(backoff / 1000) + "s", C_DIM);
    backoff = min<uint32_t>(backoff * 2, 120000);
  }
}

static void doConnect() {
  uiSetConnState("connect");
  statusMsg("Connecting to " + cfg.server + ":" + String(cfg.port) + (cfg.tls ? " (TLS)" : " (plain)") + "...",
            C_EVENT);
  uiRender(true);
  bool ok;
  if (cfg.tls) {
    static int8_t verifyMode = -1;   // only reconfigure the client when the setting changes
    if (verifyMode != (int8_t)cfg.tlsVerify) {
      verifyMode = cfg.tlsVerify;
      if (cfg.tlsVerify) {
        tlsClient.setCACert(nullptr);   // clears "insecure"
        tlsClient.setCACertBundle(crtBundleStart, crtBundleEnd - crtBundleStart);
      } else {
        tlsClient.setCACertBundle(nullptr, 0);
        tlsClient.setInsecure();        // encrypted, but the server is not authenticated
      }
    }
    tlsClient.setHandshakeTimeout(12);
    ok = tlsClient.connect(cfg.server.c_str(), cfg.port, 8000);
    cli = &tlsClient;
  } else {
    ok = plainClient.connect(cfg.server.c_str(), cfg.port, 8000);
    cli = &plainClient;
  }
  if (!ok) {
    static bool hinted = false;
    String why;
    if (cfg.tls) {
      char eb[120] = {0};
      if (tlsClient.lastError(eb, sizeof(eb)) && eb[0]) why = String(" (") + eb + ")";
    }
    statusMsg("Connection failed." + why, C_ERROR);
    if (cfg.tls && cfg.tlsVerify && (why.indexOf("erif") >= 0 || why.indexOf("ertific") >= 0))
      statusMsg("The server's TLS certificate didn't check out. If you trust this server, turn off "
                "'Check certificates' in the menu.", C_NOTICE);
    if (!hinted) {
      hinted = true;
      statusMsg("Tap the screen (or Fn+MIC) to open the menu and change server / TLS / port.", C_NOTICE);
    }
    st = ST_WAIT_NET;
    cli->stop();
    uiSetConnState("offline");
    nextAttempt = millis() + backoff;
    statusMsg("Retrying in " + String(backoff / 1000) + "s", C_DIM);
    backoff = min<uint32_t>(backoff * 2, 120000);
    return;
  }
  st = ST_REGISTERING;
  myNick = cfg.nick;
  lastRx = millis();
  rx = "";
  uiSetConnState("login");
  if (cfg.serverPass.length()) sendRaw("PASS " + cfg.serverPass);
  sendRaw("NICK " + myNick);
  sendRaw("USER " + (cfg.user.length() ? cfg.user : String("deck")) + " 0 * :" + cfg.realname);
}

void ircDisconnect(const String &reason, bool manual) {
  manualOff = manual;
  if (cli && cli->connected()) onDisconnected(reason);
  else if (manual) uiSetConnState("offline");
}

void ircBegin() {
  rx.reserve(512);   // avoid regrowing the receive buffer one byte at a time
  myNick = cfg.nick;
  startWifi();
  st = ST_WAIT_NET;
}

// ------------------------------------------------------------ incoming
static int targetWindowFor(const Msg &m, const String &target) {
  if (isChannelName(target)) return winOpen(target, WIN_CHANNEL, false);
  if (isMe(m.nick)) return winOpen(target, WIN_QUERY, false);   // our own echo
  return winOpen(m.nick, WIN_QUERY, false);
}

static void handleCtcp(const Msg &m, const String &target, const String &inner, bool isNotice) {
  int sp = inner.indexOf(' ');
  String cmd = sp < 0 ? inner : inner.substring(0, sp);
  String arg = sp < 0 ? "" : inner.substring(sp + 1);
  cmd.toUpperCase();
  if (cmd == "ACTION" && !isNotice) {
    int w = targetWindowFor(m, target);
    bool hl = !isChannelName(target) || containsWord(arg, myNick);
    winAdd(w, "* " + m.nick + " ", arg, nickColor(m.nick), hl ? C_HILITE : C_ACTION, hl ? 3 : 2);
    return;
  }
  if (isNotice) {
    curMsg("CTCP " + cmd + " reply from " + m.nick + ": " + arg, C_NOTICE);
    return;
  }
  if (cmd == "VERSION") {
    sendRaw("NOTICE " + m.nick + " :\x01VERSION DeckIRC " DECKIRC_VERSION " (Attaky Cyber Deck, ESP32-S3)\x01");
  } else if (cmd == "PING") {
    sendRaw("NOTICE " + m.nick + " :\x01PING " + arg + "\x01");
  } else if (cmd == "TIME") {
    time_t now = time(nullptr);
    char b[40];
    strftime(b, sizeof(b), "%a %b %d %H:%M:%S %Y", localtime(&now));
    sendRaw("NOTICE " + m.nick + " :\x01TIME " + String(b) + "\x01");
  }
  statusMsg("CTCP " + cmd + " from " + m.nick, C_DIM);
}

static void handle(const Msg &m) {
  const String &c = m.cmd;

  if (c == "PING") { sendRaw("PONG :" + m.p(0)); return; }
  if (c == "PONG") { pingSent = 0; return; }

  if (c == "001") {
    st = ST_ONLINE;
    myNick = m.p(0);
    backoff = 5000;
    uiSetConnState("online");
    statusMsg(m.p(1), C_EVENT);
    if (cfg.nickservPass.length()) sendRaw("PRIVMSG NickServ :IDENTIFY " + cfg.nickservPass);
    std::vector<String> chans;
    auto addChan = [&](String ch) {
      ch.trim();
      if (!ch.length()) return;
      if (!isChannelName(ch)) ch = "#" + ch;
      for (auto &x : chans) if (strIEq(x, ch)) return;
      chans.push_back(ch);
    };
    String list = cfg.channels;
    int start = 0;
    while (start <= (int)list.length()) {
      int comma = list.indexOf(',', start);
      if (comma < 0) comma = list.length();
      addChan(list.substring(start, comma));
      start = comma + 1;
    }
    for (auto &r : rejoin) addChan(r);
    rejoin.clear();
    for (auto &ch : chans) sendRaw("JOIN " + ch);
    return;
  }

  if (c == "433") {  // nick in use
    if (st == ST_REGISTERING) {
      myNick += "_";
      statusMsg("Nick in use, trying " + myNick, C_NOTICE);
      sendRaw("NICK " + myNick);
    } else {
      curMsg("Nick " + m.p(1) + " is already in use", C_ERROR);
    }
    return;
  }

  if ((c == "PRIVMSG" || c == "NOTICE" || c == "INVITE") && !isMe(m.nick) && isIgnored(m.nick)) return;

  if (c == "PRIVMSG" || c == "NOTICE") {
    String target = m.p(0), text = m.p(1);
    bool notice = c == "NOTICE";
    if (text.length() >= 2 && text[0] == '\x01') {
      String inner = text.substring(1);
      if (inner.endsWith("\x01")) inner.remove(inner.length() - 1);
      handleCtcp(m, target, inner, notice);
      return;
    }
    if (notice) {
      bool fromServer = m.prefix.indexOf('!') < 0;
      if (fromServer || st != ST_ONLINE) {
        winAdd(0, "-" + (m.nick.length() ? m.nick : String("server")) + "- ", text, C_NOTICE, C_DIM, 1);
      } else if (isChannelName(target)) {
        int w = winOpen(target, WIN_CHANNEL, false);
        winAdd(w, "-" + m.nick + "- ", text, C_NOTICE, C_TEXT, 2);
      } else {
        winAdd(curWin, "-" + m.nick + "- ", text, C_NOTICE, C_TEXT, 0);
        if (curWin != 0) winAdd(0, "-" + m.nick + "- ", text, C_NOTICE, C_TEXT, 0);
      }
      return;
    }
    int w = targetWindowFor(m, target);
    bool query = !isChannelName(target);
    bool hl = (!isMe(m.nick)) && (query || containsWord(text, myNick));
    winAdd(w, "<" + m.nick + "> ", text, isMe(m.nick) ? C_SELF : nickColor(m.nick),
           hl ? C_HILITE : C_TEXT, hl ? 3 : 2);
    return;
  }

  if (c == "JOIN") {
    String ch = m.p(0);
    if (isMe(m.nick)) {
      int w = winOpen(ch, WIN_CHANNEL, true);
      windows[w]->joined = true;
      windows[w]->nicks.clear();
      winAdd(w, "", "You joined " + ch, C_EVENT, C_EVENT, 1);
    } else {
      int w = winFind(ch);
      if (w >= 0) {
        addNick(windows[w], m.nick);
        if (!cfg.hideJoins && !isIgnored(m.nick)) winAdd(w, "", "-> " + m.nick + " joined", C_DIM, C_DIM, 1);
      }
    }
    return;
  }

  if (c == "PART") {
    String ch = m.p(0), why = m.p(1);
    int w = winFind(ch);
    if (w < 0) return;
    if (isMe(m.nick)) {
      windows[w]->joined = false;
      windows[w]->nicks.clear();
      winAdd(w, "", "You left " + ch, C_EVENT, C_EVENT, 1);
    } else {
      removeNick(windows[w], m.nick);
      if (!cfg.hideJoins && !isIgnored(m.nick)) winAdd(w, "", "<- " + m.nick + " left" + (why.length() ? " (" + why + ")" : String("")), C_DIM, C_DIM, 1);
    }
    return;
  }

  if (c == "KICK") {
    String ch = m.p(0), victim = m.p(1), why = m.p(2);
    int w = winFind(ch);
    if (w < 0) return;
    if (isMe(victim)) {
      windows[w]->joined = false;
      windows[w]->nicks.clear();
      winAdd(w, "", "You were kicked by " + m.nick + " (" + why + ")", C_ERROR, C_ERROR, 3);
    } else {
      removeNick(windows[w], victim);
      winAdd(w, "", "<- " + victim + " was kicked by " + m.nick + " (" + why + ")", C_DIM, C_DIM, 1);
    }
    return;
  }

  if (c == "QUIT") {
    String why = m.p(0);
    for (size_t i = 1; i < windows.size(); i++) {
      Window *w = windows[i];
      bool hit = (w->type == WIN_CHANNEL && removeNick(w, m.nick)) ||
                 (w->type == WIN_QUERY && strIEq(w->name, m.nick));
      if (hit && !cfg.hideJoins && !isIgnored(m.nick)) winAdd(i, "", "<- " + m.nick + " quit" + (why.length() ? " (" + why + ")" : String("")), C_DIM, C_DIM, 1);
    }
    return;
  }

  if (c == "NICK") {
    String nn = m.p(0);
    if (isMe(m.nick)) {
      myNick = nn;
      statusMsg("You are now known as " + nn, C_EVENT);
    }
    for (size_t i = 1; i < windows.size(); i++) {
      Window *w = windows[i];
      int idx = findNick(w, m.nick);
      if (w->type == WIN_CHANNEL && idx >= 0) {
        w->nicks[idx] = nn;
        winAdd(i, "", m.nick + " is now " + nn, C_DIM, C_DIM, 1);
      } else if (w->type == WIN_QUERY && strIEq(w->name, m.nick)) {
        w->name = nn;
        winAdd(i, "", m.nick + " is now " + nn, C_DIM, C_DIM, 1);
        uiMarkTop();
      }
    }
    return;
  }

  if (c == "TOPIC") {
    int w = winFind(m.p(0));
    if (w < 0) return;
    windows[w]->topic = m.p(1);
    winAdd(w, "", m.nick + " changed the topic to: " + m.p(1), C_EVENT, C_EVENT, 1);
    uiMarkTop();
    return;
  }
  if (c == "332") {
    int w = winOpen(m.p(1), WIN_CHANNEL, false);
    windows[w]->topic = m.p(2);
    winAdd(w, "", "Topic: " + m.p(2), C_EVENT, C_EVENT, 1);
    uiMarkTop();
    return;
  }
  if (c == "331") {
    int w = winFind(m.p(1));
    if (w >= 0) winAdd(w, "", "No topic set", C_DIM, C_DIM, 1);
    return;
  }
  if (c == "353") {
    String ch = m.p(2);
    int w = winFind(ch);
    if (w < 0) return;
    if (!strIEq(namesChan, ch)) { windows[w]->nicks.clear(); namesChan = ch; }
    String list = m.p(3);
    int start = 0;
    while (start < (int)list.length()) {
      int sp = list.indexOf(' ', start);
      if (sp < 0) sp = list.length();
      String n = stripNickPrefix(list.substring(start, sp));
      if (n.length()) addNick(windows[w], n);
      start = sp + 1;
    }
    if (strIEq(namesShow, ch)) winAdd(w, "", "Names: " + list, C_DIM, C_TEXT, 0);
    return;
  }
  if (c == "366") {
    int w = winFind(m.p(1));
    if (w >= 0) winAdd(w, "", String(windows[w]->nicks.size()) + " users in " + m.p(1), C_DIM, C_DIM, 1);
    namesChan = "";
    namesShow = "";
    return;
  }
  if (c == "333" || c == "329" || c == "CAP" || c == "AWAY") return;

  if (listActive && c == "321") return;
  if (listActive && c == "322") {   // <me> <channel> <users> :<topic>
    listSeen++;
    ChanInfo ci{m.p(1), (uint16_t)m.p(2).toInt(), m.p(3)};
    if (listFilter.length()) {
      String n = ci.name, t = ci.topic;
      n.toLowerCase();
      t.toLowerCase();
      if (n.indexOf(listFilter) < 0 && t.indexOf(listFilter) < 0) return;
    }
    if (ci.topic.length() > 120) ci.topic = ci.topic.substring(0, 120);
    if (listRes.size() >= LIST_KEEP) {
      size_t lo = 0;
      for (size_t i = 1; i < listRes.size(); i++)
        if (listRes[i].users < listRes[lo].users) lo = i;
      if (listRes[lo].users >= ci.users) return;
      listRes[lo] = ci;
    } else {
      listRes.push_back(ci);
    }
    if (listSeen % 500 == 0) uiSetConnState("list " + String(listSeen));
    return;
  }
  if (listActive && c == "323") {
    if (listUsedMin && listSeen == 0) {   // server didn't understand "LIST >2": ask again plainly
      listUsedMin = false;
      sendRaw("LIST");
      return;
    }
    listActive = false;
    listReady = true;
    uiSetConnState("online");
    std::sort(listRes.begin(), listRes.end(),
              [](const ChanInfo &a, const ChanInfo &b) { return a.users > b.users; });
    return;
  }

  if (c == "MODE") {
    String t = m.p(0);
    if (isChannelName(t)) {
      int w = winFind(t);
      if (w >= 0) winAdd(w, "", m.nick + " sets mode " + m.from(1), C_DIM, C_DIM, 1);
    } else {
      statusMsg("Mode " + m.from(1), C_DIM);
    }
    return;
  }
  if (c == "INVITE") {
    winAdd(curWin, "", m.nick + " invites you to " + m.p(1) + "  (/join " + m.p(1) + ")", C_HILITE, C_HILITE, 3);
    return;
  }
  if (c == "ERROR") {
    statusMsg("ERROR: " + m.p(0), C_ERROR);
    return;
  }
  if (c == "305" || c == "306") { curMsg(m.p(1), C_DIM); return; }

  // whois / errors -> current window; everything else numeric -> status
  static const char *toCurrent[] = {"311", "312", "313", "317", "318", "319", "330", "338", "378", "671",
                                    "301", "401", "403", "404", "405", "421", "442", "443", "461",
                                    "471", "473", "474", "475", "477", "482", "324"};
  for (auto *code : toCurrent) {
    if (c == code) {
      bool err = c[0] == '4';
      curMsg(m.from(1), err ? C_ERROR : C_EVENT);
      return;
    }
  }
  if (c.length() == 3 && isdigit((uint8_t)c[0])) {
    statusMsg(m.from(1), C_DIM);
    return;
  }
  statusMsg(c + " " + m.from(0), C_DIM);
}

// ------------------------------------------------------------ outgoing
static void curLines(const String &d, uint16_t color) {
  int s = 0;
  while (s < (int)d.length()) {
    int nl = d.indexOf('\n', s);
    if (nl < 0) nl = d.length();
    curMsg(d.substring(s, nl), color);
    s = nl + 1;
  }
}

static bool requireOnline() {
  if (st == ST_ONLINE) return true;
  curMsg("Not connected to a server (type /connect)", C_ERROR);
  return false;
}

void ircStartList(const String &filter) {
  if (!requireOnline()) return;
  if (listActive) { curMsg("A channel search is already running.", C_ERROR); return; }
  listRes.clear();
  listFilter = filter;
  listFilter.trim();
  listFilter.toLowerCase();
  listActive = true;
  listReady = false;
  listSeen = 0;
  // With no search text, ask only for channels with 3+ users (much shorter list).
  listUsedMin = !listFilter.length();
  sendRaw(listUsedMin ? "LIST >2" : "LIST");
  curMsg("Searching channels" + (listFilter.length() ? " for \"" + listFilter + "\"" : String("")) +
         "... the results open when the server finishes.", C_EVENT);
}

bool ircListDone() {
  if (!listReady) return false;
  listReady = false;
  return true;
}

std::vector<ChanInfo> &ircListResults() { return listRes; }

static void sendPrivmsg(const String &target, const String &text, bool action) {
  // keep each message well under the 512 byte line limit
  const int CHUNK = 400;
  for (int i = 0; i < (int)text.length(); i += CHUNK) {
    String part = text.substring(i, i + CHUNK);
    if (action) sendRaw("PRIVMSG " + target + " :\x01" "ACTION " + part + "\x01");
    else sendRaw("PRIVMSG " + target + " :" + part);
  }
  int w = winFind(target);
  if (w >= 0) {
    if (action) winAdd(w, "* " + myNick + " ", text, C_SELF, C_ACTION, 0);
    else winAdd(w, "<" + myNick + "> ", text, C_SELF, C_TEXT, 0);
  } else {
    winAdd(curWin, "-> *" + target + "* ", text, C_SELF, C_TEXT, 0);
  }
}

static void showHelp() {
  const char *lines[] = {
    "DeckIRC " DECKIRC_VERSION " commands:",
    "/join #chan [key]   /part [#chan] [msg]   /close",
    "/msg nick text   /query nick   /me action   /notice t txt",
    "/nick name   /topic [text]   /names   /whois nick",
    "/away [msg]   /raw LINE   /quit [msg]   /connect",
    "/server host [port] [tls|plain]   /wifi (reconnect WiFi)",
    "/win N   /clear   /set [key value]   /setup   /bright N",
    "/exit (back to launcher)   /reboot   /menu   /touchcal",
    "/list [text] = find channels   /windows = window list",
    "/ignore [nick]   /unignore nick   /logs   /quick",
    "Tap the input line = quick replies",
    "Tap the screen or Fn+MIC = menu. Tap the top bar = windows",
    "BOOT button, Fn+. or Fn+# = /",
    "Keys: Fn+1..0 or Alt+1..0 = window N, D-pad L/R = prev/next",
    "window, MIC = next active window, D-pad U/D & L1/R2 scroll,",
    "TAB = complete nick, Alt+I/K = history, Alt+J/L = cursor,",
    "Fn+DEL = clear line, LAG = back to bottom. See README.",
  };
  for (auto *l : lines) curMsg(l, C_EVENT);
}

void ircHandleInput(const String &lineIn) {
  String line = lineIn;
  Window *W = windows[curWin];
  if (line.startsWith("//")) line = line.substring(1);
  else if (line[0] == '/') {
    int sp = line.indexOf(' ');
    String cmd = sp < 0 ? line.substring(1) : line.substring(1, sp);
    String rest = sp < 0 ? "" : line.substring(sp + 1);
    rest.trim();
    cmd.toLowerCase();
    int sp2 = rest.indexOf(' ');
    String a1 = sp2 < 0 ? rest : rest.substring(0, sp2);
    String a2 = sp2 < 0 ? "" : rest.substring(sp2 + 1);

    if (cmd == "help" || cmd == "h" || cmd == "?") { showHelp(); return; }
    if (cmd == "join" || cmd == "j") {
      if (!requireOnline()) return;
      if (!a1.length()) { curMsg("Usage: /join #channel [key]", C_ERROR); return; }
      if (!isChannelName(a1)) a1 = "#" + a1;
      sendRaw("JOIN " + a1 + (a2.length() ? " " + a2 : String("")));
      return;
    }
    if (cmd == "part" || cmd == "leave") {
      if (!requireOnline()) return;
      String ch = a1, why = a2;
      if (!isChannelName(ch)) { why = rest; ch = W->type == WIN_CHANNEL ? W->name : ""; }
      if (!ch.length()) { curMsg("Usage: /part #channel [message]", C_ERROR); return; }
      sendRaw("PART " + ch + (why.length() ? " :" + why : String("")));
      return;
    }
    if (cmd == "close" || cmd == "wc") {
      if (curWin == 0) { curMsg("The status window can't be closed", C_ERROR); return; }
      if (W->type == WIN_CHANNEL && W->joined && st == ST_ONLINE) sendRaw("PART " + W->name);
      winClose(curWin);
      return;
    }
    if (cmd == "msg" || cmd == "m") {
      if (!requireOnline()) return;
      if (!a1.length() || !a2.length()) { curMsg("Usage: /msg target text", C_ERROR); return; }
      sendPrivmsg(a1, a2, false);
      return;
    }
    if (cmd == "query" || cmd == "q") {
      if (!a1.length()) { curMsg("Usage: /query nick [text]", C_ERROR); return; }
      winOpen(a1, isChannelName(a1) ? WIN_CHANNEL : WIN_QUERY, true);
      if (a2.length() && requireOnline()) sendPrivmsg(a1, a2, false);
      return;
    }
    if (cmd == "me") {
      if (!requireOnline()) return;
      if (curWin == 0) { curMsg("Switch to a channel or query first", C_ERROR); return; }
      sendPrivmsg(W->name, rest, true);
      return;
    }
    if (cmd == "notice") {
      if (!requireOnline()) return;
      sendRaw("NOTICE " + a1 + " :" + a2);
      winAdd(curWin, "-> -" + a1 + "- ", a2, C_NOTICE, C_TEXT, 0);
      return;
    }
    if (cmd == "nick") {
      if (!a1.length()) { curMsg("Your nick is " + myNick, C_EVENT); return; }
      if (st == ST_ONLINE || st == ST_REGISTERING) sendRaw("NICK " + a1);
      else { myNick = a1; cfg.nick = a1; cfgSave(); curMsg("Nick set to " + a1, C_EVENT); }
      return;
    }
    if (cmd == "topic") {
      if (W->type != WIN_CHANNEL) { curMsg("Not a channel window", C_ERROR); return; }
      if (!rest.length()) { curMsg("Topic: " + W->topic, C_EVENT); return; }
      if (requireOnline()) sendRaw("TOPIC " + W->name + " :" + rest);
      return;
    }
    if (cmd == "names") {
      String ch = a1.length() ? a1 : (W->type == WIN_CHANNEL ? W->name : "");
      if (!ch.length() || !requireOnline()) return;
      namesShow = ch;
      sendRaw("NAMES " + ch);
      return;
    }
    if (cmd == "whois" || cmd == "wi") {
      String n = a1.length() ? a1 : (W->type == WIN_QUERY ? W->name : "");
      if (n.length() && requireOnline()) sendRaw("WHOIS " + n);
      return;
    }
    if (cmd == "away") {
      if (requireOnline()) sendRaw(rest.length() ? "AWAY :" + rest : String("AWAY"));
      return;
    }
    if (cmd == "raw" || cmd == "quote") {
      if (requireOnline()) sendRaw(rest);
      return;
    }
    if (cmd == "quit" || cmd == "disconnect") {
      if (st == ST_ONLINE || st == ST_REGISTERING)
        sendRaw("QUIT :" + (rest.length() ? rest : String("DeckIRC on an Attaky Cyber Deck")));
      delay(200);
      ircDisconnect("", true);
      return;
    }
    if (cmd == "connect" || cmd == "reconnect") {
      if (cli && cli->connected()) { manualOff = false; onDisconnected("reconnecting"); }
      manualOff = false;
      backoff = 5000;
      nextAttempt = millis();
      return;
    }
    if (cmd == "server") {
      if (!a1.length()) { curMsg("Server: " + cfg.server + ":" + String(cfg.port) + (cfg.tls ? " TLS" : " plain"), C_EVENT); return; }
      cfg.server = a1;
      String r = a2;
      r.toLowerCase();
      if (r.indexOf("plain") >= 0) { cfg.tls = false; if (!r.toInt()) cfg.port = 6667; }
      else if (r.indexOf("tls") >= 0 || r.indexOf("ssl") >= 0) { cfg.tls = true; if (!r.toInt()) cfg.port = 6697; }
      if (r.toInt() > 0) cfg.port = r.toInt();
      cfgSave();
      if (cli && cli->connected()) { sendRaw("QUIT :changing server"); onDisconnected(""); }
      rejoin.clear();
      manualOff = false;
      backoff = 5000;
      nextAttempt = millis();
      return;
    }
    if (cmd == "wifi") {
      WiFi.disconnect();
      delay(100);
      startWifi();
      return;
    }
    if (cmd == "win" || cmd == "w") {
      int n = a1.toInt();
      if (n >= 1 && n <= (int)windows.size()) winSwitch(n - 1);
      else {
        for (size_t i = 0; i < windows.size(); i++)
          curMsg(String(i + 1) + ": " + windows[i]->name, C_EVENT);
      }
      return;
    }
    if (cmd == "clear") { winClear(curWin); return; }
    if (cmd == "set") {
      if (!a1.length()) {
        String d = cfgDump();
        int s = 0;
        while (s < (int)d.length()) {
          int nl = d.indexOf('\n', s);
          if (nl < 0) nl = d.length();
          curMsg(d.substring(s, nl), C_EVENT);
          s = nl + 1;
        }
        return;
      }
      if (cfgSet(a1, a2)) {
        cfgSave();
        if (a1.equalsIgnoreCase("brightness") || a1.equalsIgnoreCase("bright")) hwBacklight(cfg.brightness);
        if (a1.equalsIgnoreCase("tz") || a1.equalsIgnoreCase("timezone")) { setenv("TZ", cfg.tz.c_str(), 1); tzset(); }
        curMsg("Saved " + a1 + ". (/wifi or /connect to apply network changes)", C_EVENT);
      } else {
        curMsg("Unknown setting: " + a1, C_ERROR);
      }
      return;
    }
    if (cmd == "save") { cfgSave(); curMsg("Settings saved", C_EVENT); return; }
    if (cmd == "setup") {
      if (st == ST_ONLINE || st == ST_REGISTERING) sendRaw("QUIT :reconfiguring");
      ircDisconnect("", true);
      bool ok = runSetupWizard();
      uiMarkAll();
      if (ok) {
        hwBacklight(cfg.brightness);
        setenv("TZ", cfg.tz.c_str(), 1);
        tzset();
      }
      WiFi.disconnect();
      delay(100);
      startWifi();
      manualOff = false;
      backoff = 5000;
      nextAttempt = millis();
      return;
    }
    if (cmd == "bright" || cmd == "brightness") {
      cfgSet("brightness", a1);
      hwBacklight(cfg.brightness);
      cfgSave();
      return;
    }
    if (cmd == "exit" || cmd == "launcher") {
      if (st == ST_ONLINE) sendRaw("QUIT :DeckIRC on an Attaky Cyber Deck");
      logFlush(true);
      uiSplash("Leaving DeckIRC", "starting the Launcher...");
      delay(400);
      String err = hwExitToLauncher();
      uiMarkAll();
      winSwitch(0);
      curLines("Couldn't switch to the Launcher: " + err, C_ERROR);
      return;
    }
    if (cmd == "reboot" || cmd == "restart") { logFlush(true); ESP.restart(); return; }
    if (cmd == "list") { ircStartList(rest); return; }
    if (cmd == "ignore" || cmd == "unignore") {
      bool on = cmd == "ignore";
      if (!a1.length()) {
        auto l = ignoreList();
        if (l.empty()) curMsg("Nobody is ignored.", C_EVENT);
        for (auto &n : l) curMsg("Ignoring " + n, C_EVENT);
        return;
      }
      curMsg(setIgnored(a1, on) ? (on ? "Now ignoring " : "No longer ignoring ") + a1
                                : a1 + (on ? " was already ignored" : " wasn't ignored"),
             C_EVENT);
      return;
    }
    if (cmd == "logs") { logBrowser(); return; }
    if (cmd == "quick") { quickReplies(); return; }
    if (cmd == "windows") { windowPicker(); return; }
    if (cmd == "menu") { menuRun(); return; }
    if (cmd == "touchcal") { uiTouchCalibrate(); return; }
    if (cmd == "parts") { curLines(hwAppPartitions(), C_EVENT); return; }

    // Unknown: pass through as a raw command (/mode, /invite, /kick, /list ...)
    if (!requireOnline()) return;
    String up = cmd;
    up.toUpperCase();
    sendRaw(up + (rest.length() ? " " + rest : String("")));
    return;
  }

  // plain text -> current window target
  if (curWin == 0) {
    curMsg("This is the status window. Use /join #channel or /msg nick text", C_ERROR);
    return;
  }
  if (!requireOnline()) return;
  sendPrivmsg(W->name, line, false);
}

// ------------------------------------------------------------ main loop
void ircLoop() {
  uint32_t now = millis();
  bool wifiUp = WiFi.status() == WL_CONNECTED;

  if (wifiUp && !wifiWasUp) {
    statusMsg("WiFi connected, IP " + WiFi.localIP().toString(), C_EVENT);
    configTzTime(cfg.tz.c_str(), "pool.ntp.org", "time.nist.gov");
    if (st == ST_WAIT_NET && !manualOff && (int32_t)(nextAttempt - now) > 1000) nextAttempt = now;
  } else if (!wifiUp && wifiWasUp) {
    statusMsg("WiFi lost", C_ERROR);
    wifiStart = now;
    wifiHintShown = false;
  }
  wifiWasUp = wifiUp;

  if (!wifiUp) {
    if (st != ST_ONLINE && st != ST_REGISTERING) uiSetConnState("no wifi");
    if (!wifiHintShown && now - wifiStart > 25000) {
      wifiHintShown = true;
      statusMsg("Still no WiFi. Check the network, or type /setup to change it.", C_NOTICE);
    }
  }

  if (st == ST_WAIT_NET) {
    if (wifiUp && !manualOff && (int32_t)(now - nextAttempt) >= 0) doConnect();
    return;
  }
  if (st != ST_REGISTERING && st != ST_ONLINE) return;

  if (!cli->connected()) {
    onDisconnected("connection closed");
    return;
  }

  // read with a budget so the keyboard stays responsive during floods
  uint8_t buf[256];
  int budget = 4096;
  while (budget > 0) {
    int avail = cli->available();
    if (avail <= 0) break;
    int n = cli->read(buf, min(avail, (int)sizeof(buf)));
    if (n <= 0) break;
    budget -= n;
    lastRx = now;
    pingSent = 0;
    for (int i = 0; i < n; i++) {
      char ch = buf[i];
      if (ch == '\n') {
        if (rx.endsWith("\r")) rx.remove(rx.length() - 1);
        if (rx.length()) {
          DLOG("<< %s\n", rx.c_str());
          Msg m;
          parseLine(rx, m);
          if (m.cmd.length()) handle(m);
        }
        rx = "";
      } else if (rx.length() < 1024) {
        rx += ch;
      }
    }
  }

  if (st == ST_ONLINE) {
    if (!pingSent && now - lastRx > 120000) {
      sendRaw("PING :deckirc");
      pingSent = now;
    } else if (pingSent && now - pingSent > 60000) {
      onDisconnected("ping timeout");
    }
  } else if (st == ST_REGISTERING && now - lastRx > 60000) {
    onDisconnected("no response from server");
  }
}
