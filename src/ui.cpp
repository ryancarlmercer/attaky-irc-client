// DeckIRC - screen, windows/scrollback, input line, modal prompts.
// Display: 2.0" ST7789, landscape 320x240 via setRotation(3) (panel is mounted 180 deg).
#include "app.h"
#include <TFT_eSPI.h>
#include <time.h>

static TFT_eSPI tft;

std::vector<Window *> windows;
int curWin = 0;

static const int SW = 320, SH = 240;
static const int CW = 6;                      // GLCD font cell width
static const int LH = 10;                     // line height (8px glyph + 2px gap)
static const int TOP_H = 12;
static const int INPUT_ROWS = 2;
static const int INPUT_Y = SH - INPUT_ROWS * LH;        // 220
static const int MSG_Y = TOP_H + 2;                      // 14
static const int MSG_ROWS = (INPUT_Y - 3 - MSG_Y) / LH;  // 20
static const int COLS = SW / CW;                         // 53
static const int MAX_LINES_PER_WIN = 300;
static const size_t MAX_BYTES = 80 * 1024;               // total scrollback text
static const int MAX_SEGS = 24;

static size_t totalBytes = 0;
static bool dTop = true, dMsg = true, dInput = true, dFrame = true;
static String connState = "offline";
static uint8_t lastMods = 0;
static uint32_t lastTopRefresh = 0, lastRender = 0;

// input line state
static String input;
static int cursorPos = 0, inView = 0;
static std::vector<String> history;
static int histPos = -1;
static String histSaved;
static bool submitted = false;
static String submittedLine;
static int tabIndex = -1, tabStart = 0;
static String tabBase;

// ------------------------------------------------------------ utils
bool strIEq(const String &a, const String &b) { return a.equalsIgnoreCase(b); }

bool isChannelName(const String &s) {
  return s.length() > 0 && (s[0] == '#' || s[0] == '&' || s[0] == '!' || s[0] == '+');
}

uint16_t nickColor(const String &nick) {
  static const uint16_t pal[] = {0x07E0, 0xFD20, 0x5D1F, 0xF81F, 0x07FF, 0xFFE0,
                                 0xFB2C, 0x9FF3, 0xB5DF, 0xFC10, 0x4FEA, 0xDEFB};
  uint32_t h = 5381;
  for (size_t i = 0; i < nick.length(); i++) h = h * 33 + (uint8_t)tolower(nick[i]);
  return pal[h % (sizeof(pal) / sizeof(pal[0]))];
}

// Strip mIRC formatting, map common UTF-8 to ASCII, everything else -> '?'
static String cleanText(const String &in) {
  String out;
  out.reserve(in.length());
  size_t n = in.length();
  for (size_t i = 0; i < n; i++) {
    uint8_t c = in[i];
    if (c == 0x03) {  // colour: ^C[fg[,bg]]
      int d = 0;
      while (d < 2 && i + 1 < n && isdigit((uint8_t)in[i + 1])) { i++; d++; }
      if (d && i + 2 < n && in[i + 1] == ',' && isdigit((uint8_t)in[i + 2])) {
        i++;
        d = 0;
        while (d < 2 && i + 1 < n && isdigit((uint8_t)in[i + 1])) { i++; d++; }
      }
      continue;
    }
    if (c == 0x04) {  // hex colour
      int d = 0;
      while (d < 6 && i + 1 < n && isxdigit((uint8_t)in[i + 1])) { i++; d++; }
      continue;
    }
    if (c == '\t') { out += ' '; continue; }
    if (c < 0x20 || c == 0x7F) continue;
    if (c < 0x80) { out += (char)c; continue; }
    // UTF-8
    uint32_t cp = 0;
    int extra = 0;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
    else { out += '?'; continue; }
    for (int e = 0; e < extra && i + 1 < n; e++) {
      uint8_t cc = in[i + 1];
      if ((cc & 0xC0) != 0x80) break;
      cp = (cp << 6) | (cc & 0x3F);
      i++;
    }
    switch (cp) {
      case 0x2018: case 0x2019: case 0x2032: out += '\''; break;
      case 0x201C: case 0x201D: case 0x2033: out += '"'; break;
      case 0x2013: case 0x2014: case 0x2212: out += '-'; break;
      case 0x2026: out += "..."; break;
      case 0x00A0: out += ' '; break;
      case 0x2022: out += '*'; break;
      case 0xFE0F: case 0x200D: case 0x200B: break;   // invisible joiners
      default: out += '?';
    }
  }
  return out;
}

static String timestamp() {
  time_t now = time(nullptr);
  if (now < 1700000000) return "";
  struct tm t;
  localtime_r(&now, &t);
  char b[8];
  snprintf(b, sizeof(b), "%02d:%02d ", t.tm_hour, t.tm_min);
  return String(b);
}

