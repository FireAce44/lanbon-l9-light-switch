# Lanbon L9 light switch: pin map and open firmware

Notes and working firmware for the **Lanbon L9-HS 1-load LCD light switch** (the version with a
classic ESP32, not the S3 that some online guides describe). Hobby work, no warranty, nothing here is
safety advice. **The switch is wired to mains. Bench-test with the front board unplugged from the mains
board, and do not connect mains until you have traced which pin drives your relay.**

This is a report plus a sketch. It is not a polished product. Part 1 is what we saw on three real
units (two board variants), Part 2 is what we have not proven.

## Part 1. Confirmed on our units

### The hardware

| Part | What it is |
|---|---|
| MCU | ESP32-D0WD-V3 rev v3.1, in an ESP32-WROVER-IE module (u.FL socket, pigtail to a flat antenna), **16 MB flash** |
| Display | ST7789, **170 x 320**, 16-bit colour, inverted, **column offset 35**, no reset pin |
| Touch | FT5x06 / FT6336 on I2C, address 0x38 |
| Presence | a radar module on UART2, a presence level pin (GPIO 15), and on newer units an **I2C radar at address 0x71** that must be programmed first (see "Two radar variants") |
| Power meter | pulse output (the HLW-style CF pin), watts only |
| Extra radio | some units have a **Tuya T1-U-HL-IPEX** module with a second antenna. Our firmware does not use it |

Board marking on the unit we dumped: `L9-HS_CB V3.3 20250319`. Some units have the T1 spot empty, others have it fitted.
One firmware build runs on all three units we have.

### Two radar variants (same pins, different radar)

We dumped two stock firmwares: v1.5.8 (Feb 2026) and v1.5.27 (Jul 2026). Every pin below is **identical in both**,
including the presence pin (GPIO 15). The difference is the radar. The newer stock firmware first looks for an
**I2C radar at address 0x71** on the touch bus and programs it with a fixed register sequence, and only falls back
to the UART radar if nothing answers. On a unit with that radar, firmware that never programs it shows presence
stuck on and never reacts to a person.

Our sketch probes 0x71 at boot. If something answers it writes the stock sequence, if not it uses the plain pin, so
**one build runs on both**. The `xbr` console command and the web page's Presence card say which one a unit chose.
The register sequence and how we found it: [I2C-radar-findings.md](I2C-radar-findings.md). What each register does
beyond that sequence is not known.

### Pin map

Every row was read from the stock firmware's own image (the arguments it passes to its drivers), not
copied from a forum. Where a pin was also seen working on the bench we say so.

| Function | GPIO / setting | Seen working |
|---|---|---|
| LCD SPI MOSI / SCLK | **14 / 26**, no MISO, SPI host 2 (HSPI) | yes |
| LCD CS / DC | **25 / 27**, SPI mode 0, 40 MHz | yes |
| LCD reset | none | yes |
| Backlight | **21**, LEDC 5 kHz, 13-bit, active high | yes |
| Touch I2C SDA / SCL | **4 / 0**, 100 kHz, no INT pin | yes |
| Radar UART | UART2, 9600 8N1, **TX 22 / RX 23** | frames not decoded |
| Presence level | **15**, input with pull-down | yes |
| Tuya T1 UART | UART1, 115200, TX 18 / RX 19 | not used |
| Relay lines | **32** (confirmed output), 33 (likely a second line) | 32 switched a relay |
| Power meter | pulse **35** (PCNT, rising edges), control 36 | uncalibrated |

GPIO 0 is both the touch SCL and the boot-mode strap, and 12 and 15 are strapping pins too. Do not hold 0
low while powering up.

### Things that cost us time

- **The first backlight guess was wrong.** The older L8 uses GPIO 5. The L9 uses **21**. Driving the wrong
  pin gave a dark screen and no picture, which looked like a dead unit. It was not.
- **Wrong pin maps online.** The ESPHome page for the L9 describes the S3 version, and a second map in an
  openHASP thread did not match our wiring. Probe before trusting either.
  **Dump the stock flash first:** `esptool read-flash 0 0x1000000` twice, compare the SHA256, then flash. Our dump read cleanly at
  57600 baud over loose leads. 460800 dropped out.

