// DeckIRC - hardware layer: I2C keyboard (2x AW9523), Core buttons, RGB LED,
// fuel gauge, backlight.
//
// Hardware facts from Attaky's public hardware catalog (Core_ESP32_1.0,
// Control_Keyboard_(Bottom)_1.0, Power_Standard-Cell_1.0) and
// shared/aw9523-driver-patterns.md.
#include "app.h"
#include <Wire.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <ESP_I2S.h>

static const int PIN_SDA = 2, PIN_SCL = 1, PIN_BL = 14;
static const int PIN_BOOT = 38;   // 9th onboard key (BOOT), direct GPIO, active-low
static const uint8_t AW_AGG = 0x58, AW_BTN = 0x59, AW_KBL = 0x5A, AW_KBR = 0x5B, FUEL = 0x36;
static const uint8_t TOUCH = 0x38;  // FT6636 capacitive touch

static bool kbL = false, kbR = false, btnOk = false, fuelOk = false, aggOk = false, touchOk = false;
static bool touchDown = false, tapPending = false, bootPrev = false;
static int tapRx = 0, tapRy = 0;
static uint32_t touchUpAt = 0;

// ------------------------------------------------------------ AW9523 helpers
static void awWrite(uint8_t a, uint8_t reg, uint8_t v) {
  Wire.beginTransmission(a);
  Wire.write(reg);
  Wire.write(v);
  Wire.endTransmission();
}

static uint8_t awRead(uint8_t a, uint8_t reg) {
  Wire.beginTransmission(a);
  Wire.write(reg);
  Wire.endTransmission();
  if (Wire.requestFrom((int)a, 1) != 1) return 0xFF;
  return Wire.read();
}

static bool probe(uint8_t a) {
  Wire.beginTransmission(a);
  return Wire.endTransmission() == 0;
}

// Canonical init: SW reset, GPIO mode, explicit direction, outputs, mask INTs.
// (POR defaults drive pins as outputs - never rely on them.)
static void awInit(uint8_t a, uint8_t dirP0, uint8_t dirP1, uint8_t outP0, uint8_t outP1) {
  awWrite(a, 0x7F, 0x00);
  delay(2);
  awWrite(a, 0x12, 0xFF);
  awWrite(a, 0x13, 0xFF);
  awWrite(a, 0x04, dirP0);
  awWrite(a, 0x05, dirP1);
  awWrite(a, 0x02, outP0);
  awWrite(a, 0x03, outP1);
  awWrite(a, 0x06, 0xFF);  // mask all interrupts: we poll
  awWrite(a, 0x07, 0xFF);
}

// ------------------------------------------------------------ keyboard map
enum : uint8_t {
  M_NONE = 0, M_SHIFT = 0x81, M_LAG, M_TAB, M_ALT, M_DEL, M_ENT, M_MIC, M_FN
};

// [row][col]; P10..P14 drive rows, P00..P04 read columns.
static const uint8_t KEYMAP[2][5][5] = {
  { // left half @0x5A
    {'1', '2', '3', '4', '5'},
    {'q', 'w', 'e', 'r', 't'},
    {'a', 's', 'd', 'f', 'g'},
    {M_SHIFT, 'z', 'x', 'c', 'v'},
    {M_LAG, M_TAB, M_ALT, ',', ' '},
  },
  { // right half @0x5B
    {'6', '7', '8', '9', '0'},
    {'y', 'u', 'i', 'o', 'p'},
    {'h', 'j', 'k', 'l', M_DEL},
    {'b', 'n', 'm', M_NONE, M_ENT},
    {M_NONE, '.', M_MIC, '#', M_FN},
  },
};

static char fnSymbol(uint8_t k) {
  switch (k) {
    case 'q': return '`';  case 'w': return '~';  case 'e': return '=';
    case 'r': return '+';  case 't': return '-';  case 'y': return '_';
    case 'u': return '[';  case 'i': return ']';  case 'o': return '{';
    case 'p': return '}';
    case 'a': return '\''; case 's': return '"';  case 'd': return '|';
    case 'f': return '\\'; case 'g': return '/';  case 'h': return '?';
    case 'j': return '<';  case 'k': return '>';  case 'l': return '@';
    case 'z': return '!';  case 'x': return '&';  case 'c': return '*';
    case 'v': return '%';  case 'b': return '$';  case 'n': return '(';
    case 'm': return ')';  case '#': return '/';  case '.': return '/';
    case ' ': return ' ';
  }
  return 0;
}

