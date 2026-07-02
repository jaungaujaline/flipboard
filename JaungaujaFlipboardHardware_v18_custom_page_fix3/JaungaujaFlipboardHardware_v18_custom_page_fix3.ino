/*
  Jaungauja Flipboard Hardware v18 Custom Page Fix2

  Built on approved v5 hardware baseline candidate.

  Converted from approved Python simulator baseline:
  - jaungauja_flipboard_no_header_6rows_lv_only.zip
  - natural clack sound prototype baseline: jaungauja_flipboard_no_header_6rows_lv_only_sound_natural_proto_v5.zip

  Target board:
  - Waveshare ESP32-S3-Touch-LCD-2.8
  - Arduino ESP32 core 3.3.2
  - Arduino_GFX_Library

  Included in this v17 build:
  - all v9 Wi-Fi/NTP/static IP/mobile admin/sound behaviour
  - baked JSON timetable file in SPIFFS: /timetable.json
  - no timetable download on the ESP32
  - fictional GAUJA departures toward RĪGA or SKULTE using ViVi Skulte-line stop names
  - platform 1 toward RĪGA, platform 2 toward SKULTE
  - admin controls for sound enable, sound volume, screen brightness, flip frame delay, and board display hold time
  - explicit overview/detail/intermission page state
  - centred JAUNGAUJA intermission page with live seconds
  - timetable batch cursor so the same three departures do not repeat forever
  - persistent custom six-row display override from admin page

  Still deliberately not included yet:
  - real-time ViVi delay parsing
  - user-editable text/timetable administration UI

  This version keeps the v5 synchronous sound path and accepted timing block.
*/

#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <WiFi.h>
#include <WebServer.h>
#include <SPIFFS.h>
#include <Preferences.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <time.h>
#include <pgmspace.h>
#include "driver/i2s_std.h"
#include "esp_system.h"
#include "jaungauja_tiles.h"
#include "jaungauja_sound.h"
#include "timetable_forward.h"
#include "baked_timetable_json.h"

// Waveshare ESP32-S3-Touch-LCD-2.8 pinout, proven by earlier smoke tests.
#define LCD_MOSI 45
#define LCD_SCLK 40
#define LCD_CS   42
#define LCD_DC   41
#define LCD_RST  39
#define LCD_BL   5

// Working landscape rotation from the successful graphics test.
#define LCD_ROTATION 1

#define SCREEN_W 320
#define SCREEN_H 240
#define BOARD_COLS 12
#define BOARD_ROWS 6
#define GRID_X 5
#define GRID_Y 11
#define GAP_X 2
#define GAP_Y 5

// Animation tuning. Keep modest; this is a small SPI display, not a cinema projector.
#define FLIP_PHASES 11
#define MAX_STAGGER 18
#define FRAME_DELAY_MS 45
#define PAGE_DELAY_MS 6000UL
#define BOOT_DIAGNOSTICS 1

// Wi-Fi / NTP tuning. Edit SSID/PASSWORD for your local network.
#define WIFI_SSID     "XXX"
#define WIFI_PASSWORD "XXX"
#define WIFI_CONNECT_TIMEOUT_MS 20000UL
#define NTP_SYNC_TIMEOUT_MS     20000UL
#define DIAG_HOLD_AFTER_TIME_MS 10000UL
#define DIAG_UPDATE_MS          250UL

// Timetable cache tuning.
// The board uses a baked JSON timetable, not live GTFS and not a CSV download.
// The JSON is copied to SPIFFS only when /timetable.json is missing.
#define TIMETABLE_CACHE_PATH      "/timetable.json"
#define CUSTOM_PAGE_CONFIG_PATH    "/custom_page.txt"
#define CUSTOM_NVS_NAMESPACE        "jcustom"
#define CUSTOM_NVS_BLOB_KEY         "blob"
#define CUSTOM_NVS_VERSION_KEY      "custom_v"
#define TIMETABLE_CACHE_MAX_BYTES 16000
#define TIMETABLE_MAX_ENTRIES     96
#define TIMETABLE_REFRESH_DAY     1  // unused in v12; kept so old helper code still compiles
// v13: no monthly refresh. Timetable is baked JSON, copied to SPIFFS only if missing.

// Static LAN address for the admin/status webserver.
// Change gateway/DNS only if your router is not 192.168.0.1.
#define STATIC_IP_A 192
#define STATIC_IP_B 168
#define STATIC_IP_C 0
#define STATIC_IP_D 230
#define GATEWAY_IP_A 192
#define GATEWAY_IP_B 168
#define GATEWAY_IP_C 0
#define GATEWAY_IP_D 1
#define SUBNET_IP_A 255
#define SUBNET_IP_B 255
#define SUBNET_IP_C 255
#define SUBNET_IP_D 0
#define DNS1_IP_A 1
#define DNS1_IP_B 1
#define DNS1_IP_C 1
#define DNS1_IP_D 1
#define DNS2_IP_A 8
#define DNS2_IP_B 8
#define DNS2_IP_C 8
#define DNS2_IP_D 8
#define WEBSERVER_PORT 80

// Latvia timezone: EET/EEST with daylight saving rules.
// The sign is Jaungauja, not Birmingham New Street.
#define TIMEZONE_INFO "EET-2EEST,M3.5.0/3,M10.5.0/4"
#define NTP_SERVER_1  "pool.ntp.org"
#define NTP_SERVER_2  "time.nist.gov"

// Sound test tuning. Admin sound control. Default OFF on every boot, deliberately no persistence.
// Enable manually from /admin when wanted.
#define SOUND_ENABLED_DEFAULT 0
#define SOUND_VOLUME_DEFAULT_PERCENT 35
#define SOUND_VOLUME_MIN_PERCENT 0
#define SOUND_VOLUME_MAX_PERCENT 100

// Backlight brightness. Kept above zero so the admin page cannot accidentally make the display look dead.
#define SCREEN_BRIGHTNESS_DEFAULT_PERCENT 85
#define SCREEN_BRIGHTNESS_MIN_PERCENT 10
#define SCREEN_BRIGHTNESS_MAX_PERCENT 100
#define BACKLIGHT_PWM_FREQ 5000
#define BACKLIGHT_PWM_RESOLUTION 8
#define SOUND_MIN_GAP_MS 85
#define SOUND_SILENCE_TAIL_MS 4
#define SOUND_CLACK_OFFSET_SAMPLES 260
#define SOUND_CLACK_PLAY_SAMPLES 420
#define SOUND_SETTLE_OFFSET_SAMPLES 320
#define SOUND_SETTLE_PLAY_SAMPLES 560

Arduino_DataBus *bus = new Arduino_ESP32SPI(
  LCD_DC,
  LCD_CS,
  LCD_SCLK,
  LCD_MOSI,
  GFX_NOT_DEFINED
);

Arduino_GFX *gfx = new Arduino_ST7789(
  bus,
  LCD_RST,
  LCD_ROTATION,
  true,
  240,
  320
);



// Waveshare ESP32-S3-Touch-LCD-2.8 audio pinout, PCM5101 I2S DAC.
#define I2S_LRCK 38
#define I2S_DIN  47
#define I2S_BCK  48

static i2s_chan_handle_t i2sTx = NULL;
static volatile bool soundEnabled = SOUND_ENABLED_DEFAULT;
static volatile uint8_t runtimeSoundVolumePercent = SOUND_VOLUME_DEFAULT_PERCENT;
static volatile uint8_t runtimeScreenBrightnessPercent = SCREEN_BRIGHTNESS_DEFAULT_PERCENT;
static bool backlightPwmAttached = false;
static bool i2sPrepared = false;
static bool i2sRunning = false;
static uint32_t clackCounter = 0;
static uint32_t lastClackMs = 0;

static void i2sStartForClip() {
  if (!i2sPrepared || !i2sTx || i2sRunning) return;
  esp_err_t err = i2s_channel_enable(i2sTx);
  if (err == ESP_OK) {
    i2sRunning = true;
  } else {
    Serial.print("i2s enable failed during clip: ");
    Serial.println((int)err);
    soundEnabled = false;
  }
}

static void i2sStopAfterClip() {
  if (!i2sPrepared || !i2sTx || !i2sRunning) return;
  i2s_channel_disable(i2sTx);
  i2sRunning = false;
}

static void writeSilenceMs(uint16_t ms) {
  if (!i2sTx || !i2sRunning || ms == 0) return;

  int16_t silence[256] = {0}; // 128 stereo frames
  uint32_t framesRemaining = ((uint32_t)JAUN_SOUND_SAMPLE_RATE * ms) / 1000U;

  while (framesRemaining > 0) {
    uint32_t frames = framesRemaining;
    if (frames > 128) frames = 128;
    size_t bytesWritten = 0;
    i2s_channel_write(i2sTx, silence, frames * 2 * sizeof(int16_t), &bytesWritten, 20 / portTICK_PERIOD_MS);
    framesRemaining -= frames;
  }
}

static void writePcmSliceMonoAsStereo(const int16_t *pcm, size_t len, size_t offset, size_t wanted) {
  if (!i2sTx || !i2sRunning || !pcm || len == 0 || offset >= len || wanted == 0) return;

  size_t end = offset + wanted;
  if (end > len) end = len;

  // Small stack buffer: 96 mono samples -> 192 stereo samples.
  int16_t stereo[192];
  size_t pos = offset;

  while (pos < end) {
    size_t n = end - pos;
    if (n > 96) n = 96;

    for (size_t i = 0; i < n; ++i) {
      int16_t s = (int16_t)pgm_read_word(&pcm[pos + i]);
      int32_t scaled = ((int32_t)s * (int32_t)runtimeSoundVolumePercent) / 100;
      if (scaled > 32767) scaled = 32767;
      if (scaled < -32768) scaled = -32768;
      int16_t out = (int16_t)scaled;
      stereo[i * 2 + 0] = out;
      stereo[i * 2 + 1] = out;
    }

    size_t bytesWritten = 0;
    i2s_channel_write(i2sTx, stereo, n * 2 * sizeof(int16_t), &bytesWritten, 20 / portTICK_PERIOD_MS);
    pos += n;
  }
}

static void playClackNow() {
  if (!soundEnabled || !i2sPrepared) return;

  uint32_t now = millis();
  if (now - lastClackMs < SOUND_MIN_GAP_MS) return;
  lastClackMs = now;

  const JaunSoundSample &sample = JAUN_CLACK_SAMPLES[clackCounter++ % JAUN_CLACK_SAMPLE_COUNT];

  i2sStartForClip();
  if (!soundEnabled || !i2sRunning) return;
  writePcmSliceMonoAsStereo(sample.data, sample.len, SOUND_CLACK_OFFSET_SAMPLES, SOUND_CLACK_PLAY_SAMPLES);
  writeSilenceMs(SOUND_SILENCE_TAIL_MS);
  i2sStopAfterClip();
}

