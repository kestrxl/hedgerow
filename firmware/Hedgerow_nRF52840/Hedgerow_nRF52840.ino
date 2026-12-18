/*
 * Hedgerow: Proximity-Gated Multi-Tap Password Switch
 * Target: Seeed Studio XIAO nRF52840 (same board as the MMC LipSync)
 * Board package: "Seeed nRF52 Boards" (NOT the "mbed-enabled" one)
 *
 * Based on the Makers Making Change Shrub Hub (Neil Squire Society, GPL-3.0)
 * https://github.com/makersmakingchange/Shrub-Hub
 *
 * License: GNU General Public License v3.0 or later
 *
 * Behaviour summary
 *   - Appears to the computer as a USB keyboard plus a serial port (for the configurator).
 *   - Tap the switch 1-8 times to type password/macro slot 1-8.
 *   - Switch presses are ignored unless the bound Bluetooth fob is close (RSSI gate).
 *   - When the fob leaves the zone, the hub sends the OS lock shortcut.
 *   - Passwords can be written from the configurator but never read back.
 *
 * Switch gestures (work in or out of range):
 *   1-8 taps            type that slot (only when the fob is in range)
 *   hold 2 s            cancel, LED steady red, nothing is typed
 *   hold 10 s           config mode, LED steady green until config is finished
 *   tap, then hold 10 s restart the hub, LED steady yellow (use if the fob is not picked up again)
 *
 * Serial test switch (SERIAL_TEST_SWITCH, for testing without a switch plugged in):
 *   Send a line of backslashes over USB serial. Each \ is one press of the switch.
 *   A number at the end holds the last press for that many seconds (1-15).
 *     \        1 tap              \\\      3 taps
 *     \2       hold 2 s (cancel)  \10     hold 10 s (config)   \\10  tap, then hold 10 s (restart)
 */

#include <Arduino.h>
#include <bluefruit.h>
#include <Adafruit_TinyUSB.h>
#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
#include "flash/flash_nrf5x.h"

using namespace Adafruit_LittleFS_Namespace;

#define FW_VERSION "0.3.1"

// ---------------------------------------------------------------------------
// Hardware
// ---------------------------------------------------------------------------
#define SWITCH_PIN D0           // Switch between D0 and GND (3.5 mm jack tip/sleeve)

// Test mode: backslashes sent over USB serial act as switch presses (see top of file).
// Set to false for everyday use: while on, software on the computer can press the switch.
#define SERIAL_TEST_SWITCH true
#define MAX_SLOTS 8
#define SLOT_LEN 128            // 127 characters + terminator per slot
#define FOB_ID_LEN 48

// Internal LittleFS region on the nRF52840 (from InternalFileSystem.cpp).
// Used to physically erase flash on a wipe, so deleted passwords cannot be recovered.
#define HR_FS_ADDR  0xED000
#define HR_FS_PAGES 7

// ---------------------------------------------------------------------------
// Fixed timing
// ---------------------------------------------------------------------------
const uint32_t ACTION_HOLD_MS      = 10000;    // hold this long = config, tap + hold = restart
const uint32_t CONFIG_TIMEOUT_MS   = 600000;   // config mode ends after 10 min without serial commands
const uint32_t FOB_REPORT_MS       = 500;      // live fob signal report rate in config mode
const int      RSSI_HYSTERESIS     = 6;        // dB below threshold allowed once already in range
const uint32_t RSSI_RESET_GAP_MS   = 5000;     // restart smoothing if fob unheard this long
const uint32_t HID_WAIT_MS         = 250;      // give up on a keystroke after this long

// ---------------------------------------------------------------------------
// USB HID keyboard
// ---------------------------------------------------------------------------
uint8_t const desc_hid_report[] = { TUD_HID_REPORT_DESC_KEYBOARD() };
Adafruit_USBD_HID usb_hid;

// ---------------------------------------------------------------------------
// Persistent data
// ---------------------------------------------------------------------------
#define CFG_MAGIC   0x48524347UL  // "HRCG"
#define CFG_VERSION 3

struct HubConfig {
  uint32_t magic;
  uint16_t version;
  char     fobId[FOB_ID_LEN];   // "MAC:<address>", "IB:<uuid32hex>:<major>:<minor>" or "NAME:<name>"; empty = unbound
  int32_t  rssiThreshold;       // dBm, closer = higher (less negative)
  uint32_t debounceMs;
  uint32_t tapGapMs;
  uint32_t cancelHoldMs;
  uint32_t typeDelayMs;
  uint32_t autoLockDelayMs;
  uint8_t  ledOnWhenIdle;
  uint32_t idleColour;
  uint32_t cancelColour;
  uint32_t outOfRangeColour;
  uint8_t  osType;              // 0 = Windows/Linux/ChromeOS (Win+L), 1 = macOS (Ctrl+Cmd+Q), 2 = no lock key
  uint32_t slotColours[MAX_SLOTS];
};

