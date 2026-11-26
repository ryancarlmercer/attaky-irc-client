// DeckIRC - shared declarations
#pragma once
#include <Arduino.h>
#include <vector>
#include <deque>

#define DECKIRC_VERSION "1.1.0"

// Serial logging is compiled out unless built with -DDECKIRC_DEBUG
#ifdef DECKIRC_DEBUG
#define DLOG(...) Serial.printf(__VA_ARGS__)
#else
#define DLOG(...) do {} while (0)
#endif

// ---------------------------------------------------------------- keys
// Printable ASCII (32..126) is passed through as-is. Specials:
enum : int {
  K_ENTER = 0x100, K_BKSP, K_DEL_FWD, K_TAB, K_ESC,
  K_LEFT, K_RIGHT, K_HOME, K_END,          // input cursor
  K_HIST_UP, K_HIST_DN,                    // input history
  K_SCROLL_UP, K_SCROLL_DN, K_PGUP, K_PGDN,// scrollback
  K_PREVWIN, K_NEXTWIN, K_NEXTACT,         // windows
  K_CLEARLINE, K_MENU,
  K_WIN1 = 0x140                           // K_WIN1 + n  (n = 0..9)
};

// ---------------------------------------------------------------- hw.cpp
void hwBegin();
void hwPoll();                 // call often; scans keyboard + buttons
int  hwGetKey();               // 0 if none
uint8_t hwModifiers();         // bit0 shift, bit1 fn, bit2 alt (held or one-shot)
bool hwKeyboardPresent();
void hwSetLed(bool r, bool g, bool b);
int  hwBatteryPercent();       // -1 if no fuel gauge (cached 30 s)
bool hwBatteryCharging();      // true while the charge rate is positive
void hwBeep(uint8_t volume);   // short two-tone alert on the Media I/O speaker (1 quiet, 2 loud)
void hwBacklight(uint8_t level);
String hwExitToLauncher();     // reboots into the Launcher; returns an error text if it can't
String hwAppPartitions();      // app partition list (for diagnostics)
// touchscreen (FT6636 @0x38). A "tap" is a new finger-down event.
bool hwTouchPresent();
bool hwTouchRawTap(int &rx, int &ry);  // raw controller coordinates
bool hwTouchTap(int &x, int &y);       // mapped to screen (320x240) via calibration
void hwTouchFlush();
uint32_t hwLastInput();        // millis() of the last key, button press or tap

// ---------------------------------------------------------------- config.cpp
struct Settings {
  String ssid, wifiPass;
  String server = "irc.libera.chat";
  uint16_t port = 6697;
  bool tls = true;
  String nick = "deckuser";
  String user = "deck";
  String realname = "Attaky Cyber Deck";
  String serverPass;
  String nickservPass;
  String channels;             // comma separated autojoin list
  String tz = "UTC0";          // POSIX TZ string
  uint8_t brightness = 200;
  bool tlsVerify = true;       // check TLS certificates against the built-in CA bundle
  bool hideJoins = false;      // hide join / part / quit lines
  bool logSd = false;          // write channel and query logs to the SD card
  uint8_t dimMode = 2;         // index into DIM_MODES (screen dimming when idle)
  uint8_t alertLevel = 0;      // what wakes the screen / lights the LED / beeps:
                               // 0 highlights + PMs, 1 every message, 2 nothing
  uint8_t alertSound = 1;      // 0 off, 1 quiet, 2 loud
  String ignores;              // comma separated nicks, lower case
  // touch calibration: screen x from raw axis (tSwap ? y : x), linear tx0 -> 0, tx1 -> 319
  bool tCal = false;
  bool tSwap = true;
  int16_t tx0 = 319, tx1 = 0, ty0 = 0, ty1 = 239;
};
extern Settings cfg;
void cfgLoad();
void cfgSave();
bool cfgImportSD(String &msg);   // reads /irc.cfg from SD if present
bool cfgComplete();
bool cfgSet(const String &key, const String &val);
String cfgDump();
bool runSetupWizard();           // full-screen setup; false if cancelled
// network picker: 0 cancelled, 1 preset chosen (port/tls set), 2 custom host typed
int pickServerPreset(const String &title, String &server, uint16_t &port, bool &tls);
// saved server profiles (config.cpp)
struct Profile {
  String name, server;
  uint16_t port = 6667;
  bool tls = false;
  String nick, channels, serverPass, nickservPass;
};
std::vector<Profile> profLoad();
void profSave(const std::vector<Profile> &list);