// ------------------------------------------------------------ wrapping
struct Seg {
  uint16_t s, e;
  bool cont;
};

static int indentFor(const Line &L) {
  int ind = L.tsLen + L.preLen;
  if (ind > 20) ind = L.tsLen;
  if (ind > 20) ind = 0;
  return ind;
}

static int wrapLine(const Line &L, Seg *out, int maxSegs) {
  int indent = indentFor(L);
  int n = 0, pos = 0;
  bool first = true;
  while (pos < L.len && n < maxSegs) {
    if (!first) while (pos < L.len && L.text[pos] == ' ') pos++;
    if (pos >= L.len) break;
    int cap = first ? COLS : COLS - indent;
    int end = pos + cap;
    if (end >= L.len) {
      end = L.len;
    } else {
      int brk = end;
      while (brk > pos && L.text[brk] != ' ') brk--;
      if (brk > pos + cap / 3) end = brk;
    }
    out[n++] = {(uint16_t)pos, (uint16_t)end, !first};
    pos = end;
    first = false;
  }
  if (n == 0) out[n++] = {0, 0, false};
  return n;
}

static int rowsOf(const Line &L) {
  Seg s[MAX_SEGS];
  return wrapLine(L, s, MAX_SEGS);
}

// Index of the first unread line, or -1. Only shown when some already-read lines are
// still in the scrollback above it (otherwise the marker would just sit at the top).
static int unreadIndex(const Window *w) {
  uint32_t base = w->total - w->lines.size();
  if (w->readUpTo >= w->total || w->readUpTo <= base) return -1;
  return w->readUpTo - base;
}

static int totalRows(Window *w) {
  int r = unreadIndex(w) >= 0 ? 1 : 0;
  for (auto &L : w->lines) r += L.rows;
  return r;
}

// ------------------------------------------------------------ windows
static void freeLine(Line &L) {
  totalBytes -= L.len + 1;
  free(L.text);
}

static void trimMemory() {
  while (totalBytes > MAX_BYTES) {
    Window *big = nullptr;
    for (auto *w : windows)
      if (!big || w->lines.size() > big->lines.size()) big = w;
    if (!big || big->lines.empty()) break;
    freeLine(big->lines.front());
    big->lines.pop_front();
  }
}

int winFind(const String &name) {
  for (size_t i = 0; i < windows.size(); i++)
    if (strIEq(windows[i]->name, name)) return i;
  return -1;
}

int winOpen(const String &name, WinType type, bool focus) {
  int w = winFind(name);
  if (w < 0) {
    Window *nw = new Window();
    nw->name = name;
    nw->type = type;
    windows.push_back(nw);
    w = windows.size() - 1;
    dTop = true;
  }
  if (focus) winSwitch(w);
  return w;
}

void winClear(int w) {
  if (w < 0 || w >= (int)windows.size()) return;
  for (auto &L : windows[w]->lines) freeLine(L);
  windows[w]->lines.clear();
  windows[w]->scroll = 0;
  if (w == curWin) dMsg = true;
}

void winClose(int w) {
  if (w <= 0 || w >= (int)windows.size()) return;
  winClear(w);
  delete windows[w];
  windows.erase(windows.begin() + w);
  if (curWin >= w) curWin = curWin > 0 ? curWin - 1 : 0;
  if (curWin >= (int)windows.size()) curWin = windows.size() - 1;
  windows[curWin]->activity = 0;
  uiMarkAll();
}

void winSwitch(int w) {
  if (w < 0 || w >= (int)windows.size()) return;
  if (curWin < (int)windows.size()) windows[curWin]->readUpTo = windows[curWin]->total;   // leaving
  curWin = w;
  windows[w]->activity = 0;
  tabIndex = -1;
  dTop = dMsg = true;
}

void winAdd(int w, const String &prefix, const String &body, uint16_t preColor,
            uint16_t bodyColor, uint8_t activity) {
  if (w < 0 || w >= (int)windows.size()) return;
  Window *W = windows[w];
  String ts = timestamp();
  String pre = cleanText(prefix);
  String txt = cleanText(body);
  String all = ts + pre + txt;
  if (all.length() > 600) all = all.substring(0, 600);

  Line L;
  L.len = all.length();
  L.text = (char *)malloc(L.len + 1);
  if (!L.text) return;
  memcpy(L.text, all.c_str(), L.len + 1);
  L.tsLen = ts.length();
  L.preLen = pre.length() > 60 ? 60 : pre.length();
  L.preColor = preColor;
  L.bodyColor = bodyColor;
  totalBytes += L.len + 1;
  L.rows = rowsOf(L);

  W->lines.push_back(L);
  W->total++;
  if (W->scroll > 0) W->scroll += L.rows;  // keep the view still while reading back
  while ((int)W->lines.size() > MAX_LINES_PER_WIN) {
    freeLine(W->lines.front());
    W->lines.pop_front();
  }
  trimMemory();

  if (w == curWin) {
    dMsg = true;
  } else if (activity > W->activity) {
    W->activity = activity;
    dTop = true;
  }
  alertEvent(activity);                            // wake / beep per the alert settings
  if (W->type != WIN_STATUS) logLine(W->name, pre + txt);
  DLOG("[%s] %s\n", W->name.c_str(), all.c_str());
}

