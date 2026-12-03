# The I2C radar on newer L9 units: what the two stock firmwares say

We dumped the stock flash of two L9 units, twice each (matching SHA256), and compared the app images.
Method: the app's segment table gives exact addresses, then Xtensa `objdump` and the literals passed to each
driver call. Only text output was read; the dumps are never published (they hold Wi-Fi settings and device keys).

| | older unit | newer unit |
|---|---|---|
| Chip | ESP32-D0WD-V3 rev v3.1, 16 MB | same |
| Partition table | identical (ota_0 at 0x20000, 7936 KB) | identical |
| Stock app | `L9-a-b-a_v1.5.8`, built 3 Feb 2026 | `L9-a-b-a_v1.5.27`, built 22 Jul 2026 |

## Same on both, so one pin map serves both

LCD SPI struct (MOSI 14, SCLK 26), panel word 320 x 170, 40 MHz clock, touch bus clock 100 kHz, radar UART2 at
9600 baud on pins 22 / 23, Tuya T1 UART1 on 18 / 19, and the **presence pin, GPIO 15**, read with `gpio_get_level(15)`
in the radar task. The variants do not differ in pins.

## The difference: the newer firmware can drive an I2C radar ("XBR")

Strings that exist only in the newer app: `radar module init ok: I2C XBR`, `I2C radar present but init failed, retry UART`,
`UART HCI timeout, I2C radar absent, retry UART in 3s`, `XBR i2c get-info fail`, `XBR i2c init failed`,
`XBR i2c set success`, `radarBuildRawFromParam`. The older app has the UART radar only.

How the newer stock firmware starts its radar (radar task):
1. Try the **I2C radar first**: I2C port 0, 7-bit address **0x71**, the same bus as the touch controller
   (SDA 4, SCL 0, 100 kHz).
2. If it does not answer, log "I2C radar absent, retry UART" and fall back to the UART radar.

Register sequence written to address 0x71 (register = value, decimal registers):
- identity: write `35 = 0xC0` and read it back, up to 40 tries
- fixed: `2=0x8C 3=0x30 4=0xA0 28=0x55 11=0x12 42=0x0C 17=0x85 18=0x10`
- hold time: registers 31 / 30 / 29 = bits 23..16 / 15..8 / 7..0 of `N * 3200`, default `N = 20` (2 s), i.e. `00 FA 00`
- fixed: `32=0x00 33=0xFA 34=0x00 36=0x60 24=0x00 25=0x80 26=0x00 27=0x02 19=0x61`
- threshold: register 24 = low byte, 25 = high byte of the threshold (stock default `0x0300`), register 14 = light threshold
  (default `0xFF`)

The stock firmware has a second branch for a threshold of 255 or less (registers 119..122 and 118, ending with
`118 = 0x41`). The default threshold is above 255, so the default start-up never takes it, and we do not use it.
What each register does is **not known**; this is the stock sequence copied as it is.

## Why firmware that ignores it shows presence stuck on

A sketch that only reads GPIO 15 never talks to address 0x71. A radar that has to be programmed before its output means
anything sits at one level, and the sketch reads that as "someone is there" forever. We saw exactly that on a newer unit:
the motion icon stayed on and never reacted to a person. After adding the set-up sequence, presence follows people.

## How to tell which radar a unit has

On the switch's own page, "Log & console": `touch scan` lists the I2C addresses that answer. `0x38` is the touch chip;
`0x71` as well means the I2C radar is there. The sketch's `xbr` command shows what it chose, and the Presence card says
"Radar: I2C, programmed at start-up" or "Radar: plain presence pin".
