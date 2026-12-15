# Secure Shrub Hub (Proximity-Gated Multi-Tap Password Switch)

A low-cost, open-source assistive switch interface designed to eliminate the tradeoff between physical accessibility and workplace/shared-living IT security. 

Forked from the [Makers Making Change Shrub Hub](https://github.com) (Neil Squire Society), this project replaces plaintext CircuitPython storage (`code.py`) with compiled C++ firmware, write-only Non-Volatile Storage (NVS), and Bluetooth Low Energy (BLE) proximity gating.

---

## The Problem & Threat Model

Standard DIY password switches (such as a stock TRRS Trinkey running CircuitPython) face three critical security risks for employed or shared-living assistive switch users:
1. **Plaintext USB Drive Exposure:** CircuitPython mounts as a `CIRCUITPY` flash drive, allowing anyone with physical access to read hardcoded passwords directly out of `code.py`.
2. **Unattended Switch Pressing:** Users who cannot physically unplug their switch hub when leaving their desk or bed leave an active button that coworkers, caregivers, or passersby can press to trigger logins.
3. **20-Foot Bluetooth Overlap:** Standard Class 2 Bluetooth (~33 ft range) stays connected across a living room or bedroom, preventing standard proximity locks from triggering when the user is in bed 20 feet away from their computer.

### How This Architecture Solves It
* **Compiled C++ Firmware (No Flash Drive):** Never mounts as a readable USB storage device; presents strictly as a standard driver-free USB HID keyboard.
* **Write-Only Credential Vault:** Up to 8 passwords/macros are saved in protected microcontroller flash via an offline browser configurator (`configurator.html` using WebSerial) and can never be read back out over USB.
* **Tight BLE Proximity Zone (3–5 ft):** Continuously monitors the signal strength (**RSSI**, e.g., `> -62 dBm`) of a small BLE beacon/fob worn on the user's wheelchair or lanyard. If the user moves more than ~5 feet away, the hub **ignores all switch presses** and automatically sends the OS lock shortcut (`Win + L` or `Ctrl + Cmd + Q`).
* **Wipe-on-Rebind Safeguard:** If a user loses their Bluetooth fob and triggers hardware recovery mode (`10s` switch hold) to bind a new fob without the original fob present, **all stored passwords are permanently wiped** before the new fob is accepted.
* **Native USB-C Support:** Plugs directly into USB-C phones/tablets (Android, iPadOS, USB-C iPhones) for mobile device security, or adapts cleanly to USB-A on stationary desktop computers.

---

## Repository Files

* `SecureSwitchHub.ino` — Arduino C++ firmware (currently targeting **ESP32-S3**; portable to **Seeed XIAO nRF52840**).
* `configurator.html` — Offline, single-file WebSerial configuration tool (works in Chrome/Edge on desktop) for setting passwords, LED colors, switch timings, and BLE fob pairing.
* `README.md` — Project overview, breadboard testing guide, and hardware BOM.

---

## Multi-Tap Macro Syntax & Controls

Inherited from the single-switch Shrub Hub password fork:
* **1 to 8 Taps:** Tap the switch 1–8 times within `tapGap` (`400 ms` default). The LED updates to each slot's assigned color on every tap.
* **Macro Tokens:** Each slot supports plain text combined with action tokens:
  * `{ENTER}` — Presses Enter/Return
  * `{TAB}` — Presses Tab
  * `{WAIT:0.5}` — Pauses for the specified number of seconds (e.g., `username{TAB}{WAIT:0.5}Password123{ENTER}`)
* **Hold-to-Cancel (`2.0s` default):** Holding the switch past `cancelHoldTime` flashes the cancel LED (`RED` default) and aborts typing.
* **Config / Recovery Mode (`10.0s` hold):** Holding the switch for 10 seconds puts the hub into blue Config Mode for WebSerial updates or lost-fob rebinding.

---

## Hardware & Sourcing Notes (Canada / MMC Stock)

### Target Microcontrollers (Native USB-C + BLE + HID)
1. **Seeed Studio XIAO nRF52840** *(Preferred for MMC integration — already stocked by Makers Making Change for the LipSync; requires porting ESP32 BLE/Preferences calls to Adafruit Bluefruit/InternalFS).*
2. **Adafruit QT Py ESP32-S3** or **Seeed Studio XIAO ESP32S3** *(Supported directly by the current `.ino` sketch; order **Pre-Soldered** headers for solderless breadboarding).*
*(Note: The **Adafruit QT Py SAMD21** used in MMC's Forest/Ivy lacks Bluetooth and cannot run proximity gating).*

### Estimated Cost (CAD, Excluding Assistive Switch)
* **Microcontroller (XIAO nRF52840 or QT Py ESP32-S3):** ~$14 – $18 CAD
* **3.5 mm Panel-Mount TRRS/TRS Jack:** ~$2 – $5 CAD (reuses existing Shrub Hub jack/enclosure dimensions)
* **BLE Proximity Fob (CR2032 Coin-Cell Tag, e.g., Blue Charm BC011 / Minew E8):** ~$10 – $15 CAD (or test free with *nRF Connect* smartphone app)
* **3D-Printed Enclosure (Modified Shrub Hub STL):** ~$3 – $5 CAD
* **Total:** **~$30 – $43 CAD**

---

## Solderless Breadboard Prototyping Setup

1. **Mount Board:** Insert a pre-soldered **QT Py ESP32-S3** (or **XIAO ESP32S3**) straddling the center channel of a solderless breadboard.
2. **Simulate Switch:** Connect one jumper wire to **`GND`** and one to **`A0`**. Touching the wire tips together simulates a closed assistive switch (or change `#define SWITCH_PIN 0` to use the on-board `BOOT` button with zero wires).
3. **Simulate Fob:** Install **nRF Connect for Mobile** (iOS/Android), open the **Advertiser** tab, and broadcast a test BLE packet.
4. **Flash & Configure:** Upload `SecureSwitchHub.ino` via Arduino IDE (`USB Mode: USB-OTG (TinyUSB)`), open `configurator.html` in Chrome/Edge, bind your test fob, and calibrate the RSSI distance threshold.

---

## License

* **Firmware (`SecureSwitchHub.ino` & `configurator.html`):** GNU General Public License v3.0 or later (`GPL-3.0`), maintaining compatibility with the upstream [Makers Making Change Shrub Hub](https://github.com).
* **Hardware / Documentation:** CERN-OHL-W v2 / CC BY-SA 4.0.
