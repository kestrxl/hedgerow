// LEGACY / UNMAINTAINED: original ESP32-S3 draft, kept for reference only.
// It does NOT have the fixes in firmware/Hedgerow_nRF52840 and has never been compiled or tested.
// The serial protocol differs from configurator/configurator.html.

/*
 * File: SecureSwitchHub.ino
 * Firmware: Proximity-Gated Multi-Tap Password Switch (ESP32-S3 port of Shrub Hub Password Switch)
 * Original Shrub Hub Firmware: Neil Squire Society / Makers Making Change (GPL-3.0)
 * License: GNU General Public License v3.0 or later (GPL-3.0)
 */

#include <Arduino.h>
#include <Preferences.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <Adafruit_NeoPixel.h>
#include "USB.h"
#include "USBHIDKeyboard.h"

// --- Hardware Pins (Adafruit QT Py ESP32-S3 / Seeed XIAO ESP32S3) ---
#define SWITCH_PIN A0           // Connect switch between A0 and GND
#define NEOPIXEL_PIN PIN_NEOPIXEL
#define NEOPIXEL_PWR NEOPIXEL_POWER

#define MAX_SLOTS 8

Preferences prefs;
USBHIDKeyboard Keyboard;
Adafruit_NeoPixel pixel(1, NEOPIXEL_PIN, NEO_GRB + NEO_KHZ800);

// --- Configurable Settings (Saved in NVS) ---
String boundMac = "";
int rssiThreshold = -62;             // ~3-5 ft desk zone
unsigned long debounceMs = 50;       // DEBOUNCE_TIME
unsigned long tapGapMs = 400;        // tapGap (0.4s)
unsigned long cancelHoldMs = 2000;   // cancelHoldTime (2.0s)
unsigned long configHoldMs = 10000;  // 10s hold enters Config/Recovery Mode
unsigned long typeDelayMs = 80;      // typeDelay (0.08s per char)
unsigned long autoLockDelayMs = 8000;// Grace delay before locking OS
unsigned long flashSpeedMs = 150;    // flashSpeed (0.15s)

bool ledOnWhenIdle = false;
uint32_t idleColour = 0x0A0A0A;      // DIM_WHITE
uint32_t cancelColour = 0x500000;    // RED
uint32_t outOfRangeColour = 0x280A00;// Subtle dim amber when locked/away (0 = off)
uint8_t osType = 0;                  // 0 = Windows (Win+L), 1 = macOS (Ctrl+Cmd+Q)

uint32_t slotColours[MAX_SLOTS] = {
  0x003C00, // 1: GREEN
  0x000050, // 2: BLUE
  0x3C3C00, // 3: YELLOW
  0x320064, // 4: PURPLE
  0x003C3C, // 5: TEAL
  0x782800, // 6: ORANGE
  0x500028, // 7: PINK
  0x3C3C3C  // 8: WHITE
};

// --- Runtime State ---
bool userInRange = false;
bool pcAutoLocked = false;
bool configMode = false;
unsigned long lastSeenMs = 0;
BLEScan* pBLEScan;

void setLed(uint32_t hexColor) {
  pixel.setPixelColor(0, hexColor);
  pixel.show();
}

uint32_t getIdleLed() {
  if (configMode) return 0x002266; // Blue in Config Mode
  if (!userInRange) return outOfRangeColour;
  return ledOnWhenIdle ? idleColour : 0x000000;
}

class MyAdvertisedDeviceCallbacks : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice advertisedDevice) {
    String devMac = advertisedDevice.getAddress().toString().c_str();
    devMac.toUpperCase();

    if (configMode) {
      if (advertisedDevice.getRSSI() > -75) {
        Serial.printf("SCAN:%s|%s|%d\n",
                      devMac.c_str(),
                      advertisedDevice.getName().c_str(),
                      advertisedDevice.getRSSI());
      }
    } else if (boundMac.length() > 0 && devMac == boundMac) {
      if (advertisedDevice.getRSSI() >= rssiThreshold) {
        userInRange = true;
        pcAutoLocked = false;
        lastSeenMs = millis();
      }
    }
  }
};

void loadSettings() {
  prefs.begin("hub_cfg", true);
  boundMac = prefs.getString("mac", "");
  rssiThreshold = prefs.getInt("rssi", -62);
  debounceMs = prefs.getULong("deb", 50);
  tapGapMs = prefs.getULong("tgap", 400);
  cancelHoldMs = prefs.getULong("chold", 2000);
  typeDelayMs = prefs.getULong("tdelay", 80);
  autoLockDelayMs = prefs.getULong("alock", 8000);
  flashSpeedMs = prefs.getULong("flash", 150);
  ledOnWhenIdle = prefs.getBool("idle_on", false);
  idleColour = prefs.getUInt("c_idle", 0x0A0A0A);
  cancelColour = prefs.getUInt("c_canc", 0x500000);
  outOfRangeColour = prefs.getUInt("c_away", 0x280A00);
  osType = prefs.getUChar("os", 0);

  for (int i = 0; i < MAX_SLOTS; i++) {
    String key = "scol_" + String(i);
    slotColours[i] = prefs.getUInt(key.c_str(), slotColours[i]);
  }
  prefs.end();
}