void statusMsg(const String &body, uint16_t color) { winAdd(0, "", body, color, color, 1); }
void curMsg(const String &body, uint16_t color) { winAdd(curWin, "", body, color, color, 0); }
void uiSetConnState(const String &s) { connState = s; dTop = true; }
void uiMarkAll() { dTop = dMsg = dInput = dFrame = true; }
void uiMarkTop() { dTop = true; }

// ------------------------------------------------------------ drawing
static uint16_t colorAt(const Line &L, int i) {
  if (i < L.tsLen) return C_DIM;
  if (i < L.tsLen + L.preLen) return L.preColor;
  return L.bodyColor;
}

static void drawText(const char *s, int x, int y, uint16_t fg, uint16_t bg) {
  tft.setTextColor(fg, bg);
  tft.drawString(s, x, y, 1);
}

static void drawRow(const Line *L, const Seg &s, int y) {
  int x = 0;
  if (s.cont) {
    int ind = indentFor(*L);
    if (ind) tft.fillRect(0, y, ind * CW, 8, C_BG);
    x = ind * CW;
  }
  char buf[COLS + 2];
  int i = s.s;
  while (i < s.e) {
    uint16_t col = colorAt(*L, i);
    int j = i;
    while (j < s.e && colorAt(*L, j) == col && j - i < COLS) j++;
    memcpy(buf, L->text + i, j - i);
    buf[j - i] = 0;
    drawText(buf, x, y, col, C_BG);
    x += (j - i) * CW;
    i = j;
  }
  if (x < SW) tft.fillRect(x, y, SW - x, 8, C_BG);
  tft.fillRect(0, y + 8, SW, LH - 8, C_BG);
}

static void drawMsgs() {
  Window *W = windows[curWin];
  struct RowRef {
    const Line *L;
    Seg s;
  };
  static RowRef rows[MSG_ROWS];
  int filled = 0;
  int skip = W->scroll;
  int mark = unreadIndex(W);
  Seg segs[MAX_SEGS];
  for (int i = (int)W->lines.size() - 1; i >= 0 && filled < MSG_ROWS; --i) {
    const Line &L = W->lines[i];
    if (skip >= L.rows) {
      skip -= L.rows;   // whole line is below the view
    } else {
      int n = wrapLine(L, segs, MAX_SEGS);
      for (int j = n - 1; j >= 0 && filled < MSG_ROWS; --j) {
        if (skip > 0) { skip--; continue; }
        rows[filled++] = {&L, segs[j]};
      }
    }
    if (i == mark && filled < MSG_ROWS) {   // "new messages" row above the first unread line
      if (skip > 0) skip--;
      else rows[filled++] = {nullptr, {0, 0, false}};
    }
  }
  for (int r = 0; r < MSG_ROWS; r++) {
    int y = MSG_Y + (MSG_ROWS - 1 - r) * LH;
    if (r < filled && rows[r].L) {
      drawRow(rows[r].L, rows[r].s, y);
    } else if (r < filled) {
      tft.fillRect(0, y, SW, LH, C_BG);
      tft.drawFastHLine(0, y + 4, SW, C_NOTICE);
      drawText(" new messages ", SW / 2 - 7 * CW, y, C_NOTICE, C_BG);
    } else {
      tft.fillRect(0, y, SW, LH, C_BG);
    }
  }
}