static void playSettleNow() {
  if (!soundEnabled || !i2sPrepared) return;

  i2sStartForClip();
  if (!soundEnabled || !i2sRunning) return;
  writePcmSliceMonoAsStereo(JAUN_SETTLE_SAMPLE.data, JAUN_SETTLE_SAMPLE.len, SOUND_SETTLE_OFFSET_SAMPLES, SOUND_SETTLE_PLAY_SAMPLES);
  writeSilenceMs(SOUND_SILENCE_TAIL_MS);
  i2sStopAfterClip();
}

static void setSoundEnabled(bool enabled) {
  soundEnabled = enabled;
  if (!soundEnabled) {
    i2sStopAfterClip();
  }
  Serial.print("sound: ");
  Serial.println(soundEnabled ? "ON" : "OFF");
}

static void initSound() {
  soundEnabled = SOUND_ENABLED_DEFAULT;
  i2sPrepared = false;
  i2sRunning = false;

  i2s_chan_config_t chanCfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  esp_err_t err = i2s_new_channel(&chanCfg, &i2sTx, NULL);
  if (err != ESP_OK) {
    Serial.print("i2s_new_channel failed: ");
    Serial.println((int)err);
    soundEnabled = false;
    return;
  }

  i2s_std_config_t stdCfg = {};
  stdCfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(JAUN_SOUND_SAMPLE_RATE);
  stdCfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  stdCfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
  stdCfg.gpio_cfg.bclk = (gpio_num_t)I2S_BCK;
  stdCfg.gpio_cfg.ws = (gpio_num_t)I2S_LRCK;
  stdCfg.gpio_cfg.dout = (gpio_num_t)I2S_DIN;
  stdCfg.gpio_cfg.din = I2S_GPIO_UNUSED;
  stdCfg.gpio_cfg.invert_flags.mclk_inv = false;
  stdCfg.gpio_cfg.invert_flags.bclk_inv = false;
  stdCfg.gpio_cfg.invert_flags.ws_inv = false;

  err = i2s_channel_init_std_mode(i2sTx, &stdCfg);
  if (err != ESP_OK) {
    Serial.print("i2s init failed: ");
    Serial.println((int)err);
    soundEnabled = false;
    return;
  }

  // Deliberately do NOT enable the channel here.
  // It is enabled only for each short clip, then disabled again.
  // This removes the async task, DMA leftovers, and any possible sound backlog.
  i2sPrepared = true;
  Serial.println("sound: I2S prepared, synchronous frame-locked v18 fix1 admin controlled");
}

static bool readLocalTime(struct tm *out);
static void formatTime(char *buf, size_t len);
static void formatDateDotted(char *buf, size_t len);
static void buildIntermissionPageLines();
static void loadCustomPageConfig();
static bool saveCustomPageConfig();
static void syncCustomPageToRuntime();
static void showCustomPage();

// Legacy route-random fallback kept only as an emergency fallback.
// Source route pattern: ViVi Skulte-Rīga / Rīga-Skulte via Gauja.
// This is intentionally a scenic/fake departure board mode, not live railway truth.
// We only use stop names that fit the 12-tile physical display.
#define DEPARTURE_COUNT 3
#define PAGE_COUNT 6
#define PAGE_OVERVIEW 0
#define PAGE_DETAIL_1 1
#define PAGE_DETAIL_2 2
#define PAGE_DETAIL_3 3
#define PAGE_INTERMISSION 4
#define PAGE_CUSTOM 5
#define DISPLAY_SLOT_COUNT 6
#define LINE_TEXT_BYTES 32

struct Departure {
  char destination[LINE_TEXT_BYTES];
  char timeText[6];
  uint8_t platform;
  bool towardRiga;
};

struct RuntimePage {
  char lines[BOARD_ROWS][LINE_TEXT_BYTES];
};

static RuntimePage runtimePages[PAGE_COUNT];
static Departure departures[DEPARTURE_COUNT];
static bool customPageEnabled = false;
static bool customModeRefreshPending = false;
static char customPageLines[BOARD_ROWS][LINE_TEXT_BYTES];
static uint32_t departureGeneration = 0;
static int timetableCursor = -1;

// Downstream from GAUJA toward RĪGA, route order from the Skulte-Rīga pattern.
// SARKANDAUGAVA is omitted because the current board has 12 columns and it is 13 letters.
static const char * const DESTS_TO_RIGA[] = {
  "CARNIKAVA",
  "GARUPE",
  "GARCIEMS",
  "KALNGALE",
  "VECĀĶI",
  "VECDAUGAVA",
  "ZIEMEĻBLĀZMA",
  "MANGAĻI",
  "DAUDERI",
  "BRASA",
  "ZEMITĀNI",
  "RĪGA"
};

// Downstream from GAUJA toward SKULTE.
// ZVEJNIEKCIEMS is omitted because it does not fit the 12-column board.
static const char * const DESTS_TO_SKULTE[] = {
  "LILASTE",
  "INČUPE",
  "PABAŽI",
  "SAULKRASTI",
  "ĶĪŠUPE",
  "SKULTE"
};

static const int DESTS_TO_RIGA_COUNT = sizeof(DESTS_TO_RIGA) / sizeof(DESTS_TO_RIGA[0]);
static const int DESTS_TO_SKULTE_COUNT = sizeof(DESTS_TO_SKULTE) / sizeof(DESTS_TO_SKULTE[0]);

static void setLine(char *dst, const char *src) {
  if (!dst) return;
  if (!src) src = "";
  strncpy(dst, src, LINE_TEXT_BYTES - 1);
  dst[LINE_TEXT_BYTES - 1] = '\0';
}

static bool sameText(const char *a, const char *b) {
  return strcmp(a ? a : "", b ? b : "") == 0;
}

static uint32_t upperBoardCodepoint(uint32_t cp) {
  // Browser CSS can show uppercase while still submitting lowercase.
  // The tile set is uppercase only, so normalize text before storage/display.
  if (cp >= 'a' && cp <= 'z') return cp - 32;
  switch (cp) {
    case 0x0101: return 0x0100; // ā -> Ā
    case 0x010D: return 0x010C; // č -> Č
    case 0x0113: return 0x0112; // ē -> Ē
    case 0x0123: return 0x0122; // ģ -> Ģ
    case 0x012B: return 0x012A; // ī -> Ī
    case 0x0137: return 0x0136; // ķ -> Ķ
    case 0x013C: return 0x013B; // ļ -> Ļ
    case 0x0146: return 0x0145; // ņ -> Ņ
    case 0x0161: return 0x0160; // š -> Š
    case 0x016B: return 0x016A; // ū -> Ū
    case 0x017E: return 0x017D; // ž -> Ž
    default: return cp;
  }
}

static bool appendUtf8Codepoint(char *dst, int &out, uint32_t cp) {
  if (cp < 0x80) {
    if (out + 1 >= LINE_TEXT_BYTES) return false;
    dst[out++] = (char)cp;
    return true;
  }
  if (cp < 0x800) {
    if (out + 2 >= LINE_TEXT_BYTES) return false;
    dst[out++] = (char)(0xC0 | ((cp >> 6) & 0x1F));
    dst[out++] = (char)(0x80 | (cp & 0x3F));
    return true;
  }
  if (cp < 0x10000) {
    if (out + 3 >= LINE_TEXT_BYTES) return false;
    dst[out++] = (char)(0xE0 | ((cp >> 12) & 0x0F));
    dst[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
    dst[out++] = (char)(0x80 | (cp & 0x3F));
    return true;
  }
  return false;
}

static uint32_t readUtf8CodepointLoose(const char *&p) {
  uint8_t c = (uint8_t)*p++;
  if (c < 0x80) return c;
  if ((c & 0xE0) == 0xC0 && *p) {
    uint8_t c2 = (uint8_t)*p++;
    return ((uint32_t)(c & 0x1F) << 6) | (c2 & 0x3F);
  }
  if ((c & 0xF0) == 0xE0 && p[0] && p[1]) {
    uint8_t c2 = (uint8_t)*p++;
    uint8_t c3 = (uint8_t)*p++;
    return ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(c2 & 0x3F) << 6) | (c3 & 0x3F);
  }
  return ' ';
}


struct TimetableEntry {
  uint16_t minuteOfDay;
  char destination[LINE_TEXT_BYTES];
  uint8_t platform;
  bool towardRiga;
};

static TimetableEntry timetableEntries[TIMETABLE_MAX_ENTRIES];
static int timetableEntryCount = 0;
static bool timetableFsMounted = false;
static bool timetableLoaded = false;
static bool timetableUsedGeneratedFallback = false;
static bool timetableLastRefreshAttempted = false;
static char timetableStatusLine[64] = "not loaded";
static char timetableCacheStamp[18] = "-";

static bool mountTimetableFs() {
  if (timetableFsMounted) return true;
  timetableFsMounted = SPIFFS.begin(true);
  if (!timetableFsMounted) {
    setLine(timetableStatusLine, "SPIFFS mount failed");
    Serial.println("timetable: SPIFFS mount failed");
  } else {
    Serial.println("timetable: SPIFFS mounted");
  }
  return timetableFsMounted;
}

static bool getLocalDateParts(int &year, int &month, int &day) {
  struct tm info;
  if (!readLocalTime(&info)) return false;
  year = info.tm_year + 1900;
  month = info.tm_mon + 1;
  day = info.tm_mday;
  return year >= 2024;
}

static bool isTimetableRefreshDay() {
  int y, m, d;
  if (!getLocalDateParts(y, m, d)) return false;
  return d == TIMETABLE_REFRESH_DAY;
}

static void currentYearMonthStamp(char *out, size_t len) {
  int y, m, d;
  if (getLocalDateParts(y, m, d)) {
    snprintf(out, len, "%04d-%02d", y, m);
  } else {
    snprintf(out, len, "unknown");
  }
}

static int currentMinuteOfDay() {
  struct tm info;
  if (readLocalTime(&info)) {
    return info.tm_hour * 60 + info.tm_min;
  }
  return (millis() / 60000UL) % (24 * 60);
}

static uint32_t timetableSeedForMonth() {
  int y, m, d;
  if (getLocalDateParts(y, m, d)) {
    return ((uint32_t)y * 100U + (uint32_t)m) ^ 0x4A47554AU;
  }
  return 0x4A47554AU ^ (uint32_t)(millis() / 60000UL);
}

static uint32_t lcgNext(uint32_t &state) {
  state = state * 1664525UL + 1013904223UL;
  return state;
}