struct HubSecrets {
  char slots[MAX_SLOTS][SLOT_LEN];
};

HubConfig  cfg;
HubSecrets secrets;

const char* CFG_FILE = "/hedgerow_cfg.bin";
const char* SEC_FILE = "/hedgerow_sec.bin";

// What a press ended as
enum PressResult { PRESS_TAP, PRESS_CANCEL, PRESS_CONFIG, PRESS_RESTART };

// ---------------------------------------------------------------------------
// Runtime state (some written from the BLE callback, hence volatile)
// ---------------------------------------------------------------------------
volatile bool     userInRange   = false;
volatile uint32_t lastInZoneMs  = 0;
volatile uint32_t lastHeardMs   = 0;
volatile int      fobRssiAvg    = -127;
bool     pcAutoLocked  = false;
bool     configMode    = false;
uint32_t lastSerialMs  = 0;
uint32_t lastFobReport = 0;

// Scan results are queued by the BLE callback and printed from loop(),
// so Serial is only ever used from one task.
struct ScanEntry {
  char mac[18];
  char ib[FOB_ID_LEN];
  char name[24];
  int8_t rssi;
};
#define SCANQ_LEN 8
ScanEntry scanQ[SCANQ_LEN];
volatile uint8_t scanHead = 0, scanTail = 0;

// Throttle: print each device at most once every 2 s
#define SEEN_LEN 24
uint8_t  seenAddr[SEEN_LEN][6];
uint32_t seenMs[SEEN_LEN];
uint8_t  seenNext = 0;

// ---------------------------------------------------------------------------
// LED (XIAO onboard RGB is common anode: LOW = on)
// ---------------------------------------------------------------------------
#define CONFIG_COLOUR  0x003C00   // steady green
#define RESTART_COLOUR 0x3C3C00   // steady yellow

void setLed(uint32_t c) {
  analogWrite(LED_RED,   255 - ((c >> 16) & 0xFF));
  analogWrite(LED_GREEN, 255 - ((c >> 8) & 0xFF));
  analogWrite(LED_BLUE,  255 - (c & 0xFF));
}

uint32_t getIdleLed() {
  if (configMode) return CONFIG_COLOUR;
  if (!userInRange) return cfg.outOfRangeColour;
  return cfg.ledOnWhenIdle ? cfg.idleColour : 0x000000;
}

// ---------------------------------------------------------------------------
// Storage
// ---------------------------------------------------------------------------
void setDefaultConfig() {
  memset(&cfg, 0, sizeof(cfg));
  cfg.magic = CFG_MAGIC;
  cfg.version = CFG_VERSION;
  cfg.rssiThreshold = -62;
  cfg.debounceMs = 50;
  cfg.tapGapMs = 400;
  cfg.cancelHoldMs = 2000;
  cfg.typeDelayMs = 80;
  cfg.autoLockDelayMs = 8000;
  cfg.ledOnWhenIdle = 0;
  cfg.idleColour = 0x0A0A0A;
  cfg.cancelColour = 0x500000;
  cfg.outOfRangeColour = 0x280A00;
  cfg.osType = 0;
  const uint32_t defaults[MAX_SLOTS] = {
    0x003C00, 0x000050, 0x3C3C00, 0x320064,
    0x003C3C, 0x782800, 0x500028, 0x3C3C3C
  };
  memcpy(cfg.slotColours, defaults, sizeof(defaults));
}

bool writeFile(const char* path, const void* data, size_t len) {
  InternalFS.remove(path);
  File f(InternalFS);
  if (!f.open(path, FILE_O_WRITE)) return false;
  size_t n = f.write((const uint8_t*)data, len);
  f.close();
  return n == len;
}

bool readFile(const char* path, void* data, size_t len) {
  File f(InternalFS);
  if (!f.open(path, FILE_O_READ)) return false;
  bool ok = (f.size() == len) && (f.read((uint8_t*)data, len) == (int)len);
  f.close();
  return ok;
}

void saveConfig()  { writeFile(CFG_FILE, &cfg, sizeof(cfg)); }
void saveSecrets() { writeFile(SEC_FILE, &secrets, sizeof(secrets)); }