static void drawTop() {
  Window *W = windows[curWin];
  // right side pieces
  struct Part {
    String t;
    int c;
  };
  std::vector<Part> parts;
  for (size_t i = 0; i < windows.size(); i++) {
    if ((int)i == curWin || windows[i]->activity < 2) continue;
    parts.push_back({String(i + 1), windows[i]->activity >= 3 ? C_HILITE : C_TEXT});
  }
  if (W->scroll > 0) parts.push_back({"SCRL", C_NOTICE});
  int bat = hwBatteryPercent();
  if (bat >= 0) {
    bool chg = hwBatteryCharging();
    parts.push_back({String(bat) + (chg ? "%+" : "%"), (bat <= 15 && !chg) ? C_ERROR : C_DIM});
  }
  String ts = timestamp();
  ts.trim();
  if (ts.length()) parts.push_back({ts, C_DIM});
  parts.push_back({connState, connState == "online" ? 0x07E0 : C_ERROR});

  int rightLen = 0;
  for (auto &p : parts) rightLen += p.t.length() + 1;
  int leftCols = COLS - rightLen;
  if (leftCols < 8) leftCols = 8;

  String left = "[" + String(curWin + 1) + "] " + W->name;
  String topic = W->type == WIN_CHANNEL ? cleanText(W->topic) : "";
  String full = left + (topic.length() ? " " + topic : "");
  if ((int)full.length() > leftCols) full = full.substring(0, leftCols);
  while ((int)full.length() < leftCols) full += ' ';

  tft.fillRect(0, 0, SW, 2, C_BAR);
  tft.fillRect(0, 10, SW, 2, C_BAR);
  String l1 = full.substring(0, min((int)left.length(), leftCols));
  String l2 = full.substring(l1.length());
  drawText(l1.c_str(), 0, 2, C_SELF, C_BAR);
  drawText(l2.c_str(), l1.length() * CW, 2, C_DIM, C_BAR);
  int x = leftCols * CW;
  for (auto &p : parts) {
    String t = " " + p.t;
    drawText(t.c_str(), x, 2, p.c, C_BAR);
    x += t.length() * CW;
  }
  if (x < SW) tft.fillRect(x, 2, SW - x, 8, C_BAR);

  uint8_t need = cfg.alertLevel == 0 ? 3 : cfg.alertLevel == 1 ? 2 : 255;
  bool alert = false;
  for (auto *w : windows) if (w->activity >= need) alert = true;
  hwSetLed(false, false, alert);
}

static void drawInput() {
  uint8_t m = hwModifiers();
  const char *pfx = (m & 2) ? "F>" : (m & 4) ? "A>" : (m & 1) ? "S>" : "> ";
  int vis = INPUT_ROWS * COLS - 3;
  if (cursorPos < inView) inView = cursorPos;
  if (cursorPos >= inView + vis) inView = cursorPos - vis + 1;
  String shown = String(pfx) + input.substring(inView, inView + vis);
  while ((int)shown.length() < INPUT_ROWS * COLS) shown += ' ';
  for (int r = 0; r < INPUT_ROWS; r++) {
    String row = shown.substring(r * COLS, (r + 1) * COLS);
    int y = INPUT_Y + r * LH;
    drawText(row.c_str(), 0, y, r == 0 ? C_TEXT : C_TEXT, C_BG);
    if (r == 0) drawText(pfx, 0, y, m ? C_HILITE : C_SELF, C_BG);
    tft.fillRect(0, y + 8, SW, LH - 8, C_BG);
  }
  int pos = 2 + (cursorPos - inView);
  int row = pos / COLS, col = pos % COLS;
  char ch[2] = {cursorPos < (int)input.length() ? input[cursorPos] : ' ', 0};
  drawText(ch, col * CW, INPUT_Y + row * LH, C_BG, C_TEXT);
}

void uiRender(bool force) {
  uint32_t now = millis();
  if (!force && now - lastRender < 25) return;
  lastRender = now;
  if (now - lastTopRefresh > 20000) { lastTopRefresh = now; dTop = true; }
  uint8_t m = hwModifiers();
  if (m != lastMods) { lastMods = m; dInput = true; }
  if (dFrame) {
    tft.fillScreen(C_BG);
    tft.drawFastHLine(0, INPUT_Y - 2, SW, C_BAR);
    dFrame = false;
    dTop = dMsg = dInput = true;
  }
  if (dTop) { drawTop(); dTop = false; }
  if (dMsg) { drawMsgs(); dMsg = false; }
  if (dInput) { drawInput(); dInput = false; }
}

void uiBegin() {
  tft.init();
  tft.setRotation(3);
  tft.fillScreen(C_BG);
  tft.setTextDatum(TL_DATUM);
  tft.setTextWrap(false);
  hwBacklight(cfg.brightness);
  if (windows.empty()) winOpen("status", WIN_STATUS, true);
}

void uiSplash(const String &l1, const String &l2) {
  tft.fillScreen(C_BG);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_SELF, C_BG);
  tft.setTextSize(2);
  tft.drawString(l1, SW / 2, SH / 2 - 12, 1);
  tft.setTextSize(1);
  tft.setTextColor(C_DIM, C_BG);
  tft.drawString(l2, SW / 2, SH / 2 + 10, 1);
  tft.setTextDatum(TL_DATUM);
  dFrame = true;
}

// ------------------------------------------------------------ input handling
static void scrollBy(int rows) {
  Window *W = windows[curWin];
  int maxScroll = totalRows(W) - MSG_ROWS;
  if (maxScroll < 0) maxScroll = 0;
  W->scroll += rows;
  if (W->scroll > maxScroll) W->scroll = maxScroll;
  if (W->scroll < 0) W->scroll = 0;
  dMsg = dTop = true;
}