static const char *pickSyntheticDestination(bool towardRiga, uint32_t &state) {
  const char * const *list = towardRiga ? DESTS_TO_RIGA : DESTS_TO_SKULTE;
  int count = towardRiga ? DESTS_TO_RIGA_COUNT : DESTS_TO_SKULTE_COUNT;
  return list[lcgNext(state) % count];
}

static String generateSyntheticTimetableCsv() {
  String csv;
  csv.reserve(7000);
  char stamp[18];
  currentYearMonthStamp(stamp, sizeof(stamp));
  uint32_t state = timetableSeedForMonth();

  csv += F("# Jaungauja cached timetable v1\n");
  csv += F("# generated=");
  csv += stamp;
  csv += F("\n");
  csv += F("# format HH:MM|DESTINATION|PLATFORM|DIRECTION\n");

  int minute = 5 * 60 + 4;
  int slot = 0;
  while (minute <= 23 * 60 + 46 && slot < TIMETABLE_MAX_ENTRIES) {
    bool towardRiga;
    if ((slot % 4) == 0 || (slot % 4) == 2) towardRiga = true;
    else towardRiga = false;

    const char *dest = pickSyntheticDestination(towardRiga, state);
    uint8_t platform = towardRiga ? 1 : 2;

    char line[96];
    snprintf(line, sizeof(line), "%02d:%02d|%s|%u|%c\n",
             minute / 60,
             minute % 60,
             dest,
             platform,
             towardRiga ? 'R' : 'S');
    csv += line;

    // Not quite clockwork, not chaos either. The Latvian railway aesthetic, basically.
    minute += 11 + (int)(lcgNext(state) % 8U);
    slot++;
  }

  return csv;
}

static bool parseTimeToMinute(const String &hhmm, uint16_t &minuteOut) {
  if (hhmm.length() != 5 || hhmm.charAt(2) != ':') return false;
  int hh = hhmm.substring(0, 2).toInt();
  int mm = hhmm.substring(3, 5).toInt();
  if (hh < 0 || hh > 23 || mm < 0 || mm > 59) return false;
  minuteOut = (uint16_t)(hh * 60 + mm);
  return true;
}


static void copyLimitedBoardText(const String &src, char *dst) {
  if (!dst) return;
  int out = 0;
  int symbols = 0;
  const char *p = src.c_str();

  while (*p && symbols < BOARD_COLS) {
    uint32_t cp = readUtf8CodepointLoose(p);
    if (cp == '\r' || cp == '\n' || cp == '|') cp = ' ';
    cp = upperBoardCodepoint(cp);

    if (!appendUtf8Codepoint(dst, out, cp)) break;
    symbols++;
  }
  dst[out] = '\0';
}

static void setDefaultCustomPage() {
  setLine(customPageLines[0], "JAUNGAUJA");
  setLine(customPageLines[1], "");
  setLine(customPageLines[2], "");
  setLine(customPageLines[3], "");
  setLine(customPageLines[4], "LAIMĪGO CEĻU");
  setLine(customPageLines[5], "MIND THE GAP");
}

static void syncCustomPageToRuntime() {
  for (int r = 0; r < BOARD_ROWS; ++r) {
    setLine(runtimePages[PAGE_CUSTOM].lines[r], customPageLines[r]);
  }
}

static bool loadCustomPageConfigFromSpiffsLegacy() {
  if (!mountTimetableFs()) return false;
  if (!SPIFFS.exists(CUSTOM_PAGE_CONFIG_PATH)) return false;

  File f = SPIFFS.open(CUSTOM_PAGE_CONFIG_PATH, FILE_READ);
  if (!f) return false;

  bool loadedSomething = false;
  bool sawKeyValue = false;
  String firstLine = f.readStringUntil('\n');
  if (firstLine.endsWith("\r")) firstLine.remove(firstLine.length() - 1);

  if (firstLine.startsWith("V=") || firstLine.startsWith("E=") || firstLine.startsWith("R")) {
    sawKeyValue = true;
    String line = firstLine;
    while (true) {
      if (line.endsWith("\r")) line.remove(line.length() - 1);
      if (line.startsWith("E=")) {
        customPageEnabled = (line.substring(2) == "1");
        loadedSomething = true;
      } else if (line.length() >= 4 && line.charAt(0) == 'R' && line.charAt(2) == '=') {
        int row = line.charAt(1) - '0';
        if (row >= 0 && row < BOARD_ROWS) {
          copyLimitedBoardText(line.substring(3), customPageLines[row]);
          loadedSomething = true;
        }
      }
      if (!f.available()) break;
      line = f.readStringUntil('\n');
    }
  } else {
    firstLine.trim();
    customPageEnabled = (firstLine == "1");
    loadedSomething = true;
    for (int r = 0; r < BOARD_ROWS; ++r) {
      if (!f.available()) break;
      String line = f.readStringUntil('\n');
      if (line.endsWith("\r")) line.remove(line.length() - 1);
      copyLimitedBoardText(line, customPageLines[r]);
      loadedSomething = true;
    }
  }

  f.close();
  return loadedSomething || sawKeyValue;
}

static String buildCustomPageBlob() {
  String blob;
  blob.reserve(160);
  blob += F("V=3\n");
  blob += F("E=");
  blob += customPageEnabled ? F("1\n") : F("0\n");
  for (int r = 0; r < BOARD_ROWS; ++r) {
    blob += F("R");
    blob += String(r);
    blob += F("=");
    blob += String(customPageLines[r]);
    blob += F("\n");
  }
  return blob;
}

static bool parseCustomPageBlob(const String &blob) {
  if (blob.length() == 0) return false;

  bool loaded = false;
  int pos = 0;
  while (pos < blob.length()) {
    int nl = blob.indexOf('\n', pos);
    if (nl < 0) nl = blob.length();
    String line = blob.substring(pos, nl);
    if (line.endsWith("\r")) line.remove(line.length() - 1);

    if (line.startsWith("E=")) {
      customPageEnabled = (line.substring(2) == "1");
      loaded = true;
    } else if (line.length() >= 4 && line.charAt(0) == 'R' && line.charAt(2) == '=') {
      int row = line.charAt(1) - '0';
      if (row >= 0 && row < BOARD_ROWS) {
        copyLimitedBoardText(line.substring(3), customPageLines[row]);
        loaded = true;
      }
    }

    pos = nl + 1;
  }

  return loaded;
}

static bool loadCustomPageConfigFromOldNvsRows() {
  Preferences oldPrefs;
  bool loaded = false;

  // fix3: previous build used several separate keys under namespace "jaungauja".
  // Read them once if present, then rewrite into the single blob format.
  if (!oldPrefs.begin("jaungauja", true)) return false;

  bool hasAny = oldPrefs.isKey("custom_en") || oldPrefs.isKey("custom_r0") || oldPrefs.isKey("custom_v");
  if (hasAny) {
    customPageEnabled = oldPrefs.getBool("custom_en", false);
    for (int r = 0; r < BOARD_ROWS; ++r) {
      char key[12];
      snprintf(key, sizeof(key), "custom_r%d", r);
      String fallback = String(customPageLines[r]);
      String value = oldPrefs.getString(key, fallback);
      copyLimitedBoardText(value, customPageLines[r]);
    }
    loaded = true;
  }

  oldPrefs.end();
  return loaded;
}

static void loadCustomPageConfig() {
  setDefaultCustomPage();
  customPageEnabled = false;

  // fix3: store the full custom page as one NVS string blob.
  // The previous separate-key version could fail to reload if the version/key probe was missed.
  Preferences prefs;
  bool loadedFromBlob = false;

  if (prefs.begin(CUSTOM_NVS_NAMESPACE, true)) {
    String blob = prefs.getString(CUSTOM_NVS_BLOB_KEY, "");
    loadedFromBlob = parseCustomPageBlob(blob);
    prefs.end();
  }

  if (!loadedFromBlob) {
    if (loadCustomPageConfigFromOldNvsRows()) {
      saveCustomPageConfig();
      Serial.println("custom page: migrated old NVS row keys to blob");
    } else if (loadCustomPageConfigFromSpiffsLegacy()) {
      saveCustomPageConfig();
      Serial.println("custom page: migrated old SPIFFS config to NVS blob");
    } else {
      saveCustomPageConfig();
      Serial.println("custom page: created default NVS blob config");
    }
  }

  syncCustomPageToRuntime();
  Serial.print("custom page: loaded from ");
  Serial.print(loadedFromBlob ? "NVS blob" : "defaults/migration");
  Serial.print(", enabled=");
  Serial.println(customPageEnabled ? "yes" : "no");
}

static bool saveCustomPageConfig() {
  Preferences prefs;
  if (!prefs.begin(CUSTOM_NVS_NAMESPACE, false)) {
    Serial.println("custom page: NVS blob open failed");
    return false;
  }

  String blob = buildCustomPageBlob();
  size_t written = prefs.putString(CUSTOM_NVS_BLOB_KEY, blob);
  prefs.end();

  bool ok = (written == blob.length());
  Serial.print("custom page: saved NVS blob bytes=");
  Serial.print(written);
  Serial.print(" expected=");
  Serial.println(blob.length());
  return ok;
}

static bool parseTimetableLine(const String &line, TimetableEntry &entry) {
  int p1 = line.indexOf('|');
  int p2 = line.indexOf('|', p1 + 1);
  int p3 = line.indexOf('|', p2 + 1);
  if (p1 <= 0 || p2 <= p1 || p3 <= p2) return false;

  uint16_t minute = 0;
  if (!parseTimeToMinute(line.substring(0, p1), minute)) return false;

  String dest = line.substring(p1 + 1, p2);
  dest.trim();
  if (dest.length() == 0 || dest.length() >= LINE_TEXT_BYTES) return false;

  int platform = line.substring(p2 + 1, p3).toInt();
  if (platform < 1 || platform > 2) return false;

  String dir = line.substring(p3 + 1);
  dir.trim();

  entry.minuteOfDay = minute;
  setLine(entry.destination, dest.c_str());
  entry.platform = (uint8_t)platform;
  entry.towardRiga = (dir.length() > 0 && (dir.charAt(0) == 'R' || dir.charAt(0) == 'r'));
  return true;
}

static bool saveTimetableCacheString(const String &csv, const char *status) {
  if (!mountTimetableFs()) return false;
  if (csv.length() == 0 || csv.length() > TIMETABLE_CACHE_MAX_BYTES) {
    setLine(timetableStatusLine, "cache too large/empty");
    return false;
  }

  if (SPIFFS.exists(TIMETABLE_CACHE_PATH)) SPIFFS.remove(TIMETABLE_CACHE_PATH);
  File f = SPIFFS.open(TIMETABLE_CACHE_PATH, FILE_WRITE);
  if (!f) {
    setLine(timetableStatusLine, "cache write failed");
    return false;
  }
  size_t written = f.print(csv);
  f.close();
  if (written != csv.length()) {
    setLine(timetableStatusLine, "cache short write");
    return false;
  }

  currentYearMonthStamp(timetableCacheStamp, sizeof(timetableCacheStamp));
  setLine(timetableStatusLine, status ? status : "cache refreshed");
  Serial.print("timetable: cache saved bytes=");
  Serial.println((unsigned long)written);
  return true;
}