void wipeAllCredentials() {
  prefs.begin("hub_secrets", false);
  prefs.clear(); // Permanently erases all 8 stored password/macro slots
  prefs.end();
  Serial.println("STATUS:ALL_PASSWORDS_WIPED");
}

void triggerOSLock() {
  if (osType == 0) {
    Keyboard.press(KEY_LEFT_GUI);
    Keyboard.press('l');
    delay(100);
    Keyboard.releaseAll();
  } else {
    Keyboard.press(KEY_LEFT_CTRL);
    Keyboard.press(KEY_LEFT_GUI);
    Keyboard.press('q');
    delay(100);
    Keyboard.releaseAll();
  }
}

// Parses and executes macro steps like: username{TAB}{WAIT:0.5}Password123{ENTER}
void executeMacroSlot(int slotIndex) {
  if (slotIndex < 0 || slotIndex >= MAX_SLOTS) return;

  prefs.begin("hub_secrets", true);
  String key = "slot_" + String(slotIndex);
  String macro = prefs.getString(key.c_str(), "");
  prefs.end();

  if (macro.length() == 0) return;

  int len = macro.length();
  int i = 0;
  while (i < len) {
    if (macro[i] == '{') {
      int closeIdx = macro.indexOf('}', i);
      if (closeIdx != -1) {
        String token = macro.substring(i + 1, closeIdx);
        if (token.equalsIgnoreCase("ENTER")) {
          Keyboard.write(KEY_RETURN);
          delay(typeDelayMs);
        } else if (token.equalsIgnoreCase("TAB")) {
          Keyboard.write(KEY_TAB);
          delay(typeDelayMs);
        } else if (token.startsWith("WAIT:") || token.startsWith("wait:")) {
          float secs = token.substring(5).toFloat();
          if (secs > 0 && secs <= 10.0) {
            delay((unsigned long)(secs * 1000));
          }
        }
        i = closeIdx + 1;
        continue;
      }
    }
    // Regular character typed with typeDelayMs cadence
    Keyboard.write((uint8_t)macro[i]);
    delay(typeDelayMs);
    i++;
  }
  Keyboard.releaseAll();
}

bool isPressed() {
  return digitalRead(SWITCH_PIN) == LOW;
}

bool debouncedPress() {
  if (isPressed()) {
    delay(debounceMs);
    return isPressed();
  }
  return false;
}

// Mirrors your waitForRelease() with cancel flash + 10s Config Mode trigger
// Returns: 0 = valid tap, 1 = cancelled, 2 = entered config mode
int waitForRelease(uint32_t tapColor) {
  unsigned long pressStart = millis();
  setLed(tapColor);

  while (isPressed()) {
    unsigned long held = millis() - pressStart;
    if (held >= configHoldMs) {
      configMode = true;
      Serial.println("STATUS:CONFIG_ACTIVE");
      setLed(0x002266);
      while (isPressed()) delay(10);
      return 2;
    } else if (held > cancelHoldMs) {
      bool on = ((held / flashSpeedMs) % 2) == 0;
      setLed(on ? cancelColour : 0x000000);
    }
    delay(10);
  }

  unsigned long held = millis() - pressStart;
  delay(debounceMs); // Ignore release bounce
  if (held > cancelHoldMs) {
    setLed(getIdleLed());
    return 1;
  }
  setLed(tapColor);
  return 0;
}