static void doTabComplete() {
  int ws = cursorPos;
  if (tabIndex < 0) {
    while (ws > 0 && input[ws - 1] != ' ') ws--;
    tabStart = ws;
    tabBase = input.substring(ws, cursorPos);
    if (!tabBase.length()) return;
  }
  Window *W = windows[curWin];
  std::vector<String> cands;
  String base = tabBase;
  base.toLowerCase();
  auto consider = [&](const String &n) {
    String l = n;
    l.toLowerCase();
    if (l.startsWith(base)) cands.push_back(n);
  };
  if (W->type == WIN_CHANNEL) for (auto &n : W->nicks) consider(n);
  if (W->type == WIN_QUERY) consider(W->name);
  if (isChannelName(tabBase)) for (auto *w : windows) if (w->type == WIN_CHANNEL) consider(w->name);
  if (cands.empty()) return;
  tabIndex = (tabIndex + 1) % cands.size();
  String rep = cands[tabIndex] + ((tabStart == 0 && !isChannelName(tabBase)) ? ": " : " ");
  input = input.substring(0, tabStart) + rep + input.substring(cursorPos);
  cursorPos = tabStart + rep.length();
  dInput = true;
}

void uiHandleKey(int k) {
  if (k != K_TAB) tabIndex = -1;
  if (k >= 32 && k < 127) {
    if (input.length() < 450) {
      input = input.substring(0, cursorPos) + (char)k + input.substring(cursorPos);
      cursorPos++;
    }
    dInput = true;
    return;
  }
  Window *W = windows[curWin];
  switch (k) {
    case K_BKSP:
      if (cursorPos > 0) {
        input.remove(cursorPos - 1, 1);
        cursorPos--;
      }
      break;
    case K_DEL_FWD:
      if (cursorPos < (int)input.length()) input.remove(cursorPos, 1);
      break;
    case K_LEFT: if (cursorPos > 0) cursorPos--; break;
    case K_RIGHT: if (cursorPos < (int)input.length()) cursorPos++; break;
    case K_HOME: cursorPos = 0; break;
    case K_END: cursorPos = input.length(); break;
    case K_CLEARLINE: input = ""; cursorPos = 0; break;
    case K_ENTER:
      if (input.length()) {
        submittedLine = input;
        submitted = true;
        if (history.empty() || history.back() != input) history.push_back(input);
        if (history.size() > 30) history.erase(history.begin());
        input = "";
        cursorPos = 0;
        histPos = -1;
        if (W->scroll) { W->scroll = 0; dMsg = dTop = true; }
      }
      break;
    case K_HIST_UP:
      if (history.empty()) break;
      if (histPos < 0) { histSaved = input; histPos = history.size(); }
      if (histPos > 0) histPos--;
      input = history[histPos];
      cursorPos = input.length();
      break;
    case K_HIST_DN:
      if (histPos < 0) break;
      histPos++;
      if (histPos >= (int)history.size()) { input = histSaved; histPos = -1; }
      else input = history[histPos];
      cursorPos = input.length();
      break;
    case K_TAB: doTabComplete(); break;
    case K_ESC:
      if (W->scroll) { W->scroll = 0; dMsg = dTop = true; }
      break;
    case K_SCROLL_UP: scrollBy(3); break;
    case K_SCROLL_DN: scrollBy(-3); break;
    case K_PGUP: scrollBy(MSG_ROWS - 2); break;
    case K_PGDN: scrollBy(-(MSG_ROWS - 2)); break;
    case K_PREVWIN: winSwitch((curWin + windows.size() - 1) % windows.size()); break;
    case K_NEXTWIN: winSwitch((curWin + 1) % windows.size()); break;
    case K_NEXTACT: {
      int best = -1;
      for (int lvl = 3; lvl >= 2 && best < 0; lvl--)
        for (size_t i = 1; i <= windows.size(); i++) {
          int w = (curWin + i) % windows.size();
          if (windows[w]->activity >= lvl) { best = w; break; }
        }
      if (best >= 0) winSwitch(best);
      break;
    }
    default:
      if (k >= K_WIN1 && k < K_WIN1 + 10) winSwitch(k - K_WIN1);
      break;
  }
  dInput = true;
}

void uiInsertText(const String &t) {
  String add = t;
  if (input.length() == 0 && windows[curWin]->type == WIN_CHANNEL) add += ": ";   // addressing someone
  else add += " ";
  input = input.substring(0, cursorPos) + add + input.substring(cursorPos);
  cursorPos += add.length();
  dInput = true;
}