static char shiftSymbol(uint8_t k) {
  static const char *digits = ")!@#$%^&*(";
  if (k >= '0' && k <= '9') return digits[k - '0'];
  if (k >= 'a' && k <= 'z') return k - 32;
  switch (k) {
    case ',': return ';';
    case '.': return ':';
    case '#': return '/';
    case ' ': return ' ';
  }
  return 0;
}

static int translate(uint8_t k, bool sh, bool fn, bool alt) {
  switch (k) {
    case M_ENT: return K_ENTER;
    case M_DEL: return fn ? K_CLEARLINE : (alt ? K_DEL_FWD : K_BKSP);
    case M_TAB: return K_TAB;
    case M_LAG: return K_ESC;
    case M_MIC: return fn ? K_MENU : K_NEXTACT;
  }
  if (alt) {
    switch (k) {
      case 'j': return K_LEFT;
      case 'l': return K_RIGHT;
      case 'i': return K_HIST_UP;
      case 'k': return K_HIST_DN;
      case 'u': return K_HOME;
      case 'o': return K_END;
      case ',': return K_PREVWIN;
      case '.': return K_NEXTWIN;
    }
    if (k >= '1' && k <= '9') return K_WIN1 + (k - '1');
    if (k == '0') return K_WIN1 + 9;
    return 0;
  }
  if (fn) {
    if (k >= '1' && k <= '9') return K_WIN1 + (k - '1');
    if (k == '0') return K_WIN1 + 9;
    if (k == ',') return K_PGUP;
    return fnSymbol(k);   // Fn+. = '/'
  }
  if (sh) return shiftSymbol(k);
  return k;
}

// ------------------------------------------------------------ key state
static uint8_t matrix[2][5];           // pressed bits per row (1 = pressed)

struct Mod {
  bool held = false, used = false, oneShot = false;
};
static Mod modShift, modFn, modAlt;

static uint32_t lastInput = 0;     // millis() of the last key, button or tap
uint32_t hwLastInput() { return lastInput; }

static int keyQueue[32];
static uint8_t qHead = 0, qTail = 0;
static void pushKey(int k) {
  uint8_t n = (qHead + 1) & 31;
  if (n == qTail) return;
  lastInput = millis();
  keyQueue[qHead] = k;
  qHead = n;
}

static int repCode = 0;               // code currently auto-repeating
static int repId = -1;                // physical key id (half*25+row*5+col) or button id+100
static uint32_t repNext = 0;
static const uint32_t REP_DELAY = 450, REP_RATE = 60;

static uint8_t btnPrev = 0;            // pressed bits for core buttons
static uint32_t lastPoll = 0;

// Between scans all five rows are held low, so one column read tells us whether
// any key on this half is down. Only then do the full 5-row scan. Idle cost:
// 1 register read per half instead of 11 I2C transactions.
static const uint8_t ROWS_ALL_LOW = 0xE0;

static void scanHalf(uint8_t half, uint8_t addr) {
  bool anyHeld = false;
  for (uint8_t r = 0; r < 5; r++) anyHeld |= matrix[half][r] != 0;
  if (!anyHeld && ((~awRead(addr, 0x00)) & 0x1F) == 0) return;
  for (uint8_t row = 0; row < 5; row++) {
    awWrite(addr, 0x03, (uint8_t)~(1 << row));
    delayMicroseconds(50);
    uint8_t cols = awRead(addr, 0x00);
    matrix[half][row] = (~cols) & 0x1F;
  }
  awWrite(addr, 0x03, ROWS_ALL_LOW);
}

static Mod *modFor(uint8_t k) {
  if (k == M_SHIFT) return &modShift;
  if (k == M_FN) return &modFn;
  if (k == M_ALT) return &modAlt;
  return nullptr;
}

static void keyDown(int id, uint8_t k) {
  Mod *m = modFor(k);
  if (m) {
    m->held = true;
    m->used = false;
    return;
  }
  bool sh = modShift.held || modShift.oneShot;
  bool fn = modFn.held || modFn.oneShot;
  bool alt = modAlt.held || modAlt.oneShot;
  modShift.used = modShift.used || modShift.held;
  modFn.used = modFn.used || modFn.held;
  modAlt.used = modAlt.used || modAlt.held;
  modShift.oneShot = modFn.oneShot = modAlt.oneShot = false;
  int code = translate(k, sh, fn, alt);
  if (!code) return;
  pushKey(code);
  repCode = code;
  repId = id;
  repNext = millis() + REP_DELAY;
}

