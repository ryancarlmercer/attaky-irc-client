// DeckIRC - IRC client for the Attaky Cyber Deck.
// Built as a normal ESP32-S3 Arduino app so the Attaky (bmorcelli) Launcher
// can install and boot it from the SD card.
#include "app.h"
#include <WiFi.h>

// ------------------------------------------------------------ screen dimming
const DimMode DIM_MODES[] = {
  {"never", 0, 0},
  {"dim 30 s, off 2 min", 30, 120},
  {"dim 1 min, off 5 min", 60, 300},
  {"dim 2 min, off 10 min", 120, 600},
  {"dim 5 min, never off", 300, 0},
};
const int DIM_MODE_COUNT = sizeof(DIM_MODES) / sizeof(DIM_MODES[0]);

static uint8_t powerState = 0;     // 0 on, 1 dimmed, 2 off
static uint32_t lastWake = 0;      // last highlight / PM (wakes the screen like a key)

static void setPower(uint8_t st) {
  if (st == powerState) return;
  powerState = st;
  int dimLevel = cfg.brightness / 6;
  hwBacklight(st == 2 ? 0 : st == 1 ? (dimLevel < 8 ? 8 : dimLevel) : cfg.brightness);
}

void powerWake() {
  lastWake = millis();
  setPower(0);
}

static bool lowBattery = false;   // <= 15% and not charging: dim twice as soon

static void powerTick() {
  const DimMode &m = DIM_MODES[cfg.dimMode];
  uint32_t last = hwLastInput();
  if ((int32_t)(lastWake - last) > 0) last = lastWake;
  uint32_t idle = (millis() - last) / 1000;
  if (lowBattery) idle *= 2;
  uint8_t want = 0;
  if (m.offSecs && idle >= m.offSecs) want = 2;
  else if (m.dimSecs && idle >= m.dimSecs) want = 1;
  setPower(want);
}

// ------------------------------------------------------------ alerts
void alertEvent(uint8_t activity) {
  uint8_t need = cfg.alertLevel == 0 ? 3 : cfg.alertLevel == 1 ? 2 : 255;
  if (activity < need) return;
  powerWake();
  static uint32_t lastBeep = 0;
  uint32_t gap = activity >= 3 ? 3000 : 15000;   // ordinary messages beep at most every 15 s
  if (cfg.alertSound && (lastBeep == 0 || millis() - lastBeep > gap)) {
    lastBeep = millis();
    hwBeep(cfg.alertSound);
  }
}

// ------------------------------------------------------------ battery warnings
static void batteryTick() {
  static uint32_t lastCheck = 0;
  static uint8_t warned = 0;   // 15 or 5 once warned at that level
  if (millis() - lastCheck < 30000 && lastCheck) return;
  lastCheck = millis();
  int pct = hwBatteryPercent();
  if (pct < 0) return;
  bool chg = hwBatteryCharging();
  lowBattery = pct <= 15 && !chg;
  if (chg || pct > 20) { warned = 0; return; }
  uint8_t level = pct <= 5 ? 5 : pct <= 15 ? 15 : 0;
  if (!level || (warned && warned <= level)) return;
  warned = level;
  String msg = "Battery at " + String(pct) + "%" +
               (level == 5 ? " - plug in soon, the deck will switch off." : " - the screen now dims sooner.");
  statusMsg(msg, C_ERROR);
  if (curWin != 0) curMsg(msg, C_ERROR);
  powerWake();
  hwBeep(cfg.alertSound ? cfg.alertSound : 1);
}

void setup() {
#ifdef DECKIRC_DEBUG
  Serial.begin(115200);
  delay(50);
  Serial.println("\nDeckIRC " DECKIRC_VERSION);
#endif

  hwBegin();
  cfgLoad();
  uiBegin();
  uiSplash("DeckIRC " DECKIRC_VERSION, "IRC for the Attaky Cyber Deck");
  delay(600);

  String sdMsg;
  bool imported = cfgImportSD(sdMsg);
  hwBacklight(cfg.brightness);
  setenv("TZ", cfg.tz.c_str(), 1);
  tzset();

  if (!hwKeyboardPresent()) {
    statusMsg("Keyboard module not detected (I2C 0x5A/0x5B). Typing will not work.", C_ERROR);
  }
  // First run: line up the touchscreen with the display (3 taps, can be skipped).
  if (hwTouchPresent() && !cfg.tCal) uiTouchCalibrate();

  while (!cfgComplete()) {
    if (runSetupWizard()) break;
    uiSplash("Setup is required", "press Enter to start again");
    int k = 0;
    while (k != K_ENTER) { hwPoll(); k = hwGetKey(); delay(5); }
  }

  uiMarkAll();
  statusMsg("DeckIRC " DECKIRC_VERSION " - type /help for commands", C_EVENT);
  if (imported) statusMsg(sdMsg, C_EVENT);
  statusMsg("Tap the screen (or Fn+MIC) for the menu. Tap the top bar for windows, the input "
            "line for quick replies.", C_NOTICE);
  ircBegin();
}

void loop() {
  hwPoll();
  bool wasOff = powerState == 2;
  powerTick();
  int k, tx, ty;
  if (wasOff && powerState != 2) {
    // the key or tap that woke the screen only wakes it; it isn't typed
    while (hwGetKey()) {}
    hwTouchFlush();
  }
  while ((k = hwGetKey())) {
    if (k == K_MENU) menuRun();
    else uiHandleKey(k);
  }
  if (hwTouchTap(tx, ty)) {
    if (ty < 16) windowPicker();          // top bar: switch window / people
    else if (ty >= 214) quickReplies();   // input line: saved messages
    else menuRun();
  }
  batteryTick();
  if (ircListDone()) showListResults();
  logFlush(false);

  String line;
  if (uiTakeSubmitted(line)) ircHandleInput(line);

  ircLoop();
  uiRender();
  delay(2);
}