void loadAllData() {
  setDefaultConfig();
  memset(&secrets, 0, sizeof(secrets));

  HubConfig tmp;
  if (readFile(CFG_FILE, &tmp, sizeof(tmp)) && tmp.magic == CFG_MAGIC && tmp.version == CFG_VERSION) {
    cfg = tmp;
    cfg.fobId[FOB_ID_LEN - 1] = '\0';
  }
  if (!readFile(SEC_FILE, &secrets, sizeof(secrets))) {
    memset(&secrets, 0, sizeof(secrets));
  }
  for (int i = 0; i < MAX_SLOTS; i++) secrets.slots[i][SLOT_LEN - 1] = '\0';
}

// Physically erase the whole internal filesystem, then put the settings back.
// Deleting a LittleFS file only unlinks it, the old bytes stay in flash until reused.
void wipeAllCredentials() {
  memset(&secrets, 0, sizeof(secrets));
  InternalFS.end();
  flash_nrf5x_flush();
  for (uint32_t p = 0; p < HR_FS_PAGES; p++) {
    flash_nrf5x_erase(HR_FS_ADDR + p * FLASH_NRF52_PAGE_SIZE);
  }
  InternalFS.begin();   // finds blank flash, formats and mounts
  saveConfig();
  Serial.println("STATUS:ALL_PASSWORDS_WIPED");
}

