// DeckIRC - SD card: one shared mount, and buffered chat logging.
// Logs go to /irclogs/<server>/<window>_<YYYY-MM-DD>.log
#include "app.h"
#include <SD.h>
#include <SPI.h>
#include <time.h>

// Media I/O SD slot (SPI mode): CLK IO5, CMD/MOSI IO6, DAT0/MISO IO7, CS/DAT3 IO8
static const int SD_SCK = 5, SD_MOSI = 6, SD_MISO = 7, SD_CS = 8;

static SPIClass sdspi(FSPI);
static int8_t sdState = -1;   // -1 untried, 0 absent, 1 mounted

bool sdMount() {
  if (sdState == 1) return true;   // retried if the card was missing
  sdspi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  if (SD.begin(SD_CS, sdspi, 20000000, "/sd", 5)) {
    sdState = 1;
  } else {
    sdspi.end();
    sdState = 0;
  }
  return sdState == 1;
}

// ------------------------------------------------------------ logging
// Lines are buffered per file and appended every 15 s (or when 2 KB builds up),
// so the SD card isn't opened for every single message.
struct LogBuf {
  String path, data;
};
static std::vector<LogBuf> bufs;
static size_t pending = 0;
static uint32_t lastFlush = 0;

static String safeName(const String &in) {
  String o;
  for (size_t i = 0; i < in.length() && o.length() < 40; i++) {
    char c = in[i];
    if (isalnum((uint8_t)c) || c == '#' || c == '-' || c == '_' || c == '.' || c == '&' || c == '+' || c == '!')
      o += c;
    else
      o += '_';
  }
  return o.length() ? o : String("_");
}

static void mkdirs(const String &path) {
  int i = 1;
  while ((i = path.indexOf('/', i)) > 0) {
    String d = path.substring(0, i);
    if (!SD.exists(d)) SD.mkdir(d);
    i++;
  }
}

void logLine(const String &win, const String &text) {
  if (!cfg.logSd) return;
  time_t now = time(nullptr);
  struct tm t;
  localtime_r(&now, &t);
  char day[16], hms[12];
  if (now > 1700000000) {
    strftime(day, sizeof(day), "%Y-%m-%d", &t);
    strftime(hms, sizeof(hms), "[%H:%M:%S] ", &t);
  } else {
    strcpy(day, "undated");
    hms[0] = 0;
  }
  String path = "/irclogs/" + safeName(cfg.server) + "/" + safeName(win) + "_" + day + ".log";
  String line = String(hms) + text + "\n";
  for (auto &b : bufs) {
    if (b.path == path) {
      b.data += line;
      pending += line.length();
      return;
    }
  }
  bufs.push_back({path, line});
  pending += line.length();
}

void logFlush(bool force) {
  if (bufs.empty()) return;
  uint32_t now = millis();
  if (!force && pending < 2048 && now - lastFlush < 15000) return;
  lastFlush = now;
  if (!sdMount()) {
    cfg.logSd = false;   // not saved: turning it back on in the menu retries
    bufs.clear();
    pending = 0;
    statusMsg("Logging turned off: no SD card found.", C_ERROR);
    return;
  }
  for (auto &b : bufs) {
    File f = SD.open(b.path, FILE_APPEND);
    if (!f) {
      mkdirs(b.path);
      f = SD.open(b.path, FILE_APPEND);
    }
    if (f) {
      f.print(b.data);
      f.close();
    }
  }
  bufs.clear();
  pending = 0;
}