// screen dimming: {dim after, off after} in seconds, 0 = never
struct DimMode { const char *label; uint16_t dimSecs, offSecs; };
extern const DimMode DIM_MODES[];
extern const int DIM_MODE_COUNT;
void powerWake();                // any activity: restore the backlight (main.cpp)
void alertEvent(uint8_t activity); // a message arrived: wake / beep per the alert settings

// ignore list and quick replies (config.cpp)
bool isIgnored(const String &nick);
bool setIgnored(const String &nick, bool on);   // returns true if the list changed
std::vector<String> ignoreList();
std::vector<String> quickLoad();
void quickSave(const std::vector<String> &list);

// menu.cpp
void menuRun();                  // touch / button settings menu
void windowPicker();             // window list (+ people in this channel)
void showListResults();          // channel browser results, after /list finishes
void quickReplies();             // pick a saved message to send (tap the input line)
void logBrowser();               // read saved logs on the SD card
void ignoreMenu();               // see / remove ignored people

// storage.cpp: SD card + logging
bool sdMount();                  // mounts once; true if a card is usable
void logLine(const String &win, const String &text);
void logFlush(bool force);

// ---------------------------------------------------------------- ui.cpp
enum WinType : uint8_t { WIN_STATUS = 0, WIN_CHANNEL = 1, WIN_QUERY = 2 };

struct Line {
  char *text;
  uint16_t len;
  uint8_t tsLen;
  uint8_t preLen;
  uint16_t preColor;
  uint16_t bodyColor;
  uint8_t rows;        // screen rows after word wrap (cached; the width never changes)
};

struct Window {
  uint32_t total = 0;      // lines ever added (for the unread marker)
  uint32_t readUpTo = 0;   // 'total' when you last left this window
  String name;
  WinType type;
  String topic;
  std::deque<Line> lines;
  std::vector<String> nicks;
  uint8_t activity = 0;    // 0 none, 1 events, 2 messages, 3 highlight/PM
  int scroll = 0;          // rows scrolled up from bottom
  bool joined = false;
};

extern std::vector<Window *> windows;
extern int curWin;

// colours (RGB565)
#define C_BG       0x0000
#define C_TEXT     0xE73C
#define C_DIM      0x7BEF
#define C_EVENT    0x5D1F
#define C_ERROR    0xF9A6
#define C_HILITE   0xFFE0
#define C_SELF     0x07FF
#define C_ACTION   0xF81F
#define C_NOTICE   0xFD20
#define C_BAR      0x18E3

void uiBegin();
void uiRender(bool force = false); // redraws dirty regions
void uiSplash(const String &l1, const String &l2);
void uiMarkAll();
void uiMarkTop();
int  winFind(const String &name);
int  winOpen(const String &name, WinType type, bool focus);
void winClose(int w);
void winSwitch(int w);
void winAdd(int w, const String &prefix, const String &body, uint16_t preColor,
            uint16_t bodyColor, uint8_t activity);
void winClear(int w);
void statusMsg(const String &body, uint16_t color = C_DIM);
void curMsg(const String &body, uint16_t color = C_DIM);
uint16_t nickColor(const String &nick);
void uiHandleKey(int k);         // routes to input line editing / scroll
bool uiTakeSubmitted(String &out);
void uiInsertText(const String &t);   // put text into the input line at the cursor
void uiSetConnState(const String &s);

// full-screen modal helpers (used by setup wizard)
bool uiPrompt(const String &title, const String &help, String &value, bool mask);
int  uiPickList(const String &title, const std::vector<String> &items, int start = 0);
bool uiTouchCalibrate();
void uiTextViewer(const String &title, const char *buf, size_t len);

// ---------------------------------------------------------------- irc.cpp
void ircBegin();
void ircLoop();
void ircHandleInput(const String &line);
const String &ircNick();
bool ircConnected();
void ircDisconnect(const String &reason, bool manual);
struct ChanInfo { String name; uint16_t users; String topic; };
void ircStartList(const String &filter);   // channel browser: async LIST
bool ircListDone();                         // true once when results are ready
std::vector<ChanInfo> &ircListResults();

// util
bool strIEq(const String &a, const String &b);
bool isChannelName(const String &s);