// ---------------------------------------------------------------------------
// BLE scanning and proximity
// ---------------------------------------------------------------------------
void formatMac(const uint8_t* a, char* out) {
  sprintf(out, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
}

// iBeacon: manufacturer data 4C 00 02 15 <uuid 16> <major 2> <minor 2> <tx 1>
bool parseIBeacon(ble_gap_evt_adv_report_t* report, char* out) {
  uint8_t m[32];
  uint8_t len = Bluefruit.Scanner.parseReportByType(report, BLE_GAP_AD_TYPE_MANUFACTURER_SPECIFIC_DATA, m, sizeof(m));
  if (len < 25 || m[0] != 0x4C || m[1] != 0x00 || m[2] != 0x02 || m[3] != 0x15) return false;
  char* p = out;
  p += sprintf(p, "IB:");
  for (int i = 0; i < 16; i++) p += sprintf(p, "%02X", m[4 + i]);
  sprintf(p, ":%u:%u", (unsigned)((m[20] << 8) | m[21]), (unsigned)((m[22] << 8) | m[23]));
  return true;
}

// Advertised device name, compared ignoring case (for phones, whose address keeps changing)
bool nameMatches(ble_gap_evt_adv_report_t* report, const char* want) {
  char name[32] = "";
  if (!Bluefruit.Scanner.parseReportByType(report, BLE_GAP_AD_TYPE_COMPLETE_LOCAL_NAME, (uint8_t*)name, sizeof(name) - 1)) {
    Bluefruit.Scanner.parseReportByType(report, BLE_GAP_AD_TYPE_SHORT_LOCAL_NAME, (uint8_t*)name, sizeof(name) - 1);
  }
  return name[0] != '\0' && strcasecmp(name, want) == 0;
}

bool recentlyPrinted(const uint8_t* addr, uint32_t now) {
  for (int i = 0; i < SEEN_LEN; i++) {
    if (memcmp(seenAddr[i], addr, 6) == 0) {
      if (now - seenMs[i] < 2000) return true;
      seenMs[i] = now;
      return false;
    }
  }
  memcpy(seenAddr[seenNext], addr, 6);
  seenMs[seenNext] = now;
  seenNext = (seenNext + 1) % SEEN_LEN;
  return false;
}

void scanCallback(ble_gap_evt_adv_report_t* report) {
  uint32_t now = millis();
  char mac[18];
  char ib[FOB_ID_LEN] = "";
  formatMac(report->peer_addr.addr, mac);
  bool isIb = parseIBeacon(report, ib);

  // Proximity tracking always runs, including in config mode
  if (cfg.fobId[0] != '\0') {
    bool match = (strncmp(cfg.fobId, "MAC:", 4) == 0 && strcmp(cfg.fobId + 4, mac) == 0) ||
                 (isIb && strcmp(cfg.fobId, ib) == 0) ||
                 (strncmp(cfg.fobId, "NAME:", 5) == 0 && nameMatches(report, cfg.fobId + 5));
    if (match) {
      int r = report->rssi;
      if (now - lastHeardMs > RSSI_RESET_GAP_MS) fobRssiAvg = r;
      else fobRssiAvg = (fobRssiAvg * 3 + r) / 4;   // smooth out single-packet noise
      lastHeardMs = now;
      int needed = userInRange ? cfg.rssiThreshold - RSSI_HYSTERESIS : cfg.rssiThreshold;
      if (fobRssiAvg >= needed) {
        lastInZoneMs = now;
        userInRange = true;
      }
    }
  }

  // Device list for the configurator
  if (configMode && report->rssi > -90 && !recentlyPrinted(report->peer_addr.addr, now)) {
    uint8_t next = (scanHead + 1) % SCANQ_LEN;
    if (next != scanTail) {
      ScanEntry& e = scanQ[scanHead];
      strcpy(e.mac, mac);
      strcpy(e.ib, ib);
      memset(e.name, 0, sizeof(e.name));
      if (!Bluefruit.Scanner.parseReportByType(report, BLE_GAP_AD_TYPE_COMPLETE_LOCAL_NAME, (uint8_t*)e.name, sizeof(e.name) - 1)) {
        Bluefruit.Scanner.parseReportByType(report, BLE_GAP_AD_TYPE_SHORT_LOCAL_NAME, (uint8_t*)e.name, sizeof(e.name) - 1);
      }
      for (char* c = e.name; *c; c++) if (*c == '|' || *c < 32) *c = ' ';
      e.rssi = report->rssi;
      scanHead = next;
    }
  }

  Bluefruit.Scanner.resume();
}

void flushScanQueue() {
  while (scanTail != scanHead) {
    ScanEntry& e = scanQ[scanTail];
    Serial.printf("SCAN:%s|%s|%s|%d\n", e.mac, e.ib, e.name, e.rssi);
    scanTail = (scanTail + 1) % SCANQ_LEN;
  }
}

// ---------------------------------------------------------------------------
// USB keyboard output
// ---------------------------------------------------------------------------
bool waitHidReady() {
  uint32_t start = millis();
  while (!usb_hid.ready()) {
    if (millis() - start > HID_WAIT_MS) return false;
    delay(1);
  }
  return true;
}

bool wakeHostIfNeeded() {
  if (!TinyUSBDevice.mounted()) return false;
  if (TinyUSBDevice.suspended()) {
    TinyUSBDevice.remoteWakeup();
    uint32_t start = millis();
    while (TinyUSBDevice.suspended() && millis() - start < 2000) delay(10);
    delay(300);
  }
  return !TinyUSBDevice.suspended();
}

bool sendKeyPress(uint8_t modifier, uint8_t keycode) {
  uint8_t keycodes[6] = { keycode, 0, 0, 0, 0, 0 };
  if (!waitHidReady()) return false;
  usb_hid.keyboardReport(0, modifier, keycodes);
  delay(10);
  if (!waitHidReady()) return false;
  usb_hid.keyboardRelease(0);
  return true;
}

static const uint8_t asciiToHid[128][2] = { HID_ASCII_TO_KEYCODE };

bool typeAsciiChar(char c) {
  uint8_t idx = (uint8_t)c;
  if (idx >= 128 || asciiToHid[idx][1] == 0) return true;   // skip characters a US keyboard cannot type
  uint8_t modifier = asciiToHid[idx][0] ? KEYBOARD_MODIFIER_LEFTSHIFT : 0;
  return sendKeyPress(modifier, asciiToHid[idx][1]);
}

void triggerOSLock() {
  if (cfg.osType == 2 || !TinyUSBDevice.mounted() || TinyUSBDevice.suspended()) return;
  if (cfg.osType == 0) sendKeyPress(KEYBOARD_MODIFIER_LEFTGUI, HID_KEY_L);
  else                 sendKeyPress(KEYBOARD_MODIFIER_LEFTCTRL | KEYBOARD_MODIFIER_LEFTGUI, HID_KEY_Q);
}

#if SERIAL_TEST_SWITCH
// Pretend presses from the serial test switch, as time windows (start/end in millis)
#define VPRESS_MAX 9
uint32_t vpStart[VPRESS_MAX], vpEnd[VPRESS_MAX];
int vpCount = 0;
#endif

// The real switch and the serial test switch both come through here,
// so every gesture (taps, cancel, config, restart, stop typing) works the same for both.
bool isPressed() {
  if (digitalRead(SWITCH_PIN) == LOW) return true;
#if SERIAL_TEST_SWITCH
  uint32_t now = millis();
  for (int i = 0; i < vpCount; i++) {
    if ((int32_t)(now - vpStart[i]) >= 0 && (int32_t)(now - vpEnd[i]) < 0) return true;
  }
#endif
  return false;
}

// Pause that can be interrupted by a switch press (cancel typing)
bool interruptibleDelay(uint32_t ms) {
  uint32_t start = millis();
  while (millis() - start < ms) {
    if (isPressed()) return false;
    delay(2);
  }
  return true;
}

// Types one slot. Tokens: {ENTER} {TAB} {WAIT:seconds}. Unknown {tokens} are typed literally.
// Pressing the switch while typing stops it.
void executeMacroSlot(int slot) {
  if (slot < 0 || slot >= MAX_SLOTS) return;
  const char* m = secrets.slots[slot];
  size_t len = strlen(m);
  if (len == 0) return;
  if (!wakeHostIfNeeded()) return;

  size_t i = 0;
  while (i < len) {
    if (!userInRange || isPressed()) break;
    if (m[i] == '{') {
      const char* close = strchr(m + i, '}');
      if (close) {
        size_t tlen = close - (m + i + 1);
        const char* t = m + i + 1;
        bool handled = true;
        bool ok = true;
        if (tlen == 5 && strncasecmp(t, "ENTER", 5) == 0)      ok = sendKeyPress(0, HID_KEY_ENTER);
        else if (tlen == 3 && strncasecmp(t, "TAB", 3) == 0)   ok = sendKeyPress(0, HID_KEY_TAB);
        else if (tlen > 5 && strncasecmp(t, "WAIT:", 5) == 0) {
          float secs = atof(t + 5);
          if (secs > 0 && secs <= 10.0f) ok = interruptibleDelay((uint32_t)(secs * 1000));
        }
        else handled = false;

        if (handled) {
          if (!ok) break;
          if (!interruptibleDelay(cfg.typeDelayMs)) break;
          i = (close - m) + 1;
          continue;
        }
      }
    }
    if (!typeAsciiChar(m[i])) break;
    if (!interruptibleDelay(cfg.typeDelayMs)) break;
    i++;
  }
  usb_hid.keyboardRelease(0);
}

// ---------------------------------------------------------------------------
// Switch handling
// ---------------------------------------------------------------------------
bool debouncedPress() {
  if (!isPressed()) return false;
  delay(cfg.debounceMs);
  return isPressed();
}

void enterConfigMode(const char* why) {
  configMode = true;
  lastSerialMs = millis();
  memset(seenAddr, 0, sizeof(seenAddr));
  Serial.printf("STATUS:CONFIG_ACTIVE:%s\n", why);
  setLed(CONFIG_COLOUR);
}

void exitConfigMode(const char* why) {
  configMode = false;
  Serial.printf("STATUS:CONFIG_EXITED:%s\n", why);
}

void restartHub(const char* why) {
  Serial.printf("STATUS:RESTARTING:%s\n", why);
  Serial.flush();
  delay(200);
  NVIC_SystemReset();
}

// Waits for the switch to be released. priorTaps = taps already made in this sequence.
//   short press                      -> PRESS_TAP
//   held past cancelHoldMs           -> PRESS_CANCEL  (steady cancel colour)
//   no prior taps, held ACTION_HOLD_MS -> PRESS_CONFIG  (steady green)
//   1 prior tap, held ACTION_HOLD_MS   -> PRESS_RESTART (steady yellow)
// The action colour shows as soon as the hold is long enough; the action happens on release.
PressResult waitForRelease(uint32_t tapColour, int priorTaps) {
  uint32_t pressStart = millis();
  setLed(tapColour);

  while (isPressed()) {
    uint32_t held = millis() - pressStart;
    if (held >= ACTION_HOLD_MS && priorTaps == 0)      setLed(CONFIG_COLOUR);
    else if (held >= ACTION_HOLD_MS && priorTaps == 1) setLed(RESTART_COLOUR);
    else if (held > cfg.cancelHoldMs)                  setLed(cfg.cancelColour);
    delay(10);
  }

  uint32_t held = millis() - pressStart;
  delay(cfg.debounceMs);
  if (held >= ACTION_HOLD_MS && priorTaps == 0) return PRESS_CONFIG;
  if (held >= ACTION_HOLD_MS && priorTaps == 1) return PRESS_RESTART;
  if (held > cfg.cancelHoldMs) {
    delay(400);                 // let the red be seen briefly after release
    return PRESS_CANCEL;
  }
  return PRESS_TAP;
}

#if SERIAL_TEST_SWITCH
// Turns a line like "\\\" (3 taps) or "\\10" (tap, then hold 10 s) into pretend presses.
// Returns false if the line is not a test switch command.
bool handleTestSwitch(const String& cmd) {
  int n = 0;
  while (n < (int)cmd.length() && cmd[n] == '\\') n++;
  if (n == 0) return false;

  String rest = cmd.substring(n);
  rest.trim();
  long holdS = 0;
  if (rest.length()) {
    holdS = rest.toInt();
    if (holdS < 1 || holdS > 15) { Serial.println("ERR:TEST_SWITCH_HOLD_1_TO_15_S"); return true; }
  }
  if (n > VPRESS_MAX) n = VPRESS_MAX;

  // A tap must outlast the debounce; the gap must be long enough to see the release
  // but shorter than tapGapMs so the taps count as one sequence.
  uint32_t tapMs = cfg.debounceMs + 100;
  uint32_t gapMs = max(cfg.tapGapMs / 2, cfg.debounceMs + 50);
  uint32_t t = millis() + 20;
  for (int i = 0; i < n; i++) {
    bool last = (i == n - 1);
    uint32_t len = (last && holdS) ? (uint32_t)holdS * 1000 + cfg.debounceMs + 200 : tapMs;
    vpStart[i] = t;
    vpEnd[i] = t + len;
    t += len + gapMs;
  }
  vpCount = n;
  Serial.printf("STATUS:TEST_SWITCH:%d_PRESS%s", n, n == 1 ? "" : "ES");
  if (holdS) Serial.printf(":LAST_HELD_%lds", holdS);
  Serial.println();
  return true;
}
#endif

// ---------------------------------------------------------------------------
// Serial protocol (used by configurator.html)
//
//   HELLO                          -> HELLO:HEDGEROW:<version>
//   ENTER_CONFIG / EXIT_CONFIG
//   GETCFG                         -> CFG:..., FOB:..., SLOTS:..., SCOL:...  (never passwords)
//   REBIND:<fobId>
//   SETSLOT:<n>:<colour>:<macro>   (empty macro clears the slot)
//   SETCOL:<n>:<colour>            (colour only, password untouched)
//   SETCFG:<11 comma separated values>
//   WIPE
//   RESTART                        (allowed any time, restarts the hub)
//   \ \\\ \10 ...                    test switch presses, allowed any time (SERIAL_TEST_SWITCH)
//
// All changes need config mode. Config mode can be entered with a 10 s switch hold,
// or from the computer only when no fob is bound yet or the bound fob is in range.
// ---------------------------------------------------------------------------
void sendConfig() {
  Serial.printf("CFG:%ld,%lu,%lu,%lu,%lu,%lu,%u,0x%06lX,0x%06lX,0x%06lX,%u\n",
                (long)cfg.rssiThreshold, cfg.debounceMs, cfg.tapGapMs, cfg.cancelHoldMs,
                cfg.typeDelayMs, cfg.autoLockDelayMs, cfg.ledOnWhenIdle,
                cfg.idleColour, cfg.cancelColour, cfg.outOfRangeColour, cfg.osType);
  Serial.printf("FOB:%s\n", cfg.fobId[0] ? cfg.fobId : "NONE");
  char flags[MAX_SLOTS + 1];
  for (int i = 0; i < MAX_SLOTS; i++) flags[i] = secrets.slots[i][0] ? '1' : '0';
  flags[MAX_SLOTS] = '\0';
  Serial.printf("SLOTS:%s\n", flags);
  for (int i = 0; i < MAX_SLOTS; i++) Serial.printf("SCOL:%d:0x%06lX\n", i, cfg.slotColours[i]);
}

long clampL(long v, long lo, long hi) { return v < lo ? lo : (v > hi ? hi : v); }

bool parseSlotAndColour(const String& args, int& slot, uint32_t& col, int& afterColour) {
  int c1 = args.indexOf(':');
  if (c1 < 0) return false;
  int c2 = args.indexOf(':', c1 + 1);
  slot = args.substring(0, c1).toInt();
  String colStr = (c2 < 0) ? args.substring(c1 + 1) : args.substring(c1 + 1, c2);
  col = strtoul(colStr.c_str(), NULL, 0) & 0xFFFFFF;
  afterColour = (c2 < 0) ? args.length() : c2 + 1;
  return slot >= 0 && slot < MAX_SLOTS;
}

void handleSerialCommands() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  if (cmd.length() == 0) return;
  lastSerialMs = millis();

  if (cmd == "HELLO") {
    Serial.println("HELLO:HEDGEROW:" FW_VERSION);
    return;
  }
  if (cmd == "RESTART") {
    restartHub("USB");
    return;
  }
#if SERIAL_TEST_SWITCH
  if (handleTestSwitch(cmd)) return;
#endif
  if (cmd == "ENTER_CONFIG") {
    if (configMode) { Serial.println("STATUS:CONFIG_ACTIVE:ALREADY"); return; }
    if (cfg.fobId[0] == '\0' || userInRange) enterConfigMode("USB");
    else Serial.println("ERR:FOB_NOT_IN_RANGE_HOLD_SWITCH_10S");
    return;
  }
  if (!configMode) { Serial.println("ERR:NOT_IN_CONFIG_MODE"); return; }

  if (cmd == "EXIT_CONFIG") {
    exitConfigMode("USB");
  }
  else if (cmd == "GETCFG") {
    sendConfig();
  }
  else if (cmd == "WIPE") {
    wipeAllCredentials();
    sendConfig();
  }
  else if (cmd.startsWith("REBIND:")) {
    String newId = cmd.substring(7);
    newId.toUpperCase();
    if (newId.length() == 0 || newId.length() >= FOB_ID_LEN ||
        !(newId.startsWith("MAC:") || newId.startsWith("IB:") || (newId.startsWith("NAME:") && newId.length() > 5))) {
      Serial.println("ERR:BAD_FOB_ID");
      return;
    }
    // Passwords survive only if the currently bound fob is present right now.
    // A lost-fob recovery (fob absent) always wipes them.
    bool keep = (cfg.fobId[0] != '\0') && userInRange;
    if (!keep) wipeAllCredentials();
    strncpy(cfg.fobId, newId.c_str(), FOB_ID_LEN - 1);
    cfg.fobId[FOB_ID_LEN - 1] = '\0';
    userInRange = false;
    lastHeardMs = 0;
    saveConfig();
    Serial.println(keep ? "STATUS:FOB_BOUND:PASSWORDS_KEPT" : "STATUS:FOB_BOUND:PASSWORDS_WIPED");
    sendConfig();
  }
  else if (cmd.startsWith("SETSLOT:") || cmd.startsWith("SETCOL:")) {
    bool isSlot = cmd.startsWith("SETSLOT:");
    String args = cmd.substring(isSlot ? 8 : 7);
    int slot, after;
    uint32_t col;
    if (!parseSlotAndColour(args, slot, col, after)) { Serial.println("ERR:BAD_SLOT"); return; }
    if (isSlot && cfg.fobId[0] == '\0') { Serial.println("ERR:BIND_FOB_FIRST"); return; }

    cfg.slotColours[slot] = col;
    saveConfig();
    if (isSlot) {
      String macro = args.substring(after);
      if (macro.length() > SLOT_LEN - 1) { Serial.println("ERR:TOO_LONG_MAX_127"); return; }
      memset(secrets.slots[slot], 0, SLOT_LEN);
      strncpy(secrets.slots[slot], macro.c_str(), SLOT_LEN - 1);
      saveSecrets();
      Serial.printf(macro.length() ? "STATUS:SLOT_%d_SAVED\n" : "STATUS:SLOT_%d_CLEARED\n", slot + 1);
    } else {
      Serial.printf("STATUS:SLOT_%d_COLOUR_SAVED\n", slot + 1);
    }
    sendConfig();
  }
  else if (cmd.startsWith("SETCFG:")) {
    String vals = cmd.substring(7);
    long p[11];
    int count = 0, pos = 0;
    while (count < 11) {
      int comma = vals.indexOf(',', pos);
      String part = (comma < 0) ? vals.substring(pos) : vals.substring(pos, comma);
      part.trim();
      if (part.length() == 0) break;
      p[count++] = strtol(part.c_str(), NULL, 0);
      if (comma < 0) break;
      pos = comma + 1;
    }
    if (count != 11) { Serial.println("ERR:SETCFG_NEEDS_11_VALUES"); return; }

    cfg.rssiThreshold    = clampL(p[0], -100, -30);
    cfg.debounceMs       = clampL(p[1], 5, 500);
    cfg.tapGapMs         = clampL(p[2], 150, 3000);
    cfg.cancelHoldMs     = clampL(p[3], 500, ACTION_HOLD_MS - 1000);
    cfg.typeDelayMs      = clampL(p[4], 5, 500);
    cfg.autoLockDelayMs  = clampL(p[5], 1000, 600000);
    cfg.ledOnWhenIdle    = (p[6] == 1);
    cfg.idleColour       = p[7] & 0xFFFFFF;
    cfg.cancelColour     = p[8] & 0xFFFFFF;
    cfg.outOfRangeColour = p[9] & 0xFFFFFF;
    cfg.osType           = clampL(p[10], 0, 2);
    saveConfig();
    Serial.println("STATUS:SETTINGS_SAVED");
    sendConfig();
  }
  else {
    Serial.println("ERR:UNKNOWN_COMMAND");
  }
}