static void keyUp(int id, uint8_t k) {
  Mod *m = modFor(k);
  if (m) {
    m->held = false;
    if (!m->used) m->oneShot = !m->oneShot;   // tap = one-shot latch (tap again to cancel)
    return;
  }
  if (id == repId) { repId = -1; repCode = 0; }
}

// Core buttons on AW9523 @0x59 P0 (active-low):
// P00 DOWN, P01 LEFT, P02 SELECT, P03 RIGHT, P04 UP, P05 L1, P06 R2, P07 POWER
static int buttonCode(uint8_t bit) {
  switch (bit) {
    case 0: return K_SCROLL_DN;
    case 1: return K_PREVWIN;
    case 2: return K_ENTER;
    case 3: return K_NEXTWIN;
    case 4: return K_SCROLL_UP;
    case 5: return K_PGUP;
    case 6: return K_PGDN;
  }
  return 0;   // POWER is hardware-owned; never use it
}

// ------------------------------------------------------------ public
void hwBegin() {
  pinMode(PIN_BL, OUTPUT);
  digitalWrite(PIN_BL, LOW);
  Wire.end();
  delay(5);
  Wire.begin(PIN_SDA, PIN_SCL, 400000);

  aggOk = probe(AW_AGG);
  btnOk = probe(AW_BTN);
  kbL = probe(AW_KBL);
  kbR = probe(AW_KBR);
  fuelOk = probe(FUEL);

  // 0x58 is the interrupt aggregator: every pin must be an input or it
  // fights the open-drain INT lines feeding it.
  if (aggOk) awInit(AW_AGG, 0xFF, 0xFF, 0x00, 0x00);
  // 0x59: P0 buttons in, P10..P12 RGB LED out (HIGH = off), P13 touch reset out, rest in.
  if (btnOk) {
    awInit(AW_BTN, 0xFF, 0xF0, 0x00, 0x07);   // touch held in reset (P13 low)
    delay(10);
    awWrite(AW_BTN, 0x03, 0x0F);               // release touch reset
    delay(300);
  }
  touchOk = probe(TOUCH);
  pinMode(PIN_BOOT, INPUT_PULLUP);
  bootPrev = digitalRead(PIN_BOOT) == LOW;
  // keyboard halves: P0 columns in, P1 rows out (idle HIGH).
  if (kbL) awInit(AW_KBL, 0xFF, 0x00, 0x00, ROWS_ALL_LOW);
  if (kbR) awInit(AW_KBR, 0xFF, 0x00, 0x00, ROWS_ALL_LOW);

  memset(matrix, 0, sizeof(matrix));
  DLOG("[HW] agg=%d btn=%d kbL=%d kbR=%d fuel=%d touch=%d\n", aggOk, btnOk, kbL, kbR, fuelOk,
                touchOk);
}

bool hwKeyboardPresent() { return kbL || kbR; }

// ------------------------------------------------------------ touch
static bool touchRead(int &x, int &y) {
  Wire.beginTransmission(TOUCH);
  Wire.write(0x02);   // TD_STATUS, then P1_XH, P1_XL, P1_YH, P1_YL
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom((int)TOUCH, 5) != 5) return false;
  uint8_t b[5];
  for (int i = 0; i < 5; i++) b[i] = Wire.read();
  uint8_t n = b[0] & 0x0F;
  if (n == 0 || n > 2) return false;
  x = ((b[1] & 0x0F) << 8) | b[2];
  y = ((b[3] & 0x0F) << 8) | b[4];
  return true;
}

bool hwTouchPresent() { return touchOk; }

void hwTouchFlush() { tapPending = false; }

bool hwTouchRawTap(int &rx, int &ry) {
  if (!tapPending) return false;
  tapPending = false;
  rx = tapRx;
  ry = tapRy;
  return true;
}

static int mapAxis(int raw, int r0, int r1, int maxOut) {
  if (r1 == r0) return 0;
  long v = (long)(raw - r0) * maxOut / (r1 - r0);
  return v < 0 ? 0 : (v > maxOut ? maxOut : (int)v);
}