### Flashing

- The module has **no EN or IO0 pad** on the connector, so flash mode is manual: IO0 to ground while power comes up.
  We soldered wires to the module's own pads: RXD0 (pad 34), TXD0 (pad 35), IO0 (pad 25) and a ground. Count the
  pads on your own board, do not trust ours.
- Supply 3.3 V from a buck converter, not from the USB-serial adapter. Use 3.3 V logic.
- Arduino IDE: board **ESP32 Wrover Module**, core 3.3.12, **Partition Scheme: Minimal SPIFFS (1.9 MB APP with OTA)**.
- The first flash must go over wires. After that, remote flashing over Wi-Fi works from the IDE or the web page.

### What the stock firmware is

A compiled ESP-IDF 4.4.6 image from Lanbon's `esp-mesh-lite` tree, with LVGL, NimBLE, MQTT and HTTPS OTA. Flash encryption and
secure boot were **off** on both units we looked at, so the dump is plaintext.
## Part 2. Not proven

- **Which relay pin your unit uses.** We saw GPIO 32 work. GPIO 33 may be unused on a one-load L9. The firmware
  starts with both low and has `relay map 1|2|3` to choose.
- **Watts.** The stock formula is `f = count / 5.0; P = f * (5.01047 - 1e-6 * f)`, but the read interval is unknown, so
  the scale is not known. Calibrate against a load of known wattage (`meter cal <watts>`).
- **Radar protocol.** Only the presence level pin is used (plus the I2C set-up sequence above, copied from the stock firmware without knowing what each register does). We recovered a 5-byte "get info" frame (`55 02 12 00 69`) but did not
  decode the rest, and the radar part number is inferred from names.
- **Other hardware revisions.** Three units is not a survey. A different board may differ.

## The firmware (this folder)

The sketch is in the `L9_Switch/` folder. Open `L9_Switch/L9_Switch.ino` in the Arduino IDE. The folder name must match the `.ino` name (an Arduino IDE rule), so keep the folder called `L9_Switch`.

**Libraries:** Adafruit GFX (and its BusIO). The rest ships with the ESP32 core.

**Setup**
1. Copy `Secrets.example.h` to `Secrets.h` and fill in your Wi-Fi and a password. `Secrets.h` is in `.gitignore`. `PI_HOST` is optional: leave it `""` unless you run a hub that accepts the heartbeat described in `Web.ino`.
   The build **refuses to compile** while the placeholder values are still there.
2. Pick the board and partition scheme above, then flash over wires.
3. The switch names itself `l9-xxxxxx` from its MAC. Open `http://l9-xxxxxx.local/`, log in as `admin`
   with your password (basic auth over plain HTTP, so keep it on a network you trust).

**What it does**
- A one-button slider on the LCD. Tap the top half: **60 min, then 30, 20, 10 min, then always on**. Tap the
  bottom half: off. The thumb is bright when you turned it on and dim when motion did.
- **Sens On:** motion turns the relay on for 1 to 60 minutes. Motion extends it. A manual off blocks the sensor
  until the room has been clear for 15 s.
- **Lock On / Lock Off:** pins the relay for a party. Every route that could switch it is refused. It is not
  saved, so a reboot clears it.
- Four colour themes, a settings menu on the screen, and a web page with the same controls plus the power meter.
- **Remote flashing:** a "broadcast to IDE" switch makes it appear in Tools > Port, and the page takes a `.ino.bin` upload.
- **No serial needed:** messages go to an 8 KB log on the page, and the commands that `help` lists run from a box there.
  Set `SERIAL_CONSOLE` to 1 for the bench.
- **A reboot or a firmware update always leaves the relay off.**

**Known limits:** one relay, on/off only (no dimmer, 200 W per the listing), HTTP not HTTPS, the lock is not saved across
reboots, and the lock and settings on the screen have no password.

## Credits

Pin leads and background came from the ESPHome device page for the Lanbon L8/L9, the Home Assistant community thread on the
L9-HS, and the openHASP L9 thread. None of their numbers were trusted without checking, and several were wrong for our units.