// ---------------------------------------------------------------------------
// Setup and main loop
// ---------------------------------------------------------------------------
void setup() {
  pinMode(SWITCH_PIN, INPUT_PULLUP);
  pinMode(LED_RED, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_BLUE, OUTPUT);
  setLed(0);

  // USB keyboard. USB is already running before setup() on this core,
  // so re-attach to make the computer see the new keyboard interface.
  usb_hid.setPollInterval(2);
  usb_hid.setReportDescriptor(desc_hid_report, sizeof(desc_hid_report));
  usb_hid.setBootProtocol(HID_ITF_PROTOCOL_KEYBOARD);
  usb_hid.setStringDescriptor("Hedgerow Switch");
  usb_hid.begin();
  if (TinyUSBDevice.mounted()) {
    TinyUSBDevice.detach();
    delay(10);
    TinyUSBDevice.attach();
  }

  Serial.begin(115200);
  InternalFS.begin();
  loadAllData();
  setLed(getIdleLed());

  Bluefruit.begin(0, 1);
  Bluefruit.setTxPower(0);
  Bluefruit.Scanner.setRxCallback(scanCallback);
  Bluefruit.Scanner.restartOnDisconnect(true);
  Bluefruit.Scanner.setInterval(160, 80);   // every 100 ms, listen 50 ms
  Bluefruit.Scanner.useActiveScan(true);    // also get scan responses (device names)
  Bluefruit.Scanner.start(0);
}