bool hwTouchTap(int &x, int &y) {
  int rx, ry;
  if (!hwTouchRawTap(rx, ry)) return false;
  int a = cfg.tSwap ? ry : rx;
  int b = cfg.tSwap ? rx : ry;
  x = mapAxis(a, cfg.tx0, cfg.tx1, 319);
  y = mapAxis(b, cfg.ty0, cfg.ty1, 239);
  DLOG("[TOUCH] raw %d,%d -> %d,%d\n", rx, ry, x, y);
  return true;
}

void hwPoll() {
  uint32_t now = millis();
  if (now - lastPoll < 12) return;
  lastPoll = now;

  for (uint8_t half = 0; half < 2; half++) {
    bool ok = half == 0 ? kbL : kbR;
    if (!ok) continue;
    uint8_t prev[5];
    memcpy(prev, matrix[half], 5);
    scanHalf(half, half == 0 ? AW_KBL : AW_KBR);
    for (uint8_t r = 0; r < 5; r++) {
      uint8_t changed = prev[r] ^ matrix[half][r];
      if (!changed) continue;
      for (uint8_t c = 0; c < 5; c++) {
        if (!(changed & (1 << c))) continue;
        uint8_t k = KEYMAP[half][r][c];
        if (k == M_NONE) continue;
        int id = half * 25 + r * 5 + c;
        if (matrix[half][r] & (1 << c)) keyDown(id, k);
        else keyUp(id, k);
      }
    }
  }

  if (btnOk) {
    uint8_t b = (~awRead(AW_BTN, 0x00)) & 0x7F;   // ignore POWER (bit 7)
    uint8_t changed = b ^ btnPrev;
    for (uint8_t i = 0; i < 7; i++) {
      if (!(changed & (1 << i))) continue;
      int id = 100 + i;
      if (b & (1 << i)) {
        int code = buttonCode(i);
        if (code) {
          pushKey(code);
          repCode = code;
          repId = id;
          repNext = now + REP_DELAY;
        }
      } else if (repId == id) {
        repId = -1;
        repCode = 0;
      }
    }
    btnPrev = b;
  }

  // BOOT key types '/'
  bool boot = digitalRead(PIN_BOOT) == LOW;
  if (boot && !bootPrev) pushKey('/');
  bootPrev = boot;

  static bool touchTurn = false;
  touchTurn = !touchTurn;
  if (touchOk && (touchTurn || touchDown)) {   // ~24 ms while idle is plenty for taps
    int x, y;
    bool d = touchRead(x, y);
    if (d && !touchDown && now - touchUpAt > 60) {   // new press (ignore release flicker)
      tapPending = true;
      lastInput = now;
      tapRx = x;
      tapRy = y;
    }
    if (!d && touchDown) touchUpAt = now;
    touchDown = d;
  }

  if (repId >= 0 && repCode && (int32_t)(now - repNext) >= 0) {
    // only repeat things where repeating makes sense
    if (repCode != K_ENTER && repCode != K_TAB && repCode != K_ESC && repCode < K_WIN1) {
      pushKey(repCode);
    }
    repNext = now + REP_RATE;
  }
}

int hwGetKey() {
  if (qHead == qTail) return 0;
  int k = keyQueue[qTail];
  qTail = (qTail + 1) & 31;
  return k;
}

uint8_t hwModifiers() {
  uint8_t m = 0;
  if (modShift.held || modShift.oneShot) m |= 1;
  if (modFn.held || modFn.oneShot) m |= 2;
  if (modAlt.held || modAlt.oneShot) m |= 4;
  return m;
}

void hwSetLed(bool r, bool g, bool b) {
  if (!btnOk) return;
  // common-anode, active-low on P10/P11/P12
  uint8_t v = 0xF8 | (r ? 0 : 1) | (g ? 0 : 2) | (b ? 0 : 4);
  awWrite(AW_BTN, 0x03, v);
}

static int batCached = -1;
static bool batCharging = false;

static bool fuelRead16(uint8_t reg, uint16_t &v) {
  Wire.beginTransmission(FUEL);
  Wire.write(reg);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom((int)FUEL, 2) != 2) return false;
  v = (uint16_t)Wire.read() << 8;
  v |= Wire.read();
  return true;
}