static String bakedTimetableJsonString() {
  String out;
  size_t len = strlen_P(BAKED_TIMETABLE_JSON);
  out.reserve(len + 1);
  for (size_t i = 0; i < len; ++i) {
    out += (char)pgm_read_byte(BAKED_TIMETABLE_JSON + i);
  }
  return out;
}

static String jsonStringField(const String &obj, const char *key) {
  String pattern = "\"";
  pattern += key;
  pattern += "\"";
  int k = obj.indexOf(pattern);
  if (k < 0) return "";
  int colon = obj.indexOf(':', k + pattern.length());
  if (colon < 0) return "";
  int q1 = obj.indexOf('"', colon + 1);
  if (q1 < 0) return "";
  int q2 = obj.indexOf('"', q1 + 1);
  if (q2 < 0) return "";
  return obj.substring(q1 + 1, q2);
}

static int jsonIntField(const String &obj, const char *key, int fallback) {
  String pattern = "\"";
  pattern += key;
  pattern += "\"";
  int k = obj.indexOf(pattern);
  if (k < 0) return fallback;
  int colon = obj.indexOf(':', k + pattern.length());
  if (colon < 0) return fallback;
  int pos = colon + 1;
  while (pos < obj.length() && (obj.charAt(pos) == ' ' || obj.charAt(pos) == '\t')) pos++;
  int end = pos;
  while (end < obj.length() && obj.charAt(end) >= '0' && obj.charAt(end) <= '9') end++;
  if (end <= pos) return fallback;
  return obj.substring(pos, end).toInt();
}

static bool parseTimetableJsonObject(const String &obj, TimetableEntry &entry) {
  String timeText = jsonStringField(obj, "time");
  String dest = jsonStringField(obj, "destination");
  String dir = jsonStringField(obj, "direction");
  int platform = jsonIntField(obj, "platform", 0);

  uint16_t minute = 0;
  if (!parseTimeToMinute(timeText, minute)) return false;
  dest.trim();
  if (dest.length() == 0 || dest.length() >= LINE_TEXT_BYTES) return false;
  if (platform < 1 || platform > 2) return false;

  entry.minuteOfDay = minute;
  setLine(entry.destination, dest.c_str());
  entry.platform = (uint8_t)platform;
  entry.towardRiga = (dir.length() > 0 && (dir.charAt(0) == 'R' || dir.charAt(0) == 'r'));
  return true;
}

static bool loadTimetableJsonString(const String &json) {
  timetableLoaded = false;
  timetableEntryCount = 0;

  int entriesKey = json.indexOf("\"entries\"");
  int arrStart = json.indexOf('[', entriesKey);
  int arrEnd = json.indexOf(']', arrStart);
  if (entriesKey < 0 || arrStart < 0 || arrEnd < 0) {
    setLine(timetableStatusLine, "JSON entries missing");
    return false;
  }

  int pos = arrStart + 1;
  while (pos < arrEnd && timetableEntryCount < TIMETABLE_MAX_ENTRIES) {
    int o1 = json.indexOf('{', pos);
    if (o1 < 0 || o1 > arrEnd) break;
    int o2 = json.indexOf('}', o1 + 1);
    if (o2 < 0 || o2 > arrEnd) break;

    String item = json.substring(o1, o2 + 1);
    TimetableEntry e;
    if (parseTimetableJsonObject(item, e)) {
      timetableEntries[timetableEntryCount++] = e;
    }
    pos = o2 + 1;
  }

  if (timetableEntryCount <= 0) {
    setLine(timetableStatusLine, "JSON parse empty");
    Serial.println("timetable: no valid JSON entries");
    return false;
  }

  timetableLoaded = true;
  snprintf(timetableCacheStamp, sizeof(timetableCacheStamp), "baked-json");
  setLine(timetableStatusLine, "loaded baked JSON timetable");
  Serial.print("timetable: loaded JSON entries=");
  Serial.println(timetableEntryCount);
  return true;
}

static bool saveBakedTimetableJsonToFs() {
  if (!mountTimetableFs()) return false;
  String json = bakedTimetableJsonString();
  if (json.length() == 0 || json.length() > TIMETABLE_CACHE_MAX_BYTES) {
    setLine(timetableStatusLine, "baked JSON size bad");
    return false;
  }
  if (SPIFFS.exists(TIMETABLE_CACHE_PATH)) SPIFFS.remove(TIMETABLE_CACHE_PATH);
  File f = SPIFFS.open(TIMETABLE_CACHE_PATH, FILE_WRITE);
  if (!f) {
    setLine(timetableStatusLine, "JSON write failed");
    return false;
  }
  size_t written = f.print(json);
  f.close();
  if (written != json.length()) {
    setLine(timetableStatusLine, "JSON short write");
    return false;
  }
  snprintf(timetableCacheStamp, sizeof(timetableCacheStamp), "baked-json");
  setLine(timetableStatusLine, "saved baked JSON timetable");
  Serial.print("timetable: saved baked JSON bytes=");
  Serial.println(written);
  return true;
}

static bool loadTimetableCache() {
  timetableLoaded = false;
  timetableEntryCount = 0;

  if (!mountTimetableFs()) {
    Serial.println("timetable: SPIFFS unavailable, loading baked JSON from flash");
    String baked = bakedTimetableJsonString();
    return loadTimetableJsonString(baked);
  }

  if (!SPIFFS.exists(TIMETABLE_CACHE_PATH)) {
    setLine(timetableStatusLine, "JSON cache missing");
    Serial.println("timetable: JSON cache missing");
    return false;
  }

  File f = SPIFFS.open(TIMETABLE_CACHE_PATH, FILE_READ);
  if (!f) {
    setLine(timetableStatusLine, "JSON open failed");
    return false;
  }

  String json = f.readString();
  f.close();
  if (json.length() == 0 || json.length() > TIMETABLE_CACHE_MAX_BYTES) {
    setLine(timetableStatusLine, "JSON size rejected");
    return false;
  }

  bool ok = loadTimetableJsonString(json);
  if (ok) setLine(timetableStatusLine, "loaded JSON timetable");
  return ok;
}

static void prepareTimetableCache() {
  if (!mountTimetableFs()) {
    Serial.println("timetable: loading baked JSON from flash only");
    String baked = bakedTimetableJsonString();
    loadTimetableJsonString(baked);
    return;
  }

  if (!SPIFFS.exists(TIMETABLE_CACHE_PATH)) {
    Serial.println("timetable: JSON cache missing, saving baked JSON once");
    saveBakedTimetableJsonToFs();
  } else {
    Serial.println("timetable: using saved JSON cache");
  }

  if (!loadTimetableCache()) {
    Serial.println("timetable: JSON cache failed, rewriting baked JSON");
    if (saveBakedTimetableJsonToFs()) {
      loadTimetableCache();
    } else {
      String baked = bakedTimetableJsonString();
      loadTimetableJsonString(baked);
    }
  }
}

static void formatMinuteText(uint16_t minute, char *out, size_t len) {
  snprintf(out, len, "%02u:%02u", (unsigned)(minute / 60), (unsigned)(minute % 60));
}

static void primeTimetableCursorFromCurrentTime() {
  if (!timetableLoaded || timetableEntryCount <= 0) {
    timetableCursor = -1;
    return;
  }
  if (timetableCursor >= 0 && timetableCursor < timetableEntryCount) return;

  int nowMinute = currentMinuteOfDay();
  int startIdx = -1;
  for (int i = 0; i < timetableEntryCount; ++i) {
    if ((int)timetableEntries[i].minuteOfDay >= nowMinute) {
      startIdx = i;
      break;
    }
  }
  if (startIdx < 0) startIdx = 0;
  timetableCursor = startIdx;

  Serial.print("timetable: cursor primed at ");
  Serial.println(timetableCursor);
}

static void advanceTimetableCursorByBatch() {
  if (!timetableLoaded || timetableEntryCount <= 0) return;
  primeTimetableCursorFromCurrentTime();
  if (timetableCursor < 0) return;
  timetableCursor = (timetableCursor + DEPARTURE_COUNT) % timetableEntryCount;
  Serial.print("timetable: cursor advanced to ");
  Serial.println(timetableCursor);
}

static bool buildDeparturesFromTimetable() {
  if (!timetableLoaded || timetableEntryCount <= 0) return false;
  primeTimetableCursorFromCurrentTime();
  if (timetableCursor < 0) return false;

  for (int i = 0; i < DEPARTURE_COUNT; ++i) {
    const TimetableEntry &e = timetableEntries[(timetableCursor + i) % timetableEntryCount];
    departures[i].towardRiga = e.towardRiga;
    departures[i].platform = e.platform;
    setLine(departures[i].destination, e.destination);
    formatMinuteText(e.minuteOfDay, departures[i].timeText, sizeof(departures[i].timeText));
  }
  return true;
}

static void formatDepartureClock(char *out, size_t len, int minutesFromNow) {
  struct tm info;
  if (readLocalTime(&info)) {
    time_t t = mktime(&info);
    t += (time_t)minutesFromNow * 60;
    struct tm *future = localtime(&t);
    if (future) {
      strftime(out, len, "%H:%M", future);
      return;
    }
  }

  // Fallback if NTP failed: still look like a timetable, because blank signs are rude.
  uint32_t baseMinutes = ((millis() / 60000UL) + minutesFromNow) % (24UL * 60UL);
  snprintf(out, len, "%02lu:%02lu", (unsigned long)(baseMinutes / 60UL), (unsigned long)(baseMinutes % 60UL));
}

static const char *pickDestination(bool towardRiga, int slot) {
  const char * const *list = towardRiga ? DESTS_TO_RIGA : DESTS_TO_SKULTE;
  int count = towardRiga ? DESTS_TO_RIGA_COUNT : DESTS_TO_SKULTE_COUNT;

  for (int attempt = 0; attempt < 8; ++attempt) {
    const char *candidate = list[random(count)];
    bool used = false;
    for (int i = 0; i < slot; ++i) {
      if (sameText(departures[i].destination, candidate)) {
        used = true;
        break;
      }
    }
    if (!used) return candidate;
  }

  return list[random(count)];
}