bool uiTakeSubmitted(String &out) {
  if (!submitted) return false;
  submitted = false;
  out = submittedLine;
  return true;
}

// ------------------------------------------------------------ modal screens
static int drawWrapped(const String &text, int y, uint16_t color) {
  int start = 0;
  int n = text.length();
  while (start < n && y < SH - LH) {
    int nl = text.indexOf('\n', start);
    int lineEnd = nl < 0 ? n : nl;
    int end = lineEnd;
    if (end - start > COLS) {
      end = start + COLS;
      int brk = end;
      while (brk > start && text[brk] != ' ') brk--;
      if (brk > start) end = brk;
    }
    drawText(text.substring(start, end).c_str(), 0, y, color, C_BG);
    y += LH;
    start = end;
    if (start == lineEnd && nl >= 0) start++;
    else while (start < n && text[start] == ' ') start++;
  }
  return y;
}

// Modal screens: a tall title bar with a big Back button, and a footer button row.
// Touch zones are generous because a fingertip on a 2" screen lands a few pixels off.
static const int HDR_H = 20;               // title bar height
static const int TAP_HEADER = HDR_H + 4;   // any tap above this = Back
static const int TAP_FOOTER = SH - 16;     // taps below this hit the footer buttons
static const int LIST_TOP = TAP_HEADER;    // first list row
static const int ROW_H = 12;
static const int FOOT_Y = SH - 12;         // footer text baseline

static void drawButton(const char *label, int cx) {
  int w = strlen(label) * CW + 12;
  tft.fillRoundRect(cx - w / 2, FOOT_Y - 3, w, 14, 3, C_BAR);
  drawText(label, cx - (int)strlen(label) * CW / 2, FOOT_Y, C_HILITE, C_BAR);
}

static void modalHeader(const String &title) {
  tft.fillScreen(C_BG);
  tft.fillRect(0, 0, SW, HDR_H, C_BAR);
  String t = title.length() > COLS - 10 ? title.substring(0, COLS - 10) : title;
  drawText(t.c_str(), 3, 6, C_SELF, C_BAR);
  tft.fillRoundRect(SW - 58, 2, 56, HDR_H - 4, 3, C_DIM);
  drawText("< Back", SW - 48, 6, C_BG, C_DIM);
  hwTouchFlush();
}

bool uiPrompt(const String &title, const String &help, String &value, bool mask) {
  String v = value;
  int cur = v.length();
  bool dirty = true;
  uint8_t mods = 255;
  modalHeader(title);
  int y = drawWrapped(help, HDR_H + 6, C_DIM);
  const int FY = max(y + 8, 150);
  drawButton("OK", SW / 6);
  drawText("Enter=OK LAG=cancel", SW / 2 - 19 * CW / 2, FOOT_Y, C_DIM, C_BG);
  drawButton("Cancel", SW * 5 / 6);
  const int vis = COLS - 3;
  int view = 0;
  while (true) {
    hwPoll();
    int tx, ty;
    if (hwTouchTap(tx, ty)) {
      if (ty < TAP_HEADER || (ty >= TAP_FOOTER && tx > SW * 2 / 3)) { uiMarkAll(); return false; }
      if (ty >= TAP_FOOTER && tx < SW / 3) { value = v; uiMarkAll(); return true; }
    }
    int k;
    while ((k = hwGetKey())) {
      if (k >= 32 && k < 127) {
        if (v.length() < 200) { v = v.substring(0, cur) + (char)k + v.substring(cur); cur++; }
      } else if (k == K_BKSP) {
        if (cur > 0) { v.remove(cur - 1, 1); cur--; }
      } else if (k == K_DEL_FWD) {
        if (cur < (int)v.length()) v.remove(cur, 1);
      } else if (k == K_LEFT) {
        if (cur > 0) cur--;
      } else if (k == K_RIGHT) {
        if (cur < (int)v.length()) cur++;
      } else if (k == K_HOME) {
        cur = 0;
      } else if (k == K_END) {
        cur = v.length();
      } else if (k == K_CLEARLINE) {
        v = ""; cur = 0;
      } else if (k == K_ENTER) {
        value = v;
        uiMarkAll();
        return true;
      } else if (k == K_ESC || k == K_PREVWIN) {   // LAG key or D-pad left
        uiMarkAll();
        return false;
      }
      dirty = true;
    }
    if (hwModifiers() != mods) { mods = hwModifiers(); dirty = true; }
    if (dirty) {
      dirty = false;
      if (cur < view) view = cur;
      if (cur >= view + vis) view = cur - vis + 1;
      String shown;
      for (int i = view; i < (int)v.length() && i < view + vis; i++)
        shown += (mask && i != cur - 1) ? '*' : v[i];
      String line = String((mods & 2) ? "F>" : (mods & 4) ? "A>" : (mods & 1) ? "S>" : "> ") + shown;
      while ((int)line.length() < COLS) line += ' ';
      tft.drawRect(0, FY - 3, SW, LH + 5, C_BAR);
      drawText(line.c_str(), 2, FY, C_TEXT, C_BG);
      int cx = 2 + (2 + cur - view) * CW;
      char ch[2] = {cur < (int)v.length() ? (mask ? '*' : v[cur]) : ' ', 0};
      drawText(ch, cx, FY, C_BG, C_TEXT);
    }
    delay(5);
  }
}