void loop() {
  uint32_t now = millis();
  handleSerialCommands();

  if (configMode) {
    flushScanQueue();
    if (cfg.fobId[0] && now - lastFobReport >= FOB_REPORT_MS) {
      lastFobReport = now;
      bool heard = (now - lastHeardMs) < RSSI_RESET_GAP_MS && lastHeardMs != 0;
      Serial.printf("FOBRSSI:%d|%d\n", heard ? (int)fobRssiAvg : -127, userInRange ? 1 : 0);
    }
    if (now - lastSerialMs > CONFIG_TIMEOUT_MS) exitConfigMode("TIMEOUT");
  }

  // Leaving the zone: lock once after the grace delay
  if (userInRange && (now - lastInZoneMs > cfg.autoLockDelayMs)) {
    userInRange = false;
    if (!pcAutoLocked && !configMode && cfg.fobId[0]) {
      triggerOSLock();
      pcAutoLocked = true;
    }
  }
  if (userInRange) pcAutoLocked = false;

  setLed(getIdleLed());

  if (!debouncedPress()) { delay(5); return; }

  // Collect a tap sequence. Gestures work in or out of range so a lost fob or a
  // missed beacon can always be recovered from the switch.
  bool canType = userInRange && !configMode;
  auto tapColour = [&](int n) -> uint32_t {
    if (configMode) return CONFIG_COLOUR;
    if (!canType) return cfg.outOfRangeColour;
    return n <= MAX_SLOTS ? cfg.slotColours[n - 1] : 0x000000;
  };

  int taps = 1;
  PressResult res = waitForRelease(tapColour(1), 0);
  uint32_t lastRelease = millis();
  while (res == PRESS_TAP && millis() - lastRelease < cfg.tapGapMs) {
    if (debouncedPress()) {
      res = waitForRelease(tapColour(taps + 1), taps);
      if (res == PRESS_TAP) taps++;
      lastRelease = millis();
    }
    delay(5);
  }

  if (res == PRESS_RESTART) {
    restartHub("SWITCH");
  } else if (res == PRESS_CONFIG) {
    if (configMode) exitConfigMode("SWITCH");
    else enterConfigMode("SWITCH");
  } else if (res == PRESS_TAP && canType && userInRange && taps <= MAX_SLOTS) {
    executeMacroSlot(taps - 1);
    while (isPressed()) delay(10);   // if typing was cancelled by a press, wait for release
  }
  setLed(getIdleLed());
}