static void generateDepartures() {
  departureGeneration++;

  bool fromCache = buildDeparturesFromTimetable();

  if (!fromCache) {
    // Fallback if the cache failed: keep the sign alive with the previous route-random mode.
    for (int i = 0; i < DEPARTURE_COUNT; ++i) {
      bool towardRiga = (i == 0) ? true : ((i == 1) ? false : (random(0, 2) == 0));
      departures[i].towardRiga = towardRiga;
      departures[i].platform = towardRiga ? 1 : 2;
      setLine(departures[i].destination, pickDestination(towardRiga, i));

      int minutesFromNow = 4 + (i * 7) + random(0, 6);
      formatDepartureClock(departures[i].timeText, sizeof(departures[i].timeText), minutesFromNow);
    }
  }

  // Overview page: 3 departures, destination/time pairs.
  for (int r = 0; r < BOARD_ROWS; ++r) setLine(runtimePages[0].lines[r], "");
  for (int i = 0; i < DEPARTURE_COUNT; ++i) {
    setLine(runtimePages[0].lines[i * 2], departures[i].destination);
    setLine(runtimePages[0].lines[i * 2 + 1], departures[i].timeText);
  }

  // Detail pages: one per generated departure.
  for (int i = 0; i < DEPARTURE_COUNT; ++i) {
    RuntimePage &page = runtimePages[i + 1];
    char platformLine[LINE_TEXT_BYTES];
    snprintf(platformLine, sizeof(platformLine), "PLATFORMA %u", departures[i].platform);

    setLine(page.lines[0], departures[i].destination);
    setLine(page.lines[1], departures[i].timeText);
    setLine(page.lines[2], platformLine);
    setLine(page.lines[3], "LAIKĀ");
    setLine(page.lines[4], "");
    setLine(page.lines[5], "MIND THE GAP");
  }

  Serial.print("timetable: departures #");
  Serial.print(departureGeneration);
  Serial.print(fromCache ? " from cache, entries=" : " fallback random, entries=");
  Serial.println(timetableEntryCount);
}

static const uint16_t *currentGrid[BOARD_ROWS][BOARD_COLS];
static const uint16_t *targetGrid[BOARD_ROWS][BOARD_COLS];
static uint16_t tileBuf[JAUN_TILE_PIXELS];

static int currentPage = -1;
static int currentDisplaySlot = -1;
static uint32_t lastPageChange = 0;
static uint16_t runtimeFrameDelayMs = FRAME_DELAY_MS;
static uint32_t runtimePageDelayMs = PAGE_DELAY_MS;
static bool timingChangedThisSession = false;

static WebServer webServer(WEBSERVER_PORT);
static bool webServerStarted = false;
static char lastWifiIpLine[24] = "not connected";

static void startWebServer();
static void serviceWebServer();
static void setSoundEnabled(bool enabled);
static void initBacklight();
static void setScreenBrightnessPercent(uint8_t percent);
static uint8_t clampBrightnessValue(long value);

static uint8_t clampBrightnessValue(long value) {
  if (value < SCREEN_BRIGHTNESS_MIN_PERCENT) return SCREEN_BRIGHTNESS_MIN_PERCENT;
  if (value > SCREEN_BRIGHTNESS_MAX_PERCENT) return SCREEN_BRIGHTNESS_MAX_PERCENT;
  return (uint8_t)value;
}

static void setScreenBrightnessPercent(uint8_t percent) {
  runtimeScreenBrightnessPercent = clampBrightnessValue(percent);
  uint32_t duty = ((uint32_t)runtimeScreenBrightnessPercent * 255U) / 100U;

  if (backlightPwmAttached) {
    ledcWrite(LCD_BL, duty);
  } else {
    // Emergency fallback. Not dimmable, but keeps the screen alive if PWM attach fails.
    digitalWrite(LCD_BL, runtimeScreenBrightnessPercent > 0 ? HIGH : LOW);
  }
}

static void initBacklight() {
  pinMode(LCD_BL, OUTPUT);
  backlightPwmAttached = ledcAttach(LCD_BL, BACKLIGHT_PWM_FREQ, BACKLIGHT_PWM_RESOLUTION);
  if (!backlightPwmAttached) {
    Serial.println("backlight: PWM attach failed, falling back to on/off");
    digitalWrite(LCD_BL, HIGH);
  }
  setScreenBrightnessPercent(SCREEN_BRIGHTNESS_DEFAULT_PERCENT);
}

static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

static uint32_t readUtf8Codepoint(const char *&p) {
  uint8_t c = (uint8_t)*p++;
  if (c < 0x80) return c;
  if ((c & 0xE0) == 0xC0) {
    uint8_t c2 = (uint8_t)*p++;
    return ((uint32_t)(c & 0x1F) << 6) | (c2 & 0x3F);
  }
  if ((c & 0xF0) == 0xE0) {
    uint8_t c2 = (uint8_t)*p++;
    uint8_t c3 = (uint8_t)*p++;
    return ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(c2 & 0x3F) << 6) | (c3 & 0x3F);
  }
  return ' ';
}

static bool isTimeLine(const char *s) {
  return s && strlen(s) == 5 &&
    (s[0] >= '0' && s[0] <= '9') &&
    (s[1] >= '0' && s[1] <= '9') &&
    s[2] == ':' &&
    (s[3] >= '0' && s[3] <= '9') &&
    (s[4] >= '0' && s[4] <= '9');
}

static int tileX(int col) {
  return GRID_X + col * (JAUN_TILE_W + GAP_X);
}

static int tileY(int row) {
  return GRID_Y + row * (JAUN_TILE_H + GAP_Y);
}

static void copyTileFromFlash(uint16_t *dst, const uint16_t *src) {
  for (int i = 0; i < JAUN_TILE_PIXELS; ++i) {
    dst[i] = pgm_read_word(&src[i]);
  }
}

static void drawPreparedTileAt(int row, int col) {
  gfx->draw16bitRGBBitmap(tileX(col), tileY(row), tileBuf, JAUN_TILE_W, JAUN_TILE_H);
}

static void drawTileAt(int row, int col, const uint16_t *bitmap) {
  copyTileFromFlash(tileBuf, bitmap);
  drawPreparedTileAt(row, col);
}

static void composeHalfTile(const uint16_t *base, const uint16_t *overlay, int rowStart, int rowEnd) {
  copyTileFromFlash(tileBuf, base);
  for (int y = rowStart; y < rowEnd; ++y) {
    for (int x = 0; x < JAUN_TILE_W; ++x) {
      const int idx = y * JAUN_TILE_W + x;
      tileBuf[idx] = pgm_read_word(&overlay[idx]);
    }
  }
  // Emphasise split seam during the flip frames.
  const uint16_t seam = rgb565(18, 36, 42);
  for (int x = 2; x < JAUN_TILE_W - 2; ++x) {
    tileBuf[15 * JAUN_TILE_W + x] = seam;
    tileBuf[16 * JAUN_TILE_W + x] = seam;
  }
}

static void drawFlipTileAt(int row, int col, const uint16_t *oldBmp, const uint16_t *newBmp, int phase) {
  const uint16_t *space = jaunFindTile(' ');

  if (phase <= 0) {
    drawTileAt(row, col, oldBmp);
    return;
  }
  if (phase >= FLIP_PHASES - 1) {
    drawTileAt(row, col, newBmp);
    return;
  }

  switch (phase) {
    case 1:
      // Old top flap visible, lower flap cleared.
      composeHalfTile(space, oldBmp, 0, JAUN_TILE_H / 2);
      break;
    case 2:
      // Mid-flip: blank cell, just a mechanical pause.
      copyTileFromFlash(tileBuf, space);
      break;
    case 3:
    default:
      // New lower flap visible before the full tile seats.
      composeHalfTile(space, newBmp, JAUN_TILE_H / 2, JAUN_TILE_H);
      break;
  }

  drawPreparedTileAt(row, col);
}

static void fillGridWithSpaces(const uint16_t *grid[BOARD_ROWS][BOARD_COLS]) {
  const uint16_t *space = jaunFindTile(' ');
  for (int r = 0; r < BOARD_ROWS; ++r) {
    for (int c = 0; c < BOARD_COLS; ++c) {
      grid[r][c] = space;
    }
  }
}

static void putLineInTarget(int row, const char *text) {
  const uint16_t *space = jaunFindTile(' ');
  for (int c = 0; c < BOARD_COLS; ++c) targetGrid[row][c] = space;

  int col = isTimeLine(text) ? (BOARD_COLS - 5) : 0;
  const char *p = text ? text : "";

  while (*p && col < BOARD_COLS) {
    uint32_t cp = upperBoardCodepoint(readUtf8Codepoint(p));
    targetGrid[row][col++] = jaunFindTile(cp);
  }
}

static void buildTargetGrid(int pageIndex) {
  fillGridWithSpaces(targetGrid);
  pageIndex %= PAGE_COUNT;
  if (pageIndex == PAGE_INTERMISSION) {
    buildIntermissionPageLines();
  } else if (pageIndex == PAGE_CUSTOM) {
    syncCustomPageToRuntime();
  }
  for (int r = 0; r < BOARD_ROWS; ++r) {
    putLineInTarget(r, runtimePages[pageIndex].lines[r]);
  }
}

static void drawCurrentGridFull() {
  for (int r = 0; r < BOARD_ROWS; ++r) {
    for (int c = 0; c < BOARD_COLS; ++c) {
      drawTileAt(r, c, currentGrid[r][c]);
    }
  }
}

static void copyTargetToCurrent() {
  for (int r = 0; r < BOARD_ROWS; ++r) {
    for (int c = 0; c < BOARD_COLS; ++c) {
      currentGrid[r][c] = targetGrid[r][c];
    }
  }
}


static void putRawLineInGrid(int row, const char *text, const uint16_t *grid[BOARD_ROWS][BOARD_COLS]) {
  const uint16_t *space = jaunFindTile(' ');
  for (int c = 0; c < BOARD_COLS; ++c) grid[row][c] = space;

  int col = 0;
  const char *p = text ? text : "";
  while (*p && col < BOARD_COLS) {
    uint32_t cp = upperBoardCodepoint(readUtf8Codepoint(p));
    grid[row][col++] = jaunFindTile(cp);
  }
}

static void redrawCurrentRowRaw(int row, const char *text) {
  putRawLineInGrid(row, text, currentGrid);
  for (int c = 0; c < BOARD_COLS; ++c) {
    drawTileAt(row, c, currentGrid[row][c]);
  }
}

static int cellStagger(int row, int col) {
  // Stable pseudo-random-ish stagger, enough to avoid all cells flipping like one sheet.
  return (row * 2 + col * 3 + (row + col) % 2) % MAX_STAGGER;
}