int hwBatteryPercent() {
  if (!fuelOk) return -1;
  static uint32_t at = 0;
  if (batCached >= 0 && millis() - at < 30000) return batCached;   // charge level changes slowly
  at = millis();
  uint16_t soc, crate;
  if (!fuelRead16(0x04, soc)) return -1;      // SOC: high byte = percent
  batCached = (soc >> 8) > 100 ? 100 : (soc >> 8);
  // CRATE (0x16): signed, 0.208 %/hour per LSB; positive = charging
  if (fuelRead16(0x16, crate)) batCharging = (int16_t)crate > 4;
  return batCached;
}

bool hwBatteryCharging() {
  hwBatteryPercent();
  return batCharging;
}

// ------------------------------------------------------------ speaker
// Media I/O: NS4168 I2S amplifier. BCLK IO17, data IO18, LRCLK IO21.
// The I2S channel is only running while a beep plays.
void hwBeep(uint8_t volume) {
  if (!volume) return;
  static I2SClass spk;
  static bool failed = false;
  if (failed) return;
  const int RATE = 16000;
  spk.setPins(17, 21, 18);
  if (!spk.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
    failed = true;   // no Media I/O module (or pins busy): stay silent from now on
    return;
  }
  const float amp = volume >= 2 ? 9000.0f : 2500.0f;
  struct Tone { float hz; int ms; };
  static const Tone tones[] = {{1320, 70}, {0, 25}, {1760, 90}, {0, 60}};   // last = silent tail
  int16_t buf[160];
  for (auto &t : tones) {
    int n = RATE * t.ms / 1000;
    float ph = 0, step = 2.0f * PI * t.hz / RATE;
    for (int done = 0; done < n;) {
      int c = min(n - done, 160);
      for (int i = 0; i < c; i++) {
        float env = 1.0f;                       // short fade in/out avoids clicks
        int k = done + i;
        if (k < 80) env = k / 80.0f;
        else if (n - k < 80) env = (n - k) / 80.0f;
        buf[i] = t.hz > 0 ? (int16_t)(sinf(ph) * amp * env) : 0;
        ph += step;
        if (ph > 2.0f * PI) ph -= 2.0f * PI;
      }
      spk.write((const uint8_t *)buf, c * sizeof(int16_t));
      done += c;
    }
  }
  delay(40);   // let the DMA play out the tail
  spk.end();
}

void hwBacklight(uint8_t level) {
  static bool attached = false;
  if (!attached) {
    ledcAttach(PIN_BL, 5000, 8);
    attached = true;
  }
  ledcWrite(PIN_BL, level);
}

String hwAppPartitions() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  String s;
  esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  while (it) {
    const esp_partition_t *p = esp_partition_get(it);
    char b[80];
    snprintf(b, sizeof(b), "%s%s sub=0x%02x @0x%06lx %luK", p == running ? "*" : "", p->label, p->subtype,
             (unsigned long)p->address, (unsigned long)(p->size / 1024));
    if (s.length()) s += "\n";
    s += b;
    it = esp_partition_next(it);
  }
  return s;
}

// Boot another app slot (the Launcher) next. Preference: factory, then the
// lowest-address OTA slot that isn't us. Returns only if nothing could be set.
String hwExitToLauncher() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *target = nullptr;
  esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  while (it) {
    const esp_partition_t *p = esp_partition_get(it);
    it = esp_partition_next(it);
    if (p == running || p->address == running->address) continue;
    bool isFactory = p->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY;
    bool isOta = p->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN && p->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MAX;
    if (!isFactory && !isOta) continue;
    esp_app_desc_t desc;
    if (esp_ota_get_partition_description(p, &desc) != ESP_OK) continue;   // empty slot
    if (!target || isFactory ||
        (target->subtype != ESP_PARTITION_SUBTYPE_APP_FACTORY && p->address < target->address))
      target = p;
  }
  if (!target) return "No other app slot found.\n" + hwAppPartitions();
  esp_err_t err = esp_ota_set_boot_partition(target);
  if (err != ESP_OK)
    return "Could not select " + String(target->label) + " (" + esp_err_to_name(err) + ")\n" + hwAppPartitions();
  DLOG("[EXIT] booting %s\n", target->label);
  hwSetLed(false, false, false);
  delay(100);
  esp_restart();
  return "";
}