int uiPickList(const String &title, const std::vector<String> &items, int start) {
  if (items.empty()) return -1;
  int sel = start, top = 0;
  if (sel < 0 || sel >= (int)items.size()) sel = 0;
  const int rowsVis = (TAP_FOOTER - LIST_TOP) / ROW_H;
  const bool paged = (int)items.size() > rowsVis;
  bool dirty = true;
  modalHeader(title);
  if (paged) {
    drawButton("Page up", SW / 6);
    drawButton("Back", SW / 2);
    drawButton("Page down", SW * 5 / 6);
  } else {
    drawText("Tap an item", 3, FOOT_Y, C_DIM, C_BG);
    drawButton("Back", SW / 2);
  }
  while (true) {
    hwPoll();
    int tx, ty;
    if (hwTouchTap(tx, ty)) {
      if (ty < TAP_HEADER) { uiMarkAll(); return -1; }
      if (ty >= TAP_FOOTER) {
        bool back = !paged || (tx >= SW / 3 && tx <= SW * 2 / 3);
        if (back) { uiMarkAll(); return -1; }
        sel += tx < SW / 3 ? -rowsVis : rowsVis;
        dirty = true;
      } else {
        int r = (ty - LIST_TOP) / ROW_H;
        int i = top + r;
        if (r >= 0 && r < rowsVis && i < (int)items.size()) { uiMarkAll(); return i; }
      }
      if (sel < 0) sel = 0;
      if (sel >= (int)items.size()) sel = items.size() - 1;
    }
    int k;
    while ((k = hwGetKey())) {
      if (k == K_SCROLL_UP || k == K_HIST_UP) sel--;
      else if (k == K_SCROLL_DN || k == K_HIST_DN) sel++;
      else if (k == K_PREVWIN) { uiMarkAll(); return -1; }   // D-pad left = back
      else if (k == K_NEXTWIN) { uiMarkAll(); return sel; }  // D-pad right = open
      else if (k == K_PGUP) sel -= rowsVis;
      else if (k == K_PGDN) sel += rowsVis;
      else if (k == K_ENTER) { uiMarkAll(); return sel; }
      else if (k == K_ESC) { uiMarkAll(); return -1; }
      if (sel < 0) sel = 0;
      if (sel >= (int)items.size()) sel = items.size() - 1;
      dirty = true;
    }
    if (dirty) {
      dirty = false;
      if (sel < top) top = sel;
      if (sel >= top + rowsVis) top = sel - rowsVis + 1;
      for (int r = 0; r < rowsVis; r++) {
        int i = top + r;
        int y = LIST_TOP + r * ROW_H + 2;
        String t = i < (int)items.size() ? items[i] : "";
        if ((int)t.length() > COLS - 1) t = t.substring(0, COLS - 1);
        while ((int)t.length() < COLS - 1) t += ' ';
        bool on = i == sel;
        tft.fillRect(0, y - 2, SW, ROW_H, on ? C_BAR : C_BG);
        drawText(t.c_str(), 3, y, on ? C_HILITE : C_TEXT, on ? C_BAR : C_BG);
      }
    }
    delay(5);
  }
}