static bool forceAnimatedRedrawCell(int pageIndex, int row, int col) {
  (void)col;
  // Prototype behaviour: the permanent announcement line is mechanically redrawn
  // on every detail-page/intermission change, even when the text is still MIND THE GAP.
  // This keeps the sign alive on camera instead of leaving the bottom line static.
  bool isDetail = (pageIndex == PAGE_DETAIL_1 || pageIndex == PAGE_DETAIL_2 || pageIndex == PAGE_DETAIL_3);
  bool isIntermission = (pageIndex == PAGE_INTERMISSION);
  return row == 5 && (isDetail || isIntermission);
}


static int pageIndexForDisplaySlot(int slot) {
  // Restored prototype-style sequence:
  // overview -> detail 1 -> overview -> detail 2 -> overview -> detail 3 -> regenerate.
  // This avoids the sign sitting in a plain destination-detail loop.
  switch (slot % DISPLAY_SLOT_COUNT) {
    case 0: return PAGE_OVERVIEW; // overview, all 3 departures
    case 1: return PAGE_DETAIL_1; // first departure detail
    case 2: return PAGE_OVERVIEW; // overview again
    case 3: return PAGE_DETAIL_2; // second departure detail
    case 4: return PAGE_OVERVIEW; // overview again
    default: return PAGE_DETAIL_3; // third departure detail
  }
}

static void animateToPage(int pageIndex) {
  buildTargetGrid(pageIndex);
  lastClackMs = 0;

  Serial.print("Animating to page ");
  Serial.println(pageIndex);

  const int totalFrames = FLIP_PHASES + MAX_STAGGER;
  for (int frame = 0; frame < totalFrames; ++frame) {
    const uint32_t frameStart = millis();
    bool shouldClack = false;

    for (int r = 0; r < BOARD_ROWS; ++r) {
      for (int c = 0; c < BOARD_COLS; ++c) {
        bool forceRedraw = forceAnimatedRedrawCell(pageIndex, r, c);
        if (!forceRedraw && currentGrid[r][c] == targetGrid[r][c]) continue;

        int phase = frame - cellStagger(r, c);
        if (phase < 0) continue;
        if (phase >= FLIP_PHASES) phase = FLIP_PHASES - 1;

        drawFlipTileAt(r, c, currentGrid[r][c], targetGrid[r][c], phase);

        // Only mark specific mechanical moments. Do not queue per cell.
        if (phase == 1 || phase == 5 || phase == 9) {
          shouldClack = true;
        }
      }
    }

    serviceWebServer();

    // One synchronous clack for this frame at most. No task, no queue, no backlog.
    if (shouldClack) {
      playClackNow();
    }

    uint32_t elapsed = millis() - frameStart;
    if (elapsed < runtimeFrameDelayMs) {
      delay(runtimeFrameDelayMs - elapsed);
    }
  }

  copyTargetToCurrent();
  drawCurrentGridFull();
  playSettleNow();
  currentPage = pageIndex;
  lastPageChange = millis();
}


static void buildIntermissionPageLines() {
  char dateBuf[16];
  char timeBuf[16];
  char rowDate[LINE_TEXT_BYTES];
  char rowTime[LINE_TEXT_BYTES];

  formatDateDotted(dateBuf, sizeof(dateBuf));
  formatTime(timeBuf, sizeof(timeBuf));

  // Board is 12 tiles wide. These strings are padded for visual centering.
  snprintf(rowDate, sizeof(rowDate), " %s ", dateBuf);      // 10 chars + 2 spaces
  snprintf(rowTime, sizeof(rowTime), "  %s  ", timeBuf);    // 8 chars + 4 spaces

  setLine(runtimePages[PAGE_INTERMISSION].lines[0], "  JAUNGAUJA  ");
  setLine(runtimePages[PAGE_INTERMISSION].lines[1], rowDate);
  setLine(runtimePages[PAGE_INTERMISSION].lines[2], rowTime);
  setLine(runtimePages[PAGE_INTERMISSION].lines[3], "");
  setLine(runtimePages[PAGE_INTERMISSION].lines[4], "LAIMĪGO CEĻU");
  setLine(runtimePages[PAGE_INTERMISSION].lines[5], "MIND THE GAP");
}

static void showIntermissionAndHold() {
  buildIntermissionPageLines();
  animateToPage(PAGE_INTERMISSION);

  char lastTimeLine[LINE_TEXT_BYTES];
  setLine(lastTimeLine, runtimePages[PAGE_INTERMISSION].lines[2]);

  uint32_t holdStart = millis();
  while (millis() - holdStart < runtimePageDelayMs) {
    serviceWebServer();
    buildIntermissionPageLines();
    if (!sameText(lastTimeLine, runtimePages[PAGE_INTERMISSION].lines[2])) {
      setLine(lastTimeLine, runtimePages[PAGE_INTERMISSION].lines[2]);
      // Update only the live clock row. No flap animation, no clack, no full-board twitching.
      redrawCurrentRowRaw(2, lastTimeLine);
    }
    delay(50);
  }
  lastPageChange = millis();
}


static void showCustomPage() {
  syncCustomPageToRuntime();
  animateToPage(PAGE_CUSTOM);
}

static bool wifiIsConfigured() {
  return strlen(WIFI_SSID) > 0 && strcmp(WIFI_SSID, "YOUR_WIFI_SSID") != 0;
}

static bool readLocalTime(struct tm *out) {
  if (!out) return false;
  return getLocalTime(out, 10);
}

static void formatTime(char *buf, size_t len) {
  struct tm info;
  if (readLocalTime(&info)) {
    strftime(buf, len, "%H:%M:%S", &info);
  } else {
    snprintf(buf, len, "--:--:--");
  }
}

static void formatDate(char *buf, size_t len) {
  struct tm info;
  if (readLocalTime(&info)) {
    strftime(buf, len, "%Y-%m-%d", &info);
  } else {
    snprintf(buf, len, "---- -- --");
  }
}


static void formatDateDotted(char *buf, size_t len) {
  struct tm info;
  if (readLocalTime(&info)) {
    strftime(buf, len, "%d.%m.%Y", &info);
  } else {
    snprintf(buf, len, "--.--.----");
  }
}

static void formatUptime(char *buf, size_t len) {
  uint32_t seconds = millis() / 1000UL;
  uint32_t days = seconds / 86400UL;
  seconds %= 86400UL;
  uint32_t hours = seconds / 3600UL;
  seconds %= 3600UL;
  uint32_t minutes = seconds / 60UL;
  seconds %= 60UL;
  snprintf(buf, len, "%lud %02lu:%02lu:%02lu",
           (unsigned long)days,
           (unsigned long)hours,
           (unsigned long)minutes,
           (unsigned long)seconds);
}

static String htmlEscape(const String &in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    char ch = in[i];
    if (ch == '&') out += F("&amp;");
    else if (ch == '<') out += F("&lt;");
    else if (ch == '>') out += F("&gt;");
    else if (ch == '"') out += F("&quot;");
    else out += ch;
  }
  return out;
}

static void appendHtmlHead(String &body, const char *title) {
  body += F("<!doctype html><html><head><meta charset='utf-8'>");
  body += F("<meta name='viewport' content='width=device-width,initial-scale=1,viewport-fit=cover'>");
  body += F("<title>");
  body += title;
  body += F("</title>");
  body += F("<style>");
  body += F("*{box-sizing:border-box}body{margin:0;padding:14px;background:#0b1012;color:#f4ead2;font-family:system-ui,-apple-system,Segoe UI,Roboto,Arial,sans-serif;line-height:1.35}");
  body += F(".wrap{width:min(760px,100%);margin:0 auto}.card{background:#11191c;border:1px solid #3f555d;border-radius:14px;padding:16px;margin:12px 0;box-shadow:0 2px 10px rgba(0,0,0,.25)}");
  body += F("h1{font-size:clamp(26px,8vw,42px);line-height:1;margin:6px 0 4px;letter-spacing:.03em}h2{font-size:clamp(18px,5vw,24px);margin:0 0 12px}.muted{color:#a9b5b8}.ok{color:#a8ffbc}.bad{color:#ffb0a8}");
  body += F(".grid{display:grid;grid-template-columns:1fr 1fr;gap:10px}.item{border:1px solid #2e4148;border-radius:10px;padding:10px;background:#0d1417;min-width:0}.k{font-size:12px;text-transform:uppercase;letter-spacing:.08em;color:#8fa0a5}.v{font-size:18px;overflow-wrap:anywhere;margin-top:3px}");
  body += F("a{color:#9fe8ff;text-decoration:none}.nav{display:flex;gap:8px;flex-wrap:wrap;margin-top:14px}.nav a,button{border:1px solid #56717a;border-radius:10px;background:#18262a;color:#f4ead2;padding:11px 14px;font:inherit}.nav a{display:inline-block}button{cursor:pointer}");
  body += F("label.switch{display:flex;align-items:center;gap:12px;font-size:22px;padding:12px;border:1px solid #2e4148;border-radius:10px;background:#0d1417}.field{display:grid;gap:8px;margin:14px 0}.field span,.textField span{font-size:13px;text-transform:uppercase;letter-spacing:.08em;color:#8fa0a5}input[type=checkbox]{width:28px;height:28px}.rangeRow{display:grid;grid-template-columns:1fr auto;gap:12px;align-items:center}input[type=range]{width:100%;accent-color:#9fe8ff}output{min-width:86px;text-align:right;font-size:22px;color:#f4ead2}.note{font-size:14px;color:#a9b5b8}");
  body += F(".tabs{display:flex;gap:8px;flex-wrap:wrap;margin:14px 0}.tabs a{border:1px solid #56717a;border-radius:10px;background:#18262a;color:#f4ead2;padding:10px 12px}.rows{display:grid;gap:10px}.textField{display:grid;gap:6px}.textField input{width:100%;border:1px solid #2e4148;border-radius:10px;background:#0d1417;color:#f4ead2;font:inherit;font-size:20px;padding:12px;text-transform:uppercase;letter-spacing:.04em}.countHint{font-size:12px;color:#8fa0a5;text-align:right}");
  body += F("@media(max-width:520px){body{padding:10px}.card{padding:14px;border-radius:12px}.grid{grid-template-columns:1fr}.nav{display:grid;grid-template-columns:1fr;gap:10px}.nav a,button{width:100%;text-align:center}.v{font-size:17px}}");
  body += F("@media(orientation:landscape) and (max-height:500px){body{padding:8px}.card{margin:8px 0;padding:12px}h1{font-size:28px}.grid{grid-template-columns:repeat(3,1fr)}}");
  body += F("</style></head><body><main class='wrap'>");
}

static void appendNav(String &body) {
  body += F("<nav class='nav'><a href='/'>Status</a><a href='/admin'>Admin</a><a href='/timetable'>Timetable</a><a href='/ping'>Ping</a></nav>");
}