void handleSerialCommands() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();

  if (cmd == "ENTER_CONFIG") {
    configMode = true;
    Serial.println("STATUS:CONFIG_ACTIVE");
  } 
  else if (cmd == "EXIT_CONFIG") {
    configMode = false;
    Serial.println("STATUS:CONFIG_EXITED");
  }
  else if (cmd.startsWith("REBIND:")) {
    String newMac = cmd.substring(7);
    newMac.toUpperCase();
    // Wipe all stored passwords unless the currently bound fob is right next to the hub
    if (!userInRange || newMac != boundMac) {
      wipeAllCredentials();
    }
    prefs.begin("hub_cfg", false);
    prefs.putString("mac", newMac);
    prefs.end();
    boundMac = newMac;
    Serial.println("STATUS:FOB_BOUND");
  }
  else if (cmd.startsWith("SETSLOT:")) {
    // Format: SETSLOT:<0-7>:<hexColor>:<macroString>
    if (!configMode || boundMac.length() == 0) {
      Serial.println("ERR:BIND_FOB_FIRST");
      return;
    }
    int firstColon = cmd.indexOf(':');
    int secondColon = cmd.indexOf(':', firstColon + 1);
    int thirdColon = cmd.indexOf(':', secondColon + 1);

    int slot = cmd.substring(firstColon + 1, secondColon).toInt();
    uint32_t col = strtol(cmd.substring(secondColon + 1, thirdColon).c_str(), NULL, 0);
    String macro = cmd.substring(thirdColon + 1);

    if (slot >= 0 && slot < MAX_SLOTS) {
      prefs.begin("hub_cfg", false);
      prefs.putUInt(("scol_" + String(slot)).c_str(), col);
      prefs.end();
      slotColours[slot] = col;

      prefs.begin("hub_secrets", false);
      if (macro.length() > 0) {
        prefs.putString(("slot_" + String(slot)).c_str(), macro);
      } else {
        prefs.remove(("slot_" + String(slot)).c_str());
      }
      prefs.end();
      Serial.printf("STATUS:SLOT_%d_SAVED\n", slot + 1);
    }
  }
  else if (cmd.startsWith("SETCFG:")) {
    // Format: SETCFG:rssi,deb,tgap,chold,tdelay,alock,flash,idleOn,cIdle,cCanc,cAway,os
    String vals = cmd.substring(7);
    long p[12];
    int lastPos = 0;
    for (int i = 0; i < 11; i++) {
      int comma = vals.indexOf(',', lastPos);
      p[i] = strtol(vals.substring(lastPos, comma).c_str(), NULL, 0);
      lastPos = comma + 1;
    }
    p[11] = vals.substring(lastPos).toInt();

    prefs.begin("hub_cfg", false);
    prefs.putInt("rssi", p[0]);
    prefs.putULong("deb", p[1]);
    prefs.putULong("tgap", p[2]);
    prefs.putULong("chold", p[3]);
    prefs.putULong("tdelay", p[4]);
    prefs.putULong("alock", p[5]);
    prefs.putULong("flash", p[6]);
    prefs.putBool("idle_on", p[7] == 1);
    prefs.putUInt("c_idle", p[8]);
    prefs.putUInt("c_canc", p[9]);
    prefs.putUInt("c_away", p[10]);
    prefs.putUChar("os", p[11]);
    prefs.end();
    loadSettings();
    Serial.println("STATUS:SETTINGS_SAVED");
  }
}

void setup() {
  pinMode(SWITCH_PIN, INPUT_PULLUP);
  #ifdef NEOPIXEL_PWR
    pinMode(NEOPIXEL_PWR, OUTPUT);
    digitalWrite(NEOPIXEL_PWR, HIGH);
  #endif

  Serial.begin(115200);
  loadSettings();

  pixel.begin();
  pixel.setBrightness(255); // Brightness handled directly via RGB values
  setLed(getIdleLed());

  Keyboard.begin();
  USB.begin();

  BLEDevice::init("");
  pBLEScan = BLEDevice::getScan();
Use code with caution.
pBLEScan->setAdvertisedDeviceCallbacks(new MyAdvertisedDeviceCallbacks(), true);
pBLEScan->setActiveScan(true);
pBLEScan->setInterval(100);
pBLEScan->setWindow(99);
}
void loop() {
handleSerialCommands();
// Quick non-blocking BLE scan slice (150ms) so multi-tap responsiveness stays snappy
pBLEScan->start(0.15, false);
pBLEScan->clearResults();
// Check if user moved out of range
if (!configMode && userInRange && (millis() - lastSeenMs > autoLockDelayMs)) {
userInRange = false;
if (!pcAutoLocked && boundMac.length() > 0) {
triggerOSLock();
pcAutoLocked = true;
}
}
setLed(getIdleLed());
// Multi-tap counting loop (mirrors your code.py)
if (debouncedPress()) {
// Allow 10s hold for Config Mode even when out of range, but block typing when away
if (!userInRange && !configMode) {
waitForRelease(outOfRangeColour);
return;
}
int taps = 1;
uint32_t tapCol = (taps <= MAX_SLOTS) ? slotColours[taps - 1] : 0x000000;
int res = waitForRelease(tapCol);
unsigned long lastRelease = millis();
while (res == 0 && !configMode && (millis() - lastRelease < tapGapMs)) {
if (debouncedPress()) {
taps++;
tapCol = (taps <= MAX_SLOTS) ? slotColours[taps - 1] : 0x000000;
res = waitForRelease(tapCol);
lastRelease = millis();
}
delay(10);
}
if (res == 0 && !configMode && userInRange && taps <= MAX_SLOTS) {
executeMacroSlot(taps - 1);
}
setLed(getIdleLed());
}
}
