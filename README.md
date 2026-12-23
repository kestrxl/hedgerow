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

## Using it

| Action | Result |
| :--- | :--- |
| Tap 1 to 8 times | Types that slot. The LED shows each slot's colour as you tap. |
| Press while typing | Stops typing. |
| Hold (2 s, adjustable) | Cancels, nothing is typed. LED blinks red quickly. |
| Hold 10 s | Config mode. LED blinks yellow quickly, then slowly until config is finished. Same gesture again leaves config mode. Works without the fob (lost-fob recovery). |
| Tap, then hold 10 s | Restarts the hub. LED blinks white quickly, then the hub restarts and looks for the fob again. |
| Fob moves away | After the lock delay, sends Win+L (Windows, Linux, ChromeOS) or Ctrl+Cmd+Q (macOS). Presses are ignored until the fob returns. |

While holding, the LED blinks red at the cancel time and then blinks yellow (config) or white (restart) at 10 seconds, so you can see which action you will get before letting go. The action happens on release. Slot colours are steady and default to a rainbow: red, orange, yellow, green, blue, indigo, violet, magenta for 1 to 8 taps. Signals always blink, so a blinking red is never confused with slot 1. When idle the LED is off, or warm white in range if "keep LED lit" is on.

If the computer is asleep, a tap wakes it before typing.

Macro tokens: `{ENTER}`, `{TAB}`, `{ESC}`, `{BKSP}`, `{DEL}`, `{SPACE}`, `{UP}`, `{DOWN}`, `{LEFT}`, `{RIGHT}`, `{HOME}`, `{END}`, `{WAIT:0.5}` (seconds, up to 10). Anything else in braces is typed as-is. Up to 127 characters per slot. Characters are sent as a **US keyboard layout**, so on other layouts some symbols will come out differently.

## Setup

1. **Board package.** In Arduino IDE, add this URL under File > Preferences > Additional Boards Manager URLs:
   `https://files.seeedstudio.com/arduino/package_seeeduino_boards_index.json`
   then install **Seeed nRF52 Boards** and pick **Seeed XIAO nRF52840**. Do not use the "mbed-enabled" package, it lacks the Bluetooth and storage libraries this firmware uses. No extra libraries are needed.
2. **Breadboard.** Wire one jumper to **D0** and one to **GND**. Touching them together is a switch press. In the final build these go to the 3.5 mm jack.
3. **Upload** `firmware/Hedgerow_nRF52840/Hedgerow_nRF52840.ino`.
4. **Fob.** Use a beacon tag, or a phone running the free **nRF Connect** app's advertiser. Phones change their Bluetooth address every few minutes, so a phone has to be matched by something else:
   - **Android:** advertise as an iBeacon and use "Match by beacon ID or address".
   - **iPhone:** give the advertisement a distinctive name and use "Match by device name". iPhones generally only advertise while the app is open on screen.
   A beacon tag with a fixed address can use "Match by beacon ID or address".
5. **Configure.** Open the hosted setup page at https://kestrxl.github.io/hedgerow/ (or the local file `configurator/configurator.html`) in Chrome or Edge, press Connect, pick the hub's port, then:
   - Bind the fob from the nearby device list (hold it next to the hub so it is at the top).
   - Sit where the user normally sits and press **Use current signal as threshold**, then **Save settings**.
   - Type each password and press Enter.

The configurator is keyboard-first: Tab and Shift+Tab move through the page, arrow keys move inside lists and the on-screen keys, Enter saves, Esc clears a password box or cancels a pending "press again" confirmation. Sounds can be turned off in the header.