static void appendHtmlEnd(String &body) {
  body += F("</main></body></html>");
}

static void appendStatusGrid(String &body) {
  char timeBuf[16];
  char dateBuf[16];
  char uptimeBuf[24];
  formatTime(timeBuf, sizeof(timeBuf));
  formatDate(dateBuf, sizeof(dateBuf));
  formatUptime(uptimeBuf, sizeof(uptimeBuf));

  body += F("<div class='grid'>");
  body += F("<div class='item'><div class='k'>IP</div><div class='v'>");
  body += WiFi.localIP().toString();
  body += F("</div></div>");
  body += F("<div class='item'><div class='k'>RSSI</div><div class='v'>");
  body += String(WiFi.RSSI());
  body += F(" dBm</div></div>");
  body += F("<div class='item'><div class='k'>Time</div><div class='v'>");
  body += timeBuf;
  body += F("</div></div>");
  body += F("<div class='item'><div class='k'>Date</div><div class='v'>");
  body += dateBuf;
  body += F("</div></div>");
  body += F("<div class='item'><div class='k'>Timezone</div><div class='v'>Latvia EET/EEST</div></div>");
  body += F("<div class='item'><div class='k'>Uptime</div><div class='v'>");
  body += uptimeBuf;
  body += F("</div></div>");
  body += F("<div class='item'><div class='k'>Sound</div><div class='v ");
  body += soundEnabled ? F("ok'>ON") : F("bad'>OFF");
  body += F("</div></div>");
  body += F("<div class='item'><div class='k'>Volume</div><div class='v'>");
  body += String(runtimeSoundVolumePercent);
  body += F(" %</div></div>");
  body += F("<div class='item'><div class='k'>Brightness</div><div class='v'>");
  body += String(runtimeScreenBrightnessPercent);
  body += F(" %</div></div>");
  body += F("<div class='item'><div class='k'>Custom page</div><div class='v " );
  body += customPageEnabled ? F("ok'>ON") : F("bad'>OFF");
  body += F("</div></div>");
  body += F("</div>");
}


static void appendDepartureGrid(String &body) {
  body += F("<div class='grid'>");
  for (int i = 0; i < DEPARTURE_COUNT; ++i) {
    body += F("<div class='item'><div class='k'>Departure ");
    body += String(i + 1);
    body += F("</div><div class='v'>");
    body += htmlEscape(String(departures[i].destination));
    body += F(" ");
    body += departures[i].timeText;
    body += F("</div><div class='k'>Platform ");
    body += String(departures[i].platform);
    body += (departures[i].towardRiga ? F(" toward RĪGA") : F(" toward SKULTE"));
    body += F("</div></div>");
  }
  body += F("</div>");
}

static void handleRoot() {
  String body;
  body.reserve(3200);
  appendHtmlHead(body, "Jaungauja Status");
  body += F("<section class='card'><h1>JAUNGAUJA</h1><p class='muted'>Flipboard status. Firmware: v18 custom page fix3</p>");
  appendStatusGrid(body);
  appendNav(body);
  body += F("<p class='note'>Baked route-aware timetable stored on the device. Admin controls are RAM-only and reset after reboot.</p></section>");
  appendHtmlEnd(body);
  webServer.send(200, "text/html; charset=utf-8", body);
}


static uint32_t clampTimingValue(long value, uint32_t minValue, uint32_t maxValue, uint32_t fallback);
static uint8_t clampVolumeValue(long value);

static void handleAdmin() {
  String body;
  body.reserve(7600);
  appendHtmlHead(body, "Jaungauja Admin");
  body += F("<section class='card'><h1>JAUNGAUJA</h1><p class='muted'>Admin. Firmware: v18 custom page fix3</p>");
  body += F("<div class='tabs'><a href='#controls'>Controls</a><a href='#custom'>Custom page</a><a href='#status'>Status</a></div>");
  body += F("<h2 id='controls'>Controls</h2>");
  body += F("<form action='/controls' method='get'>");
  body += F("<label class='switch'><input type='checkbox' name='enabled' value='1' ");
  if (soundEnabled) body += F("checked");
  body += F("> <span>Sound enabled</span></label>");
  body += F("<label class='field'><span>Sound volume</span><div class='rangeRow'><input type='range' name='volume' min='0' max='100' step='5' value='");
  body += String(runtimeSoundVolumePercent);
  body += F("' oninput=\"volumeVal.value=this.value+' %'\"><output id='volumeVal'>");
  body += String(runtimeSoundVolumePercent);
  body += F(" %</output></div></label>");
  body += F("<label class='field'><span>Screen brightness</span><div class='rangeRow'><input type='range' name='brightness' min='10' max='100' step='5' value='");
  body += String(runtimeScreenBrightnessPercent);
  body += F("' oninput=\"brightVal.value=this.value+' %'\"><output id='brightVal'>");
  body += String(runtimeScreenBrightnessPercent);
  body += F(" %</output></div></label>");
  body += F("<label class='field'><span>Flip frame delay, ms</span><div class='rangeRow'><input type='range' name='frame_ms' min='20' max='120' step='5' value='");
  body += String(runtimeFrameDelayMs);
  body += F("' oninput=\"frameVal.value=this.value+' ms'\"><output id='frameVal'>");
  body += String(runtimeFrameDelayMs);
  body += F(" ms</output></div></label>");
  body += F("<label class='field'><span>Board display hold, ms</span><div class='rangeRow'><input type='range' name='page_ms' min='1000' max='15000' step='500' value='");
  body += String(runtimePageDelayMs);
  body += F("' oninput=\"pageVal.value=this.value+' ms'\"><output id='pageVal'>");
  body += String(runtimePageDelayMs);
  body += F(" ms</output></div></label>");
  body += F("<button type='submit'>Apply controls</button>");
  body += F("</form>");
  body += F("<p class='note'>Sound starts OFF after every boot. Volume, brightness, and timing changes apply immediately and are not persisted.</p>");
  body += F("</section>");

  body += F("<section class='card' id='custom'><h2>Custom page</h2>");
  body += F("<form action='/custom' method='post'>");
  body += F("<label class='switch'><input type='checkbox' name='custom_enabled' value='1' ");
  if (customPageEnabled) body += F("checked");
  body += F("> <span>Display this page instead of timetable</span></label>");
  body += F("<div class='rows'>");
  for (int r = 0; r < BOARD_ROWS; ++r) {
    body += F("<label class='textField'><span>Row ");
    body += String(r + 1);
    body += F("</span><input type='text' name='r");
    body += String(r + 1);
    body += F("' maxlength='12' value=\"");
    body += htmlEscape(String(customPageLines[r]));
    body += F("\"></label>");
  }
  body += F("</div><div class='countHint'>12 tiles per row</div>");
  body += F("<button type='submit'>Save custom page</button>");
  body += F("</form>");
  body += F("<p class='note'>Saved to NVS and retained after restart. If enabled, the board stops cycling and shows only this six-row page.</p>");
  body += F("</section><section class='card' id='status'><h2>Status</h2>");
  appendStatusGrid(body);
  appendNav(body);
  body += F("</section>");
  appendHtmlEnd(body);
  webServer.send(200, "text/html; charset=utf-8", body);
}

static void handleControls() {
  bool enabled = webServer.hasArg("enabled") && webServer.arg("enabled") == "1";
  setSoundEnabled(enabled);

  if (webServer.hasArg("volume")) {
    runtimeSoundVolumePercent = clampVolumeValue(webServer.arg("volume").toInt());
  }
  if (webServer.hasArg("brightness")) {
    setScreenBrightnessPercent(clampBrightnessValue(webServer.arg("brightness").toInt()));
  }
  if (webServer.hasArg("frame_ms")) {
    runtimeFrameDelayMs = (uint16_t)clampTimingValue(webServer.arg("frame_ms").toInt(), 20, 120, FRAME_DELAY_MS);
  }
  if (webServer.hasArg("page_ms")) {
    runtimePageDelayMs = clampTimingValue(webServer.arg("page_ms").toInt(), 1000, 15000, PAGE_DELAY_MS);
  }
  timingChangedThisSession = true;
  Serial.print("controls: sound=");
  Serial.print(soundEnabled ? "on" : "off");
  Serial.print(" volume=");
  Serial.print(runtimeSoundVolumePercent);
  Serial.print("% brightness=");
  Serial.print(runtimeScreenBrightnessPercent);
  Serial.print("% frame_ms=");
  Serial.print(runtimeFrameDelayMs);
  Serial.print(" page_ms=");
  Serial.println(runtimePageDelayMs);
  webServer.sendHeader("Location", "/admin", true);
  webServer.send(303, "text/plain", "Redirecting to /admin\n");
}



static void handleCustomPage() {
  customPageEnabled = webServer.hasArg("custom_enabled") && webServer.arg("custom_enabled") == "1";

  for (int r = 0; r < BOARD_ROWS; ++r) {
    String argName = String("r") + String(r + 1);
    if (webServer.hasArg(argName)) {
      copyLimitedBoardText(webServer.arg(argName), customPageLines[r]);
    }
  }

  syncCustomPageToRuntime();
  saveCustomPageConfig();
  customModeRefreshPending = true;

  Serial.print("custom page: ");
  Serial.println(customPageEnabled ? "enabled" : "disabled");

  webServer.sendHeader("Location", "/admin#custom", true);
  webServer.send(303, "text/plain", "Redirecting to /admin#custom\n");
}

static void handleSound() {
  bool enabled = webServer.hasArg("enabled") && webServer.arg("enabled") == "1";
  setSoundEnabled(enabled);
  webServer.sendHeader("Location", "/admin", true);
  webServer.send(303, "text/plain", "Redirecting to /admin\n");
}

static uint32_t clampTimingValue(long value, uint32_t minValue, uint32_t maxValue, uint32_t fallback) {
  if (value <= 0) return fallback;
  if ((uint32_t)value < minValue) return minValue;
  if ((uint32_t)value > maxValue) return maxValue;
  return (uint32_t)value;
}

static uint8_t clampVolumeValue(long value) {
  if (value < SOUND_VOLUME_MIN_PERCENT) return SOUND_VOLUME_MIN_PERCENT;
  if (value > SOUND_VOLUME_MAX_PERCENT) return SOUND_VOLUME_MAX_PERCENT;
  return (uint8_t)value;
}

