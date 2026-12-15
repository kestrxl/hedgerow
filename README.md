# Hedgerow

**In progress.** A fork of the [Makers Making Change Shrub Hub](https://github.com/makersmakingchange/Shrub-Hub) for assistive switch users who need to type passwords without leaving them readable on the device, and without leaving a live switch on the desk when they are away.

- Tap the switch 1 to 8 times to type one of 8 stored passwords or short macros.
- Switch presses only work while the user's Bluetooth fob is close to the hub.
- When the fob moves away, the hub sends the computer's lock shortcut.
- Passwords are written from a browser page and can never be read back over USB.

Target board: **Seeed Studio XIAO nRF52840** (plain or Sense), the same board used in the [MMC LipSync](https://github.com/makersmakingchange/LipSync).

## Repository layout

| Path | What it is |
| :--- | :--- |
| `firmware/Hedgerow_nRF52840/Hedgerow_nRF52840.ino` | Firmware for the XIAO nRF52840 |
| `configurator/configurator.html` | Offline setup page (Chrome or Edge on a computer, uses Web Serial) |
| `docs/parts-list.md` | Prototyping parts and Canadian suppliers |
| `legacy/SecureSwitchHub_ESP32S3.ino` | Earlier ESP32-S3 draft, unmaintained and untested, kept for reference |

## Using it

| Action | Result |
| :--- | :--- |
| Tap 1 to 8 times | Types that slot. The LED shows each slot's colour as you tap. |
| Press while typing | Stops typing. |
| Hold 2 s | Cancels the tap sequence (LED flashes the cancel colour). |
| Hold 10 s | Config / lost-fob recovery mode (LED blue). |
| Hold 2 to 10 s while in config mode | Leaves config mode. |
| Fob moves away | After the lock delay, sends Win+L (Windows, Linux, ChromeOS) or Ctrl+Cmd+Q (macOS). Presses are ignored until the fob returns. |

If the computer is asleep, a tap wakes it before typing.

Macro tokens: `{ENTER}`, `{TAB}`, `{WAIT:0.5}` (seconds, up to 10). Anything else in braces is typed as-is. Up to 127 characters per slot. Characters are sent as a **US keyboard layout**, so on other layouts some symbols will come out differently.

## Setup

1. **Board package.** In Arduino IDE, add this URL under File > Preferences > Additional Boards Manager URLs:
   `https://files.seeedstudio.com/arduino/package_seeeduino_boards_index.json`
   then install **Seeed nRF52 Boards** and pick **Seeed XIAO nRF52840**. Do not use the "mbed-enabled" package, it lacks the Bluetooth and storage libraries this firmware uses. No extra libraries are needed.
2. **Breadboard.** Wire one jumper to **D0** and one to **GND**. Touching them together is a switch press. In the final build these go to the 3.5 mm jack.
3. **Upload** `firmware/Hedgerow_nRF52840/Hedgerow_nRF52840.ino`.
4. **Fob.** Use a beacon tag, or the free **nRF Connect** phone app advertising as an **iBeacon**. Phones change their Bluetooth address every few minutes, so binding by iBeacon ID is what keeps a phone recognised. A dedicated beacon tag can be bound by either.
5. **Configure.** Open `configurator/configurator.html` in Chrome or Edge, press Connect, pick the hub's port, then:
   - Bind the fob from the nearby device list (hold it next to the hub so it is at the top).
   - Sit where the user normally sits and press **Use current signal as threshold**, then **Save settings**.
   - Type each password and press Enter.

The configurator is keyboard-first: F6 / Shift+F6 jump between sections, Tab moves within one, Enter saves, Esc clears a password box or cancels a pending "press again" confirmation. Sounds can be turned off in the header.

### When the hub accepts changes

Changes are only accepted in config mode. The configurator can switch the hub into config mode only when no fob is bound yet or the bound fob is in range. Otherwise someone has to hold the switch for 10 seconds. Config mode ends on Disconnect, after 10 minutes without commands, or with a 2 to 10 second hold.

Binding a different fob keeps the passwords only if the current fob is nearby. Binding without it (lost fob) erases every password first.

## Security: what this does and does not protect against

**Protects against:**
- Reading passwords off the device by plugging it in. There is no USB drive and no command that returns a password.
- Someone pressing the switch while the user is away from the desk.
- Leaving the computer unlocked when the user moves away.
- Recovering wiped passwords: a wipe erases the storage flash pages, it does not just delete the file.

**Does not protect against** someone with time, a laptop and some skill:
- **Firmware replacement.** Anyone who can plug the hub into a computer can put it into update mode (from software, or by double-tapping reset) and load their own firmware, which could then read the stored passwords. The bootloader on this board does not require signed firmware. Treat the hub like a written password list kept in a locked drawer: safe from casual access, not from a determined attacker.
- **Fob copying.** The fob is recognised by its address or iBeacon ID, which it broadcasts openly. Someone with a Bluetooth sniffer and a second device could imitate it.
- **Debug port.** The chip's debug pins (on the bottom of the board) can read memory unless debug access protection is turned on.

Possible future hardening: a custom fob (a second XIAO) that answers a cryptographic challenge, and encrypting the stored passwords with a key the fob holds.

## Serial protocol

Plain text lines at 115200 baud, used by the configurator. See the comment block above `sendConfig()` in the firmware for the full list. Passwords are only ever sent to the hub, never from it.

## License

- Firmware and configurator: GNU General Public License v3.0 or later, matching the upstream [Shrub Hub](https://github.com/makersmakingchange/Shrub-Hub).
- Hardware and documentation: CERN-OHL-W v2 / CC BY-SA 4.0.