Passwords are entered in one editor: pick the slot (the list shows each slot's name and whether it is saved), give it a name, and type the password. Hidden typing needs a second matching box; "Show the password while typing" removes the second box. Buttons insert key tokens, paste and copy, and open built-in on-screen keys. The **Test** tab (next to Setup) has an on-screen switch and the hub's LED with 8 dots counting taps. Press Space (or click and hold the switch) to check colours; these presses never type. "Type a slot" puts the cursor in the practice Username box or text field and presses the switch for real. A LOGIN / TEXT FIELD switch picks the practice area, and a Fob in/out switch sets range on the simulated hub. **Use simulated hub** (next to Connect) lets you try every screen with no hub plugged in. If the hub's firmware is older than the page, the page says so and asks for a re-flash.

The page has three tabs under the Connect box. **Setup** has a step-by-step wizard (switches, beacon, timings, functions, lights; each step saves on Next) and the same settings laid out in full, including colour schemes (rainbow, maximum contrast, mellow blues). **Program** has the passwords (8 slot circles per switch), a "What each gesture does" table, export / import and wipe. **Test** has the on-screen switch, practice fields and the other-window test. Export saves every setting, colour, name and the shape of each macro, with every typed character written as ##### so no password is ever in the file; after an import the ##### pattern is filled in for each slot to type over.

Planned for the next firmware (marked "next firmware" on the page, and already working on the simulated hub): an adjustable long-hold time, a **Lock the computer when the fob leaves** switch (off by default), **Work without the beacon** for when the phone is away (anyone can type the passwords and nothing locks; the LED gives a warm-white blip every 3 seconds and the page shows a red "Beacon OFF" badge), live reports of real switch presses on the Test tab with press lengths and gaps, colours for the config and restart signals, Blink / Solid / Off for every signal light, and one brightness setting (low, medium, high) for all lights. The simulated hub comes already bound with four obviously fake slots to try. Also planned: three switches on a TRRS splitter cable (each with its own 8 slots, with a choice of splitter layout), and a guest setup: when config is opened with the 10-second hold while the fob is away (for example, IT setting up a new login), you can add or overwrite slots, test the slots saved in that session, change timings and lights, or wipe. Slots saved before can't be typed, and the beacon, distance and lock settings can't be changed until the fob is back. The guest session is held in memory only and ends on a restart, when the fob returns, after 30 minutes idle, or on Finish. Slots saved without the fob are flagged for the owner until saved again.

### When the hub accepts changes

Changes are only accepted in config mode. The configurator can switch the hub into config mode only when no fob is bound yet or the bound fob is in range. Otherwise someone has to hold the switch for 10 seconds. Config mode ends on "Finish and disconnect", with another 10 second hold, or after 10 minutes without any commands from the configurator.

The configurator's first section also has a **Restart hub** button (same as a tap then a 10 second hold). The page reconnects to the hub by itself after the restart.

Binding a different fob keeps the passwords only if the current fob is nearby. Binding without it (lost fob) erases every password first.

## Security: what this does and does not protect against

**Protects against:**
- Reading passwords off the device by plugging it in. There is no USB drive and no command that returns a password.
- Someone pressing the switch while the user is away from the desk.
- Leaving the computer unlocked when the user moves away.
- Recovering old passwords: a wipe, and every password save or clear, erases the storage flash pages and writes them fresh, so no old copy is left behind in the chip.
- Flooding the hub over USB: over-long serial lines are thrown away without being stored.

**Does not protect against** someone with time, a laptop and some skill:
- **Firmware replacement.** Anyone who can plug the hub into a computer can put it into update mode (from software, or by double-tapping reset) and load their own firmware, which could then read the stored passwords. The bootloader on this board does not require signed firmware. Treat the hub like a written password list kept in a locked drawer: safe from casual access, not from a determined attacker.
- **Fob copying.** The fob is recognised by its address, iBeacon ID or name, which it broadcasts openly. Someone with a Bluetooth sniffer and a second device could imitate it.
- **Debug port.** The chip's debug pins (on the bottom of the board) can read memory unless debug access protection is turned on. The firmware can turn it on: set `ENABLE_DEBUG_LOCK` to `true` near the top of the firmware for the finished build. USB uploads keep working after that, but only a full chip erase with a hardware programmer can unlock it, so it is off while the hub is being developed.

Planned: a standalone 3D-printed beacon built from a second XIAO nRF52840. That also opens the door to a fob that answers a cryptographic challenge instead of just broadcasting an ID, which would stop fob copying.

## Serial protocol

Plain text lines at 115200 baud, used by the configurator. See the comment block above `sendConfig()` in the firmware for the full list. Passwords are only ever sent to the hub, never from it.

## License

- Firmware and configurator: GNU General Public License v3.0 or later, matching the upstream [Shrub Hub](https://github.com/makersmakingchange/Shrub-Hub).
- Hardware and documentation: CERN-OHL-W v2 / CC BY-SA 4.0.