static void handleTiming() {
  if (webServer.hasArg("frame_ms")) {
    runtimeFrameDelayMs = (uint16_t)clampTimingValue(webServer.arg("frame_ms").toInt(), 20, 120, FRAME_DELAY_MS);
  }
  if (webServer.hasArg("page_ms")) {
    runtimePageDelayMs = clampTimingValue(webServer.arg("page_ms").toInt(), 1000, 15000, PAGE_DELAY_MS);
  }
  timingChangedThisSession = true;
  Serial.print("timing: frame_ms=");
  Serial.print(runtimeFrameDelayMs);
  Serial.print(" page_ms=");
  Serial.println(runtimePageDelayMs);
  webServer.sendHeader("Location", "/admin", true);
  webServer.send(303, "text/plain", "Redirecting to /admin\n");
}

static void handleTimetable() {
  String body;
  body.reserve(6000);
  body += F("Jaungauja baked timetable JSON\n");
  body += F("Firmware: v18 custom page fix3\n");
  body += F("Status: ");
  body += timetableStatusLine;
  body += F("\nEntries: ");
  body += String(timetableEntryCount);
  body += F("\nStamp: ");
  body += timetableCacheStamp;
  body += F("\nRule: use /timetable.json if present, otherwise copy baked JSON from firmware. No download.\n");
  body += F("\nNext generated departures:\n");
  for (int i = 0; i < DEPARTURE_COUNT; ++i) {
    body += String(i + 1);
    body += F(". ");
    body += departures[i].timeText;
    body += F("  ");
    body += departures[i].destination;
    body += F("  platform ");
    body += String(departures[i].platform);
    body += departures[i].towardRiga ? F(" toward RIGA\n") : F(" toward SKULTE\n");
  }
  body += F("\nJSON preview:\n");

  if (mountTimetableFs() && SPIFFS.exists(TIMETABLE_CACHE_PATH)) {
    File f = SPIFFS.open(TIMETABLE_CACHE_PATH, FILE_READ);
    int lines = 0;
    while (f && f.available() && lines < 60) {
      String line = f.readStringUntil('\n');
      body += line;
      body += '\n';
      lines++;
    }
    if (f) f.close();
    if (lines >= 60) body += F("...\n");
  } else {
    body += F("cache file not available\n");
  }

  webServer.send(200, "text/plain; charset=utf-8", body);
}

static void handlePing() {
  webServer.send(200, "text/plain", "pong\n");
}

static void handleNotFound() {
  webServer.send(404, "text/plain", "Not found\nTry /, /admin, /custom, /controls, /timing, /status, /timetable, or /ping\n");
}

static void startWebServer() {
  if (webServerStarted) return;
  webServer.on("/", handleRoot);
  webServer.on("/status", handleRoot);
  webServer.on("/admin", handleAdmin);
  webServer.on("/controls", handleControls);
  webServer.on("/custom", HTTP_GET, handleCustomPage);
  webServer.on("/custom", HTTP_POST, handleCustomPage);
  webServer.on("/sound", handleSound);
  webServer.on("/timing", handleTiming);
  webServer.on("/timetable", handleTimetable);
  webServer.on("/ping", handlePing);
  webServer.onNotFound(handleNotFound);
  webServer.begin();
  webServerStarted = true;
  Serial.println("web: server started on port 80");
}

static void serviceWebServer() {
  if (webServerStarted) {
    webServer.handleClient();
  }
}

static void drawDiagnosticsBase() {
  gfx->fillScreen(rgb565(4, 8, 10));
  gfx->fillRect(0, 0, SCREEN_W, 8, RED);
  gfx->fillRect(0, 8, SCREEN_W, 8, GREEN);
  gfx->fillRect(0, 16, SCREEN_W, 8, BLUE);

  gfx->setTextColor(WHITE);
  gfx->setTextSize(2);
  gfx->setCursor(8, 36);
  gfx->println("JAUNGAUJA HW V17");

  gfx->setTextSize(1);
  gfx->setCursor(8, 60);
  gfx->println("Wi-Fi + NTP + baked timetable");
}

static void drawDiagnosticsStatus(const char *wifiLine, const char *ntpLine, const char *extraLine) {
  char timeBuf[16];
  char dateBuf[16];
  formatTime(timeBuf, sizeof(timeBuf));
  formatDate(dateBuf, sizeof(dateBuf));

  gfx->fillRect(0, 78, SCREEN_W, 140, rgb565(4, 8, 10));
  gfx->setTextColor(WHITE);

  gfx->setTextSize(1);
  gfx->setCursor(8, 84);
  gfx->print("Wi-Fi: ");
  gfx->println(wifiLine ? wifiLine : "-");

  gfx->setCursor(8, 102);
  gfx->print("NTP:   ");
  gfx->println(ntpLine ? ntpLine : "-");

  gfx->setCursor(8, 120);
  gfx->print("Info:  ");
  gfx->println(extraLine ? extraLine : "-");

  gfx->setTextSize(3);
  gfx->setCursor(8, 150);
  gfx->println(timeBuf);

  gfx->setTextSize(1);
  gfx->setCursor(8, 184);
  gfx->print("Latvia time  ");
  gfx->println(dateBuf);
}

static void runBootDiagnosticsAndTimeSync() {
  drawDiagnosticsBase();
  drawDiagnosticsStatus("starting", "waiting", "boot diagnostic");

  if (!wifiIsConfigured()) {
    Serial.println("wifi: SSID not configured, skipping NTP");
    uint32_t holdStart = millis();
    while (millis() - holdStart < DIAG_HOLD_AFTER_TIME_MS) {
      drawDiagnosticsStatus("not configured", "skipped", "edit WIFI_SSID first");
      serviceWebServer();
      delay(DIAG_UPDATE_MS);
    }
    return;
  }

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);

  IPAddress localIp(STATIC_IP_A, STATIC_IP_B, STATIC_IP_C, STATIC_IP_D);
  IPAddress gateway(GATEWAY_IP_A, GATEWAY_IP_B, GATEWAY_IP_C, GATEWAY_IP_D);
  IPAddress subnet(SUBNET_IP_A, SUBNET_IP_B, SUBNET_IP_C, SUBNET_IP_D);
  IPAddress dns1(DNS1_IP_A, DNS1_IP_B, DNS1_IP_C, DNS1_IP_D);
  IPAddress dns2(DNS2_IP_A, DNS2_IP_B, DNS2_IP_C, DNS2_IP_D);
  if (!WiFi.config(localIp, gateway, subnet, dns1, dns2)) {
    Serial.println("wifi: static IP config failed, trying DHCP fallback");
  }

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.print("wifi: connecting to ");
  Serial.println(WIFI_SSID);

  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < WIFI_CONNECT_TIMEOUT_MS) {
    char info[48];
    snprintf(info, sizeof(info), "%lu ms", (unsigned long)(millis() - start));
    drawDiagnosticsStatus("connecting", "waiting", info);
    serviceWebServer();
    delay(DIAG_UPDATE_MS);
  }

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("wifi: connect timeout, proceeding without time");
    uint32_t holdStart = millis();
    while (millis() - holdStart < DIAG_HOLD_AFTER_TIME_MS) {
      drawDiagnosticsStatus("failed", "skipped", "normal mode soon");
      serviceWebServer();
      delay(DIAG_UPDATE_MS);
    }
    return;
  }

  IPAddress ip = WiFi.localIP();
  char ipLine[24];
  snprintf(ipLine, sizeof(ipLine), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
  strncpy(lastWifiIpLine, ipLine, sizeof(lastWifiIpLine));
  lastWifiIpLine[sizeof(lastWifiIpLine) - 1] = '\0';
  Serial.print("wifi: connected, IP ");
  Serial.println(ipLine);

  startWebServer();

  configTzTime(TIMEZONE_INFO, NTP_SERVER_1, NTP_SERVER_2);
  Serial.println("ntp: waiting for time sync");

  bool synced = false;
  start = millis();
  while (millis() - start < NTP_SYNC_TIMEOUT_MS) {
    struct tm info;
    if (readLocalTime(&info) && info.tm_year >= (2024 - 1900)) {
      synced = true;
      break;
    }
    drawDiagnosticsStatus(ipLine, "syncing", "waiting for time");
    serviceWebServer();
    delay(DIAG_UPDATE_MS);
  }

  if (synced) {
    Serial.println("ntp: time synced");
    uint32_t holdStart = millis();
    while (millis() - holdStart < DIAG_HOLD_AFTER_TIME_MS) {
      drawDiagnosticsStatus(ipLine, "synced", "holding 10 seconds");
      serviceWebServer();
      delay(DIAG_UPDATE_MS);
    }
  } else {
    Serial.println("ntp: sync timeout, proceeding without verified time");
    uint32_t holdStart = millis();
    while (millis() - holdStart < DIAG_HOLD_AFTER_TIME_MS) {
      drawDiagnosticsStatus(ipLine, "timeout", "normal mode soon");
      serviceWebServer();
      delay(DIAG_UPDATE_MS);
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);

  initBacklight();

  Serial.println("Jaungauja flipboard hardware v18 custom page fix3 start");
  randomSeed((uint32_t)esp_random() ^ micros());
  initSound();

  if (!gfx->begin()) {
    Serial.println("gfx->begin() failed");
    return;
  }

  #if BOOT_DIAGNOSTICS
  runBootDiagnosticsAndTimeSync();
#endif

  prepareTimetableCache();
  loadCustomPageConfig();
  gfx->fillScreen(rgb565(4, 8, 10));

  fillGridWithSpaces(currentGrid);
  drawCurrentGridFull();

  if (customPageEnabled) {
    showCustomPage();
    return;
  }

  // Calm boot title page after the noisy system check, then the first timetable batch.
  showIntermissionAndHold();

  generateDepartures();
  currentDisplaySlot = 0;
  animateToPage(pageIndexForDisplaySlot(currentDisplaySlot));
}

void loop() {
  serviceWebServer();

  if (customModeRefreshPending) {
    customModeRefreshPending = false;
    if (customPageEnabled) {
      showCustomPage();
    } else {
      showIntermissionAndHold();
      generateDepartures();
      currentDisplaySlot = 0;
      animateToPage(pageIndexForDisplaySlot(currentDisplaySlot));
    }
    return;
  }

  if (customPageEnabled) {
    delay(20);
    return;
  }

  uint32_t now = millis();
  if (now - lastPageChange >= runtimePageDelayMs) {
    int nextSlot = currentDisplaySlot + 1;

    if (nextSlot >= DISPLAY_SLOT_COUNT) {
      // End of batch: title/intermission page, then advance to the next three timetable rows.
      showIntermissionAndHold();
      advanceTimetableCursorByBatch();
      generateDepartures();
      currentDisplaySlot = 0;
      animateToPage(pageIndexForDisplaySlot(currentDisplaySlot));
      return;
    }

    currentDisplaySlot = nextSlot;
    animateToPage(pageIndexForDisplaySlot(currentDisplaySlot));
  }
}