// ------------------------------------------------------------ touch calibration
// Three taps on crosses; works out axis swap / direction / scale from raw values,
// so it is correct whatever way the touch panel is wired relative to the display.
bool uiTouchCalibrate() {
  if (!hwTouchPresent()) return false;
  const int px[3] = {20, 300, 20}, py[3] = {20, 20, 220};
  int rx[3], ry[3];
  for (int i = 0; i < 3; i++) {
    tft.fillScreen(C_BG);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(C_SELF, C_BG);
    tft.setTextSize(2);
    tft.drawString("Touchscreen setup (" + String(i + 1) + "/3)", SW / 2, SH / 2 - 20, 1);
    tft.setTextSize(1);
    tft.setTextColor(C_TEXT, C_BG);
    tft.drawString("Tap the centre of the yellow cross", SW / 2, SH / 2 + 2, 1);
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString("Press SELECT or LAG to skip", SW / 2, SH / 2 + 18, 1);
    tft.setTextDatum(TL_DATUM);
    tft.drawFastHLine(px[i] - 12, py[i], 25, C_HILITE);
    tft.drawFastVLine(px[i], py[i] - 12, 25, C_HILITE);
    tft.drawCircle(px[i], py[i], 5, C_HILITE);
    delay(250);
    hwPoll();
    hwTouchFlush();
    while (hwGetKey()) {}
    while (true) {
      hwPoll();
      int k = hwGetKey();
      if (k == K_ESC || k == K_ENTER) { uiMarkAll(); return false; }
      if (hwTouchRawTap(rx[i], ry[i])) break;
      delay(5);
    }
    DLOG("[CAL] point %d raw %d,%d\n", i, rx[i], ry[i]);
  }
  bool sw = abs(ry[1] - ry[0]) > abs(rx[1] - rx[0]);
  auto A = [&](int i) { return sw ? ry[i] : rx[i]; };
  auto B = [&](int i) { return sw ? rx[i] : ry[i]; };
  float kx = (A(1) - A(0)) / 280.0f;
  float ky = (B(2) - B(0)) / 200.0f;
  if (fabsf(kx) < 0.2f || fabsf(ky) < 0.2f) {
    uiSplash("Calibration failed", "the taps were too close together - try again from the menu");
    delay(2000);
    uiMarkAll();
    return false;
  }
  cfg.tSwap = sw;
  cfg.tx0 = lroundf(A(0) - 20 * kx);
  cfg.tx1 = lroundf(A(0) + 299 * kx);
  cfg.ty0 = lroundf(B(0) - 20 * ky);
  cfg.ty1 = lroundf(B(0) + 219 * ky);
  cfg.tCal = true;
  cfgSave();
  uiSplash("Touchscreen calibrated", "");
  delay(700);
  uiMarkAll();
  return true;
}

// ------------------------------------------------------------ text viewer (saved logs)
// Shows a text buffer word-wrapped, starting at the end (newest lines).
void uiTextViewer(const String &title, const char *buf, size_t len) {
  std::vector<uint32_t> rows;   // packed: start offset << 8 | length
  size_t i = 0;
  while (i < len) {
    size_t e = i;
    while (e < len && buf[e] != '\n' && e - i < (size_t)COLS) e++;
    if (e - i == (size_t)COLS && e < len && buf[e] != '\n') {   // wrap at a space
      size_t b = e;
      while (b > i && buf[b] != ' ') b--;
      if (b > i + COLS / 3) e = b;
    }
    rows.push_back(((uint32_t)i << 8) | (uint32_t)(e - i));
    i = e;
    if (i < len && (buf[i] == '\n' || buf[i] == ' ')) i++;
  }
  const int vis = (TAP_FOOTER - LIST_TOP) / LH;
  const int maxTop = (int)rows.size() > vis ? (int)rows.size() - vis : 0;
  int top = maxTop;
  bool dirty = true;
  modalHeader(title);
  drawButton("Older", SW / 6);
  drawButton("Back", SW / 2);
  drawButton("Newer", SW * 5 / 6);
  while (true) {
    hwPoll();
    int tx, ty, k;
    int move = 0;
    if (hwTouchTap(tx, ty)) {
      if (ty < TAP_HEADER) break;
      if (ty >= TAP_FOOTER) {
        if (tx >= SW / 3 && tx <= SW * 2 / 3) break;
        move = tx < SW / 3 ? -(vis - 1) : vis - 1;
      } else {
        move = ty < (LIST_TOP + TAP_FOOTER) / 2 ? -(vis - 1) : vis - 1;   // top half older, bottom newer
      }
    }
    while ((k = hwGetKey())) {
      if (k == K_ESC || k == K_PREVWIN || k == K_ENTER) { uiMarkAll(); return; }
      if (k == K_SCROLL_UP || k == K_HIST_UP) move -= 3;
      else if (k == K_SCROLL_DN || k == K_HIST_DN) move += 3;
      else if (k == K_PGUP) move -= vis - 1;
      else if (k == K_PGDN) move += vis - 1;
    }
    if (move) {
      top += move;
      if (top < 0) top = 0;
      if (top > maxTop) top = maxTop;
      dirty = true;
    }
    if (dirty) {
      dirty = false;
      char line[COLS + 1];
      for (int r = 0; r < vis; r++) {
        int idx = top + r;
        int y = LIST_TOP + r * LH;
        int n = 0;
        if (idx < (int)rows.size()) {
          uint32_t start = rows[idx] >> 8;
          n = rows[idx] & 0xFF;
          memcpy(line, buf + start, n);
        }
        while (n < COLS) line[n++] = ' ';
        line[COLS] = 0;
        drawText(line, 0, y, C_TEXT, C_BG);
      }
    }
    delay(5);
  }
  uiMarkAll();
}
