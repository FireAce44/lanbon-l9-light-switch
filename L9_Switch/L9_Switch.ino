/*
 * L9_Switch.ino -- own firmware for the Lanbon L9 light switch (classic ESP32-D0WD-V3, 16 MB flash,
 * board L9-HS_CB V3.3 20250319; some units also carry a Tuya T1 module, which this firmware only listens to).
 * LCD, touch, backlight, radar, power-meter pulses, relay lines, timer, Sens On, lock, web page, remote flash.
 *
 * ONE BUILD FOR BOTH BOARD VARIANTS. The two units we dumped differ in their presence radar:
 *   - a plain radar whose presence output on GPIO 15 works as it is (older stock firmware v1.5.8), and
 *   - one whose stock firmware (v1.5.27) first tries an I2C radar ("XBR", address 0x71 on the touch bus) and only
 *     then falls back to the UART radar. Left unprogrammed, that radar holds GPIO 15 at one level, so "motion"
 *     stays on and never reacts.
 * At boot xbrInit() probes 0x71. If it answers, the stock register sequence is written and presence is read from
 * GPIO 15 as before; if nothing answers, nothing is written and the plain pin is used. The web page's Presence
 * card and the state JSON ("radar") say which one a unit chose. Where every number came from:
 * I2C-radar-findings.md. Worked on all three units we have; the register meanings beyond the stock sequence are unknown.
 *
 * BOARD:   Tools > Board > "ESP32 Wrover Module", core 3.3.12, Upload Speed 115200.
 * CONSOLE: no USB serial (SERIAL_CONSOLE 0, see the Log block below). Messages go to a log on the web page and the
 *          commands (`help` lists them) are typed in its "Log & console" card. For the bench with the USB chip
 *          fitted, set SERIAL_CONSOLE 1: 115200 baud, line ending "Newline".
 * LIBS:    Adafruit GFX Library (+ Adafruit BusIO). Nothing else.
 *
 * EVERY PIN BELOW WAS READ OUT OF THE STOCK FIRMWARE'S OWN FLASH DUMP (the app image
 * at flash 0x20000, code vaddr = flash + 0x3FD00000). Where each number came from:
 *
 *   LCD SPI bus   MOSI 14, SCLK 26, MISO none. Struct at 0x3F40E250 = (-1, 14, 26, 108810), passed to
 *                 spi_bus_create(host_id 1 = SPI2_HOST = HSPI) in board_spi_bus_init @ 0x400E45B8.
 *   LCD CS / DC   25 / 27, SPI mode 0, 40 MHz. Interface struct built in the display task @ 0x400E1930
 *                 holds the u16 0x1B19: spi_lcd_driver_init @ 0x401435E8 reads byte +4 (0x19 = 25) as
 *                 CS and byte +5 (0x1B = 27) as DC ("gpio cs invalid" / "gpio dc invalid" checks).
 *                 Clock 0x02625A00 = 40 MHz at +8. The device config passed to spi_bus_add_device
 *                 @ 0x4014380B holds cs, mode byte 0 and the clock. A flag byte at +12 is 1 and is
 *                 copied into the interface; its meaning (probably colour byte swap) is NOT confirmed,
 *                 we send big-endian RGB565 ourselves, which is what the ST7789 expects.
 *   LCD panel     ST7789, 170 x 320, column offset 35 (0x014000AA = 320<<16 | 170), no reset pin
 *                 (0xFF), command list in lcd_st7789_init @ 0x401445BC, INVON, COLMOD 0x05.
 *   Backlight     GPIO 21, LEDC low-speed channel 0 / timer 0, 5 kHz, 13 bit (structs 0x3FFBEFF8 and
 *                 0x3FFBEFD8, setup @ 0x400E1674). The stock fades UP to duty 0x1FFE (8190 of 8191)
 *                 over 500 ms, so full duty is "on": active-high is very likely (not bench-proven).
 *   Touch         FT5x06/FT6336 at 0x38, I2C port 0, SDA 4, SCL 0, 100 kHz, internal pull-ups on,
 *                 no INT pin. i2c_config_t built in board_i2c_bus_init @ 0x400E45B8.
 *   Radar         UART2 9600 8N1, TX 22, RX 23 (@ 0x400E4708). Presence level on GPIO 15: input with
 *                 the internal pull-down (gpio_config mask 0x8000 @ 0x400E4794), read with
 *                 gpio_get_level(15) in hciProcessTask @ 0x400E4A10. Frames start with 0x55.
 *   Tuya T1 link  UART1 115200 8N1, TX 18, RX 19, 2 KB buffers (@ 0x400DFCF8, in the code that logs
 *                 "tuyaMoudleExsistFlg"). Passive here.
 *   Relay lines   GPIO 32 and 33, outputs, GPIO 32 driven low at start (@ 0x400E2914 / 0x400E2948).
 *                 Command bit 0 -> GPIO 32, bit 1 -> GPIO 33 (@ 0x400E2CC0).
 *   Power meter   PCNT unit 2: pulse GPIO 35 (rising edges counted), control GPIO 36 (low = count
 *                 reversed), glitch filter 300 APB cycles, limits +20000 / -10, channel 0
 *                 (pcnt_config_t built in @ 0x400E4528).
 *                 Watts: f = count / 5.0, P = f * (5.01047 - 1e-6 * f) (@ 0x400E4438). The read
 *                 interval is not recovered, so absolute watts are UNCALIBRATED (see `meter cal`).
 *
 * WHAT IS PROVEN AND WHAT IS NOT:
 *   - The numbers above are exactly what the stock firmware passes to its drivers. Screen, touch, backlight
 *     and the presence radar were seen working on three units; the relay switched on the units it was tried on.
 *   - The radar identity is inferred from names ("hciModule", power / gain / delta params).
 *   - Which K pad (K1..K3) GPIO 32 and 33 reach is not traced. The stock code picks one of several
 *     relay behaviours from a variant byte, so GPIO 33 may be unused on a 1-load L9.
 *   - Watts: the formula is stock, but pulses-per-read vs seconds is unknown. CALIBRATE with a load.
 *   - GPIO 36 as a PCNT control pin is read from the config; what drives it is unknown.
 *   - The T1 link is only listened to. Nothing is sent unless you type `t1 tx`.
 *
 * SAFETY: BENCH ONLY, front board unplugged from the mains board. The relay lines are not touched
 * until you type `relay arm`. GPIO 0 is the touch SCL and the download-mode strap: do not hold it
 * low while powering up. GPIO 15 and 12 are strapping pins too.
 */

#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <WiFi.h>            // the UI shows the Wi-Fi state; the rest of Wi-Fi lives in Web.ino
#include <Preferences.h>     // settings saved in flash (sensor, theme); Web.ino saves its own keys too
#include <Adafruit_GFX.h>
#include <Fonts/FreeSans9pt7b.h>
#include "esp_system.h"

#define FW_NAME "L9 0.6 (both variants: I2C radar if present, no serial, web log)"

// ---------------------------------------------------------------------------------------------
// Log. There is no USB serial any more (the USB-UART chip is removed once the unit is installed), so every
// message goes into an 8 KB ring buffer that the web page shows (Web.ino: /api/log, plus a command box that
// runs the same commands the serial console used to). Every line is stamped with the uptime in seconds.
//   SERIAL_CONSOLE 0 never opens the USB serial port. That also matters once the chip is gone: UART0's RX pad
//   then floats, and a command parser reading line noise is the one thing that must not be listening.
//   SERIAL_CONSOLE 1 (bench, USB chip fitted) also mirrors the log to the port at 115200 and reads commands
//   from it, as before.
// Safe from two tasks (the Pi heartbeat task logs too): the ring is only touched inside a short critical section.
// ---------------------------------------------------------------------------------------------
#define SERIAL_CONSOLE 0

class LogSink : public Print {
 public:
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* b, size_t n) override {
#if SERIAL_CONSOLE
    Serial.write(b, n);
#endif
    char stamp[14];
    const int sl = snprintf(stamp, sizeof stamp, "%lus ", (unsigned long)(millis() / 1000));
    portENTER_CRITICAL(&mux_);
    for (size_t i = 0; i < n; i++) {
      const char c = (char)b[i];
      if (c == '\r') continue;
      if (bol_ && c != '\n') {                        // first character of a line: put the uptime in front
        for (int k = 0; k < sl; k++) put(stamp[k]);
        bol_ = false;
      }
      put(c);
      if (c == '\n') bol_ = true;
    }
    portEXIT_CRITICAL(&mux_);
    return n;
  }

  using Print::write;

  // Everything written since byte position `from`, oldest first, and the position to ask from next time
  // (*totalOut). `from` 0 gives the whole ring. A `from` that has already been overwritten, or lies in the
  // future (the unit rebooted and the caller still holds the old count), gives the whole ring instead.
  // Copied in two memcpy()s so interrupts are off for microseconds only.
  String since(uint32_t from, uint32_t* totalOut) {
    char* tmp = (char*)malloc(SZ + 1);
    if (!tmp) { *totalOut = from; return String("(log: out of memory)\n"); }
    uint32_t n, total;
    portENTER_CRITICAL(&mux_);
    total = total_;
    const uint32_t oldest = total > SZ ? total - SZ : 0;
    if (from < oldest || from > total) from = oldest;
    n = total - from;
    const uint32_t at = from & (SZ - 1);
    const uint32_t first = SZ - at;                   // bytes from the start position up to the ring's end
    if (n <= first) {
      memcpy(tmp, ring_ + at, n);
    } else {
      memcpy(tmp, ring_ + at, first);
      memcpy(tmp + first, ring_, n - first);
    }
    portEXIT_CRITICAL(&mux_);
    tmp[n] = 0;
    String s(tmp);
    free(tmp);
    *totalOut = total;
    return s;
  }

 private:
  static const uint32_t SZ = 8192;                    // a power of two, so the position wraps cleanly
  char ring_[SZ];
  uint32_t total_ = 0;                                // bytes ever written
  bool bol_ = true;                                   // next character starts a line
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
  void put(char c) { ring_[total_ & (SZ - 1)] = c; total_++; }
};
static LogSink dlog;

// ---------------------------------------------------------------------------------------------
// Pins (all read from the stock firmware, see the table above)
// ---------------------------------------------------------------------------------------------
static const int PIN_LCD_SCLK = 26;
static const int PIN_LCD_MOSI = 14;
static const int PIN_LCD_MISO = -1;
static const int PIN_LCD_CS = 25;
static const int PIN_LCD_DC = 27;
static const int PIN_BL = 21;
static const int PIN_TOUCH_SDA = 4;
static const int PIN_TOUCH_SCL = 0;
static const int PIN_RADAR_TX = 22;    // ESP32 TX -> radar RX
static const int PIN_RADAR_RX = 23;    // radar TX -> ESP32 RX
static const int PIN_RADAR_OUT = 15;   // presence level, stock enables the internal pull-down
static const int PIN_T1_TX = 18;       // ESP32 TX -> Tuya T1 RX
static const int PIN_T1_RX = 19;
static const int PIN_RELAY1 = 32;
static const int PIN_RELAY2 = 33;
static const int PIN_CF = 35;          // power-meter pulse output
static const int PIN_CF_CTRL = 36;     // PCNT control input in the stock config

static const uint8_t TOUCH_ADDR = 0x38;
static const int LCD_W = 170, LCD_H = 320, LCD_XO = 35, LCD_YO = 0;

// RGB565 colours
#define C_BLACK 0x0000
#define C_WHITE 0xFFFF
#define C_RED 0xF800
#define C_GREEN 0x07E0
#define C_BLUE 0x001F
#define C_YELLOW 0xFFE0
#define C_GRAY 0x7BEF
#define C_DKGRAY 0x2104
#define C_ORANGE 0xFD20
#define C_CYAN 0x07FF

// ---------------------------------------------------------------------------------------------
// Run-time settings (change over serial; nothing is stored in flash)
// ---------------------------------------------------------------------------------------------
static uint32_t lcdHz = 40000000;      // stock value; `lcdhz 20000000` if the picture is noisy
static uint8_t lcdMode = 0;            // stock SPI mode 0
static uint8_t madctl = 0x00;          // stock rotation 0 -> MADCTL 0x00
static bool lcdInvert = true;          // stock sends INVON
static bool blInverted = false;        // polarity not bench-proven: flip with `blinv 1`
static uint8_t blPercent = 100;
static bool tFlipX = false, tFlipY = false, tSwap = false;

// Last bytes seen on a UART (declared up here so the IDE's generated prototypes can see the type).
struct Cap {
  uint8_t last[48];
  uint8_t n = 0;
  uint32_t total = 0;
  bool stream = false;
  void push(uint8_t b) {
    if (n < sizeof(last)) last[n++] = b;
    else { memmove(last, last + 1, sizeof(last) - 1); last[sizeof(last) - 1] = b; }
    total++;
  }
};

// ---------------------------------------------------------------------------------------------
// ST7789 over SPI as an Adafruit_GFX surface. Command list copied from the stock lcd_st7789_init.
// ---------------------------------------------------------------------------------------------
class L9Lcd : public Adafruit_GFX {
 public:
  L9Lcd() : Adafruit_GFX(LCD_W, LCD_H), _spi(HSPI) {}

  bool begin() {
    _spi.end();
    pinMode(PIN_LCD_CS, OUTPUT);
    digitalWrite(PIN_LCD_CS, HIGH);
    pinMode(PIN_LCD_DC, OUTPUT);
    digitalWrite(PIN_LCD_DC, HIGH);
    if (!_spi.begin(PIN_LCD_SCLK, PIN_LCD_MISO, PIN_LCD_MOSI, -1)) {
      dlog.println(F("lcd: SPI.begin failed"));
      return false;
    }
    // Stock has no reset pin (0xFF) and starts with COLMOD, so no hardware or software reset here.
    cmd(0x3A, 0x05);                                         // 16 bit colour
    { const uint8_t d[] = {0x0C, 0x0C, 0x00, 0x33, 0x33}; cmd(0xB2, d, 5); }
    cmd(0xB7, 0x35);
    cmd(0xBB, 0x19);
    cmd(0xC0, 0x2C);
    cmd(0xC2, 0x01);
    cmd(0xC3, 0x12);
    cmd(0xC4, 0x20);
    cmd(0xC6, 0x0F);
    { const uint8_t d[] = {0xA4, 0xA1}; cmd(0xD0, d, 2); }
    { const uint8_t d[] = {0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F,
                           0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23};
      cmd(0xE0, d, 14); }
    { const uint8_t d[] = {0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F,
                           0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23};
      cmd(0xE1, d, 14); }
    cmd(lcdInvert ? 0x21 : 0x20);    // stock: INVON
    cmd(0x11);                       // sleep out
    delay(120);
    cmd(0x29);                       // display on
    cmd(0x36, madctl);               // stock rotation 0 -> MADCTL 0x00
    delay(20);
    return true;
  }

  void drawPixel(int16_t x, int16_t y, uint16_t c) override { fillRectFast(x, y, 1, 1, c); }
  void writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) override { fillRectFast(x, y, w, h, c); }
  void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t c) override { fillRectFast(x, y, w, 1, c); }
  void writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t c) override { fillRectFast(x, y, 1, h, c); }
  void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) override { fillRectFast(x, y, w, h, c); }
  void fillScreen(uint16_t c) override { fillRectFast(0, 0, _width, _height, c); }

  // Copies a w x h RGB565 image (GFXcanvas16 layout: host byte order) to the panel in one burst.
  // Rows are byte-swapped through a small buffer because the ST7789 wants the high byte first.
  void blit565(int16_t x, int16_t y, int16_t w, int16_t h, const uint16_t* px) {
    if (!px || w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > _width || y + h > _height) return;
    static uint8_t row[2 * 170];
    if (w > 170) return;
    txBegin();
    setWindowRaw(x, y, x + w - 1, y + h - 1);
    for (int16_t j = 0; j < h; j++) {
      const uint16_t* p = px + (int32_t)j * w;
      for (int16_t i = 0; i < w; i++) {
        row[2 * i] = p[i] >> 8;
        row[2 * i + 1] = p[i] & 0xFF;
      }
      _spi.writeBytes(row, w * 2);
    }
    txEnd();
  }

 private:
  SPIClass _spi;

  static uint8_t modeConst(uint8_t m) {
    switch (m) {
      case 1: return SPI_MODE1;
      case 2: return SPI_MODE2;
      case 3: return SPI_MODE3;
      default: return SPI_MODE0;
    }
  }
  void txBegin() {
    _spi.beginTransaction(SPISettings(lcdHz, MSBFIRST, modeConst(lcdMode)));
    digitalWrite(PIN_LCD_CS, LOW);
  }
  void txEnd() {
    digitalWrite(PIN_LCD_CS, HIGH);
    _spi.endTransaction();
  }
  void cmdRaw(uint8_t c, const uint8_t* d = nullptr, uint8_t n = 0) {
    digitalWrite(PIN_LCD_DC, LOW);
    _spi.transfer(c);
    digitalWrite(PIN_LCD_DC, HIGH);
    if (n) _spi.writeBytes(d, n);
  }
  void cmd(uint8_t c, const uint8_t* d = nullptr, uint8_t n = 0) {
    txBegin();
    cmdRaw(c, d, n);
    txEnd();
  }
  void cmd(uint8_t c, uint8_t one) { cmd(c, &one, 1); }

  void setWindowRaw(int16_t x0, int16_t y0, int16_t x1, int16_t y1) {
    x0 += LCD_XO; x1 += LCD_XO;
    y0 += LCD_YO; y1 += LCD_YO;
    const uint8_t cx[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1};
    const uint8_t cy[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1};
    cmdRaw(0x2A, cx, 4);
    cmdRaw(0x2B, cy, 4);
    cmdRaw(0x2C);
  }
  void fillRectFast(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
    if (w < 0) { x += w + 1; w = -w; }
    if (h < 0) { y += h + 1; h = -h; }
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > _width) w = _width - x;
    if (y + h > _height) h = _height - y;
    if (w <= 0 || h <= 0) return;

    static uint8_t buf[1024];   // 512 pixels of one colour
    uint32_t left = (uint32_t)w * (uint32_t)h;
    const uint32_t first = left < 512 ? left : 512;
    for (uint32_t i = 0; i < first; i++) {
      buf[2 * i] = color >> 8;
      buf[2 * i + 1] = color & 0xFF;
    }
    txBegin();
    setWindowRaw(x, y, x + w - 1, y + h - 1);
    while (left) {
      const uint32_t n = left < 512 ? left : 512;
      _spi.writeBytes(buf, n * 2);
      left -= n;
    }
    txEnd();
  }
};

static L9Lcd lcd;
static bool lcdOk = false;

// ---------------------------------------------------------------------------------------------
// Backlight: LEDC 5 kHz, 13 bit on GPIO 21 (same as stock)
// ---------------------------------------------------------------------------------------------
static bool blAttached = false;
static const uint32_t BL_MAX = (1u << 13) - 1;

static void backlightApply() {
  if (!blAttached) {
    if (!ledcAttach(PIN_BL, 5000, 13)) {
      dlog.printf("backlight: ledcAttach failed on GPIO%d\n", PIN_BL);
      return;
    }
    blAttached = true;
  }
  uint32_t duty = (uint32_t)blPercent * BL_MAX / 100;
  if (blInverted) duty = BL_MAX - duty;
  ledcWrite(PIN_BL, duty);
}

// ---------------------------------------------------------------------------------------------
// Touch: FT5x06 / FT6336 polled over I2C (address 0x38, no INT pin in the stock config)
// ---------------------------------------------------------------------------------------------
static bool touchBusOk = false;
static uint32_t touchErrors = 0;
static int touchRawX = 0, touchRawY = 0;

static bool i2cReadReg(uint8_t reg, uint8_t* buf, size_t n) {
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)TOUCH_ADDR, (size_t)n) != n) return false;
  for (size_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

static void touchBegin() {
  Wire.end();
  Wire.begin(PIN_TOUCH_SDA, PIN_TOUCH_SCL, 100000);   // stock: 100 kHz
  Wire.setTimeOut(20);
}

static void touchScan() {
  dlog.printf("I2C scan on SDA=%d SCL=%d:\n", PIN_TOUCH_SDA, PIN_TOUCH_SCL);
  int found = 0;
  for (uint8_t a = 0x08; a < 0x78; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      dlog.printf("  device at 0x%02X\n", a);
      found++;
    }
  }
  if (!found) dlog.println(F("  nothing answered"));
  uint8_t id = 0, lib = 0, vend = 0;
  const bool ok = i2cReadReg(0xA3, &id, 1) && i2cReadReg(0xA6, &lib, 1) && i2cReadReg(0xA8, &vend, 1);
  touchBusOk = ok;
  if (ok) dlog.printf("  FocalTech: chip id 0xA3=0x%02X, firmware 0xA6=0x%02X, vendor 0xA8=0x%02X\n", id, lib, vend);
}

// Returns true while a finger is down; fills screen-space x/y.
static bool touchRead(int& x, int& y) {
  uint8_t b[5];
  if (!i2cReadReg(0x02, b, 5)) {
    touchBusOk = false;
    touchErrors++;
    return false;
  }
  touchBusOk = true;
  const uint8_t n = b[0] & 0x0F;
  if (n == 0 || n > 2) return false;
  int rx = ((b[1] & 0x0F) << 8) | b[2];
  int ry = ((b[3] & 0x0F) << 8) | b[4];
  touchRawX = rx;
  touchRawY = ry;
  if (tSwap) { const int t = rx; rx = ry; ry = t; }
  if (tFlipX) rx = (LCD_W - 1) - rx;
  if (tFlipY) ry = (LCD_H - 1) - ry;
  x = constrain(rx, 0, LCD_W - 1);
  y = constrain(ry, 0, LCD_H - 1);
  return true;
}

// ---------------------------------------------------------------------------------------------
// Power meter: rising edges on GPIO 35 (stock counts them with PCNT unit 2, filter 300 APB cycles)
// ---------------------------------------------------------------------------------------------
static volatile uint32_t cfPulses = 0;
static volatile uint32_t cfLastUs = 0;
static uint32_t cfWindowMs = 2000;     // our own averaging window (the stock read interval is NOT recovered)
static float cfDivisor = 5.0f;         // stock: f = (count per read) / 5.0 before the power formula
static float cfScale = 1.0f;           // calibration multiplier (`meter cal`)
static float meterHz = 0, meterWatts = 0;
static uint32_t meterLastMs = 0, meterLastCount = 0;
static bool meterWatch = false;

static void IRAM_ATTR cfIsr() {
  const uint32_t now = micros();
  if ((uint32_t)(now - cfLastUs) < 4) return;   // stock glitch filter: 300 APB cycles = 3.75 us
  cfLastUs = now;
  cfPulses = cfPulses + 1;
}

// Stock code @ 0x400E4438: f = pcnt_count / 5.0; P = f * (5.01047 - 1e-6 * f); below f = 1e-5 it stores 0.
// How long the stock waits between counter reads is NOT recovered (it is a multiple of a 200 ms queue
// timeout), so what "per read" means in seconds is unknown. We use pulses per second / cfDivisor as f,
// which equals the stock f if the stock reads once a second. Treat watts as uncalibrated until
// `meter cal <known watts>` has been run against a real load.
static float rawWatts(float f) { return f * (5.01047f - 1e-6f * f); }
static float fFromHz(float hz) { return hz / cfDivisor; }

static void meterTick() {
  const uint32_t now = millis();
  if (now - meterLastMs < cfWindowMs) return;
  const uint32_t c = cfPulses;
  const float secs = (now - meterLastMs) / 1000.0f;
  meterHz = (c - meterLastCount) / secs;
  meterWatts = cfScale * rawWatts(fFromHz(meterHz));
  meterLastCount = c;
  meterLastMs = now;
  if (meterWatch) {
    dlog.printf("meter: %.2f Hz  ~%.2f W  (total pulses %lu, ctrl GPIO36 = %d)\n", meterHz, meterWatts,
                  (unsigned long)c, digitalRead(PIN_CF_CTRL));
  }
}

// ---------------------------------------------------------------------------------------------
// Radar (UART2 9600) and Tuya T1 (UART1 115200): passive capture, nothing sent unless asked
// ---------------------------------------------------------------------------------------------
static Cap radarCap, t1Cap;   // struct Cap is defined near the top (Arduino auto-prototypes need it there)
static bool radarLevel = false;

static void pollUarts() {
  while (Serial2.available()) {
    const uint8_t b = Serial2.read();
    radarCap.push(b);
    if (radarCap.stream) dlog.printf("R%02X ", b);
  }
  while (Serial1.available()) {
    const uint8_t b = Serial1.read();
    t1Cap.push(b);
    if (t1Cap.stream) dlog.printf("T%02X ", b);
  }
}

static void pollRadarPin() {
  const bool v = digitalRead(PIN_RADAR_OUT);
  if (v != radarLevel) {
    radarLevel = v;
    dlog.printf("radar GPIO%d -> %s\n", PIN_RADAR_OUT, v ? "HIGH (presence?)" : "LOW");
  }
}

static void printCap(const char* name, Cap& c) {
  dlog.printf("%s: %lu bytes received, last %u:", name, (unsigned long)c.total, c.n);
  for (uint8_t i = 0; i < c.n; i++) dlog.printf(" %02X", c.last[i]);
  dlog.println();
}

// ---------------------------------------------------------------------------------------------
// I2C presence radar ("XBR"), found in Device 1's stock firmware (hciProcessTask @ 0x400E4E8C, init @ 0x400E5734).
// It shares the touch bus (SDA 4 / SCL 0, 100 kHz) at 7-bit address 0x71 and has to be programmed before its
// presence output, the same GPIO 15 the UART radar uses, means anything. Everything here is the stock's own
// sequence: identity check (write 0xC0 to register 35, read it back, 40 tries), fixed registers, the hold time in
// registers 31/30/29, more fixed registers, then threshold (24 low byte, 25 high byte) and light threshold (14).
// Stock default parameters: threshold 0x0300, light threshold 0xFF, hold 2 s (N = 20, hold = 100 * N ms).
// NOT implemented: the stock's extra block for a threshold of 255 or less (registers 119..122 and 118); the
// default path never uses it, so `xbr th` only accepts 256 and up.
// Runs from the loop task only (setup / loop / web handlers), the same task that polls the touch chip, so the
// bus needs no lock. A unit without this radar does not answer at 0x71 and xbrInit() just says so.
// ---------------------------------------------------------------------------------------------
static const uint8_t XBR_ADDR = 0x71;
struct XbrReg { uint8_t reg, val; };
static const XbrReg XBR_HEAD[] = {{2, 0x8C}, {3, 0x30}, {4, 0xA0}, {28, 0x55}, {11, 0x12}, {42, 0x0C}, {17, 0x85}, {18, 0x10}};
static const XbrReg XBR_TAIL[] = {{32, 0x00}, {33, 0xFA}, {34, 0x00}, {36, 0x60}, {24, 0x00}, {25, 0x80}, {26, 0x00}, {27, 0x02}, {19, 0x61}};
static bool xbrFound = false;          // answered the identity check
static bool xbrReady = false;          // every register write of the sequence was accepted
static uint16_t xbrTh = 0x0300;        // stock gain index 4; 0x0600 is index 5 and up (less sensitive)
static uint8_t xbrLight = 0xFF;        // register 14, stock default
static uint8_t xbrHoldN = 20;          // hold time = 100 * N ms; the radar keeps its output high this long after motion

static bool xbrWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(XBR_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

static bool xbrRead(uint8_t reg, uint8_t* v) {
  Wire.beginTransmission(XBR_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;                 // repeated start, as the stock's write-read does
  if (Wire.requestFrom((uint8_t)XBR_ADDR, (size_t)1) != 1) return false;
  *v = Wire.read();
  return true;
}

static void xbrStatus() {
  dlog.printf("xbr: found %d, ready %d | th 0x%04X, light %u, hold %u ms | presence GPIO%d = %s\n", xbrFound, xbrReady,
                (unsigned)xbrTh, (unsigned)xbrLight, (unsigned)xbrHoldN * 100, PIN_RADAR_OUT,
                digitalRead(PIN_RADAR_OUT) ? "HIGH" : "low");
  if (!xbrFound) return;
  static const uint8_t regs[] = {35, 24, 25, 14, 31, 30, 29};
  dlog.print(F("xbr regs (hex):"));
  for (uint8_t i = 0; i < sizeof(regs); i++) {
    uint8_t v = 0;
    if (xbrRead(regs[i], &v)) dlog.printf(" %02X=%02X", regs[i], v);
    else dlog.printf(" %02X=??", regs[i]);
  }
  dlog.println();
}

// Which radar this unit is using, for the web page and the Pi: "i2c" (found and programmed), "i2c-fail" (found, a
// register write failed) or "uart" (nothing at 0x71: the plain presence pin, as on Device 2).
static const char* radarKind() { return xbrReady ? "i2c" : (xbrFound ? "i2c-fail" : "uart"); }

// One-address probe: does anything acknowledge 0x71? Nothing is written to a unit that says no.
static bool xbrAcks() {
  Wire.beginTransmission(XBR_ADDR);
  return Wire.endTransmission() == 0;
}

static bool xbrInit() {
  xbrFound = xbrReady = false;
  uint8_t v = 0;
  for (int i = 0; i < 40 && !xbrFound; i++) {          // the stock allows the radar this long to wake up (40 x 10 ms)
    if (xbrAcks() && xbrWrite(35, 0xC0) && xbrRead(35, &v) && v == 0xC0) xbrFound = true;
    else delay(10);
  }
  if (!xbrFound) {
    dlog.println(F("xbr: no I2C radar at 0x71 (normal on a unit that only has the UART radar)"));
    return false;
  }
  bool ok = true;
  for (uint8_t i = 0; i < sizeof(XBR_HEAD) / sizeof(XBR_HEAD[0]); i++) ok = ok && xbrWrite(XBR_HEAD[i].reg, XBR_HEAD[i].val);
  const uint32_t hold = 3200UL * xbrHoldN;                            // 32 kHz ticks, 24 bits over registers 31 / 30 / 29
  ok = ok && xbrWrite(31, (uint8_t)(hold >> 16)) && xbrWrite(30, (uint8_t)(hold >> 8)) && xbrWrite(29, (uint8_t)hold);
  for (uint8_t i = 0; i < sizeof(XBR_TAIL) / sizeof(XBR_TAIL[0]); i++) ok = ok && xbrWrite(XBR_TAIL[i].reg, XBR_TAIL[i].val);
  ok = ok && xbrWrite(24, (uint8_t)(xbrTh & 0xFF)) && xbrWrite(25, (uint8_t)(xbrTh >> 8)) && xbrWrite(14, xbrLight);
  xbrReady = ok;
  dlog.println(ok ? F("xbr: I2C radar found and programmed") : F("xbr: I2C radar found, but a register write failed"));
  xbrStatus();
  return ok;
}

// ---------------------------------------------------------------------------------------------
// Relay lines (only touched after an explicit `relay arm`)
// ---------------------------------------------------------------------------------------------
static const bool AUTO_ARM_RELAY = true;   // unit is assembled: arm at boot (lines start LOW)
static bool relayArmed = false;
static bool relay1 = false, relay2 = false;

static void relayArm() {
  pinMode(PIN_RELAY1, OUTPUT);
  pinMode(PIN_RELAY2, OUTPUT);
  digitalWrite(PIN_RELAY1, LOW);
  digitalWrite(PIN_RELAY2, LOW);
  relay1 = relay2 = false;
  relayArmed = true;
  dlog.println(F("relay: ARMED. GPIO32 and GPIO33 are outputs, both low."));
}

static bool swOn = false;       // the logical switch the UI shows and the touch screen toggles
static uint8_t swMap = 1;       // which relay line(s) the switch drives: 1 = GPIO32, 2 = GPIO33, 3 = both

static void relaySet(int ch, bool on) {
  if (!relayArmed) { dlog.println(F("relay: not armed. Type `relay arm` first")); return; }
  if (ch == 1) { relay1 = on; digitalWrite(PIN_RELAY1, on ? HIGH : LOW); }
  else { relay2 = on; digitalWrite(PIN_RELAY2, on ? HIGH : LOW); }
  dlog.printf("relay %d -> %s (GPIO%d %s)\n", ch, on ? "ON" : "OFF", ch == 1 ? PIN_RELAY1 : PIN_RELAY2,
                on ? "HIGH" : "LOW");
  swOn = relay1 || relay2;      // the UI follows the real outputs, also when driven from serial
}

// Drives whatever swMap selects. Lines outside the map are forced off.
static void setSwitch(bool on) {
  if (!relayArmed) { dlog.println(F("switch: relay not armed")); return; }
  relaySet(1, on && (swMap & 1));
  relaySet(2, on && (swMap & 2));
  swOn = on;
}

// ---------------------------------------------------------------------------------------------
// Run timer, motion trigger ("Sens On"), colour theme and the settings saved in flash.
//   Timer: the relay switches off by itself when it ends. timerMin is the length it was started with.
//   Tap sequence on the screen (top half): off -> 60 min -> 30 -> 20 -> 10 -> always on -> 60 ...
//   so the default first tap is a 60 minute run, and "always on" is only reached by tapping on.
//   Sens On: when enabled, a NEW presence edge on the radar pin (relay off) switches the relay on for
//   sensMin minutes. Motion keeps pushing that timer out, so it ends sensMin after the LAST motion.
//   A manual OFF (screen, web, serial) blocks the sensor until the room has been clear for 15 s, so a
//   person standing in the room cannot switch it straight back on.
//   Saved in NVS namespace "d2": sens, smin, theme (Web.ino saves the other keys in the same namespace).
// ---------------------------------------------------------------------------------------------
constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

struct Theme { const char* name; uint16_t accent, ink; };
static const Theme THEMES[4] = {
  {"Orange", rgb565(245, 166, 35), rgb565(42, 27, 0)},
  {"Green", rgb565(74, 222, 128), rgb565(4, 38, 18)},
  {"Blue", rgb565(77, 148, 255), rgb565(5, 20, 52)},
  {"Grey", rgb565(176, 182, 190), rgb565(22, 25, 29)},
};

static Preferences d2Prefs;
static bool timerActive = false;
static uint32_t timerEndMs = 0;
static uint16_t timerMin = 0;
static bool timerBySensor = false;
static bool sensOn = false;
static uint8_t sensMin = 10;           // 1..60
static uint8_t themeIdx = 0;           // 0 orange, 1 green, 2 blue, 3 grey
static uint8_t lockMode = 0;           // 0 unlocked, 1 locked ON, 2 locked OFF. Never saved (see lockSet)
static uint16_t uiAccent = THEMES[0].accent;
static uint16_t uiInk = THEMES[0].ink;
static bool sensBlocked = false, sensPrev = false;
static uint32_t sensLastHighMs = 0;
static bool uiDirty = false;           // theme changed: the screen repaints on the next loop

static void themeApply(uint8_t t) {
  if (t > 3) t = 0;
  themeIdx = t;
  uiAccent = THEMES[t].accent;
  uiInk = THEMES[t].ink;
  uiDirty = true;
}

static void settingsLoad() {
  d2Prefs.begin("d2", false);
  sensOn = d2Prefs.getBool("sens", false);
  const uint8_t m = d2Prefs.getUChar("smin", 10);
  const uint8_t t = d2Prefs.getUChar("theme", 0);
  d2Prefs.end();
  sensMin = (m >= 1 && m <= 60) ? m : 10;
  themeApply(t);
}

static void settingsSave() {
  d2Prefs.begin("d2", false);
  d2Prefs.putBool("sens", sensOn);
  d2Prefs.putUChar("smin", sensMin);
  d2Prefs.putUChar("theme", themeIdx);
  d2Prefs.end();
}

static void timerCancel() {
  timerActive = false;
  timerMin = 0;
  timerBySensor = false;
}

static void timerStart(uint16_t minutes, bool bySensor) {
  if (!relayArmed) return;
  if (lockMode) { dlog.println(F("[lock] locked: run timer refused")); return; }
  if (minutes < 1) { timerCancel(); return; }
  setSwitch(true);
  timerMin = minutes;
  timerBySensor = bySensor;
  timerEndMs = millis() + (uint32_t)minutes * 60000UL;
  timerActive = true;
  dlog.printf("[timer] %u min%s\n", (unsigned)minutes, bySensor ? " (motion)" : "");
}

static int32_t timerLeftSec() {
  if (!timerActive) return 0;
  const int32_t l = (int32_t)(timerEndMs - millis()) / 1000;
  return l < 0 ? 0 : l;
}

// ---- Lock On / Lock Off: pins the relay on (a party) or off, whatever else asks.
//   While locked, every way of switching it is refused: the touch screen, the web page's power and timer,
//   Sens On, and the serial relay commands. All of them end in setSwitch() through the guarded functions
//   below (timerStart, manualOff, cycleOn) or check lockMode themselves.
//   Deliberately NOT saved: a reboot always leaves the relay off (the rule since the first flash), and a
//   saved Lock On would have to switch the relay on at boot. So a power cut or a reboot clears the lock.
//   The one thing that still switches a locked relay is a firmware update: it must turn the relay off first.
static const char* lockName() {
  return lockMode == 1 ? "Locked on" : (lockMode == 2 ? "Locked off" : "Unlocked");
}

static void lockReapply() {                       // put the relay where the lock says (after `relay arm`)
  if (!relayArmed) return;
  if (lockMode == 1) setSwitch(true);
  else if (lockMode == 2) setSwitch(false);
}

static void lockSet(uint8_t m) {
  if (m > 2) m = 0;
  lockMode = m;
  timerCancel();                                   // a lock replaces any running timer
  lockReapply();
  sensBlocked = true;                              // unlocking must not let a person in the room switch it at once
  uiDirty = true;
  dlog.printf("[lock] %s\n", lockName());
}

// Any OFF the user asked for: cancels the timer and holds the sensor off until the room is clear.
static void manualOff() {
  if (lockMode) { dlog.printf("[lock] %s: off refused\n", lockName()); return; }
  timerCancel();
  if (relayArmed) setSwitch(false);
  sensBlocked = true;
}

// Tap on the top half of the card.
static void cycleOn() {
  if (!relayArmed) return;
  if (lockMode) { dlog.printf("[lock] %s: tap ignored\n", lockName()); return; }
  static const uint16_t steps[4] = {60, 30, 20, 10};   // the default first tap is the longest: 60 min
  if (!swOn || !timerActive || timerBySensor) {
    // off -> 60 min; always on -> back to 60 min; a motion-started run -> take over with a 60 min run
    timerStart(steps[0], false);
    return;
  }
  for (uint8_t i = 0; i < 4; i++) {         // running a manual timer: step down to the next shorter one
    if (steps[i] < timerMin) { timerStart(steps[i], false); return; }
  }
  timerCancel();                            // shorter than 10 min is not offered: past the last step = always on
  dlog.println(F("[timer] always on"));
}

static void timerTick() {
  if (timerActive && !swOn) timerCancel();                       // switched off by any route
  if (timerActive && (int32_t)(millis() - timerEndMs) >= 0) {    // rollover-safe
    dlog.println(F("[timer] finished, switching off"));
    timerCancel();
    setSwitch(false);
  }
}

static void sensTick() {
  const uint32_t now = millis();
  if (radarLevel) sensLastHighMs = now;
  if (sensBlocked && !radarLevel && now - sensLastHighMs >= 15000) sensBlocked = false;
  const bool rise = radarLevel && !sensPrev;
  sensPrev = radarLevel;
  if (!sensOn || !relayArmed || lockMode) return;   // a lock pauses Sens On
  if (radarLevel && timerActive && timerBySensor) timerEndMs = now + (uint32_t)sensMin * 60000UL;
  if (rise && !swOn && !sensBlocked) {
    dlog.println(F("[sens] motion: relay on"));
    timerStart(sensMin, true);
  }
}

// ---------------------------------------------------------------------------------------------
// UI: the slider switch from "ui ideas/5-fan-on.png" (170 x 320 portrait).
//   A rounded card holds one big thumb at the top (ON, theme colour) or the bottom (OFF, grey).
//   Tap the TOP half of the card: 60 min, then 30 / 20 / 10 min, then always on. Tap the BOTTOM half: off.
//   The thumb's small text shows the countdown ("9 min left"), "Always on", or "Sens on - 10 min" when off.
//   Full-brightness ON = someone turned it on (manual). Dim ON with a bright icon = motion turned it on
//   (sense mode, text "Motion  N min"). A tap on the top half takes a sense run over as a manual 60 min run.
//   Bottom bar: motion (green while the radar sees presence), Wi-Fi (green up, red + slash down), gear =
//   the settings screen. The thumb is drawn into an off-screen canvas and blitted at each new y, so it
//   slides without flicker; only the strip it has just left is repainted.
// ---------------------------------------------------------------------------------------------
static const uint16_t UI_BG = rgb565(11, 13, 16);
static const uint16_t UI_CARD = rgb565(20, 23, 26);
static const uint16_t UI_THUMB_OFF = rgb565(35, 39, 43);
static const uint16_t UI_GREY = rgb565(107, 112, 117);
static const uint16_t UI_GREEN = rgb565(74, 222, 128);
static const uint16_t UI_RED = rgb565(239, 68, 68);
static const uint16_t UI_LINE = rgb565(28, 31, 35);
static const uint16_t UI_WHITE = rgb565(232, 235, 238);
static const uint16_t UI_TRACK = rgb565(52, 57, 63);
static const uint16_t UI_KNOB = rgb565(150, 156, 162);

static const int CARD_X = 8, CARD_Y = 8, CARD_W = 154, CARD_H = 264, CARD_R = 16;
static const int TH_X = 14, TH_W = 142, TH_H = 122, TH_R = 12;
static const int TH_TOP = 14, TH_BOT = 144;                 // thumb y when ON / OFF (bottom edge 266)
static const int BAR_Y = 281, ICON_Y = 300;
static const int ICON_MOTION_X = 28, ICON_WIFI_X = 85, ICON_SET_X = 141;

static GFXcanvas16* thumbCanvas = nullptr;
static bool thumbLook = false;           // what the canvas shows (true = ON look)
static int thumbY = TH_BOT, thumbTarget = TH_BOT, thumbDrawnY = -1;
static bool swShown = false;             // the switch state the screen has accepted
static int8_t hintShown = -1;            // 1 = "Off" hint under an ON thumb, 0 = "On" hint above an OFF thumb
static int8_t wifiShown = -1, motionShown = -1;
static bool uiDrawn = false;
static uint8_t uiScreen = 0;             // 0 = the switch, 1 = settings
static uint32_t lastAnimMs = 0, lastSubMs = 0, lastUiTouchMs = 0;
static bool thumbSense = false;          // the ON thumb is drawn in the dim "sense mode" look (motion started the run)
static char thumbSub[24] = "";           // the small text under On / Off on the thumb

static void drawSettings();              // defined with the settings screens below
static void redrawScreen();              // repaints whichever screen is showing

static bool haveCanvas() { return thumbCanvas && thumbCanvas->getBuffer(); }

// One fan blade: a chain of circles that widens toward the tip (stroke = outer circles, then the same
// chain shrunk by 2 px in the body colour on top).
static void bladeChain(Adafruit_GFX& g, int cx, int cy, float ang, uint16_t col, int shrink) {
  const float ca = cosf(ang), sa = sinf(ang);
  for (int i = 0; i <= 12; i++) {
    const float t = i / 12.0f;
    const float d = 4.0f + 8.0f * t;
    const int r = (int)(3.0f + 3.0f * t + 0.5f) - shrink;
    if (r > 0) g.fillCircle(cx + (int)lroundf(ca * d), cy + (int)lroundf(sa * d), r, col);
  }
}

static void drawFan(Adafruit_GFX& g, int cx, int cy, uint16_t fg, uint16_t bg) {
  for (int k = 0; k < 3; k++) bladeChain(g, cx, cy, (-90 + 120 * k) * DEG_TO_RAD, fg, 0);
  for (int k = 0; k < 3; k++) bladeChain(g, cx, cy, (-90 + 120 * k) * DEG_TO_RAD, bg, 2);
  g.fillCircle(cx, cy, 7, fg);
  g.fillCircle(cx, cy, 5, bg);
  g.fillCircle(cx, cy, 2, fg);
}

// The small text for a thumb look: countdown / always on when ON, the sensor setting when OFF.
static void subFor(bool look, char* out, size_t n) {
  out[0] = 0;
  if (lockMode) {                                           // a lock replaces the timer text
    snprintf(out, n, "%s", lockName());
    return;
  }
  if (look) {
    if (timerActive) {
      long m = (long)((timerLeftSec() + 59) / 60);
      if (m < 1) m = 1;
      if (timerBySensor) snprintf(out, n, "Motion  %ld min", m);
      else snprintf(out, n, "%ld min left", m);
    } else {
      snprintf(out, n, "Always on");
    }
  } else if (sensOn) {
    snprintf(out, n, "Sens on - %u min", (unsigned)sensMin);
  }
}

// True while the relay is on because MOTION started it (Sens On), not because someone tapped it.
static bool senseNow() { return swOn && timerActive && timerBySensor; }
static bool senseNowFlag() { return senseNow(); }          // for Web.ino (the state JSON)

// pctA percent of colour a mixed with the rest of b (both RGB565).
static uint16_t mix565(uint16_t a, uint16_t b, uint8_t pctA) {
  const uint32_t pb = 100 - pctA;
  const uint32_t r = (((a >> 11) & 31) * pctA + ((b >> 11) & 31) * pb) / 100;
  const uint32_t g = (((a >> 5) & 63) * pctA + ((b >> 5) & 63) * pb) / 100;
  const uint32_t bl = ((a & 31) * pctA + (b & 31) * pb) / 100;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

// The thumb with its fan icon and label, drawn at (ox, oy) on any surface (canvas or the LCD itself).
//   ON by hand (manual):  full theme colour body, dark icon and text.
//   ON by motion (sense): dim body (40% theme colour into the card colour), icon and text in the full theme
//                         colour, so the two are told apart at a glance and the sense run never looks "stuck on".
//   OFF:                  grey.
static void renderThumb(Adafruit_GFX& g, int ox, int oy, bool on) {
  const bool sense = on && thumbSense;
  const uint16_t body = !on ? UI_THUMB_OFF : (sense ? mix565(uiAccent, UI_CARD, 40) : uiAccent);
  const uint16_t ink = !on ? UI_GREY : (sense ? uiAccent : uiInk);
  g.fillRect(ox, oy, TH_W, TH_H, UI_CARD);                  // corners match the card behind
  g.fillRoundRect(ox, oy, TH_W, TH_H, TH_R, body);
  drawFan(g, ox + TH_W / 2, oy + 46, ink, body);
  const char* txt = on ? "On" : "Off";
  int16_t x1, y1;
  uint16_t w, h;
  g.setFont(&FreeSans9pt7b);
  g.setTextSize(1);
  g.getTextBounds(txt, 0, 0, &x1, &y1, &w, &h);
  g.setTextColor(ink);
  g.setCursor(ox + (TH_W - (int)w) / 2 - x1, oy + 88);
  g.print(txt);
  g.setFont();
  if (thumbSub[0]) {
    g.setTextSize(1);
    g.setTextColor(ink);
    g.setCursor(ox + (TH_W - (int)strlen(thumbSub) * 6) / 2, oy + 102);
    g.print(thumbSub);
  }
}

// Repaint the thumb where it stands (its small text changed).
static void redrawThumb() {
  if (haveCanvas()) {
    renderThumb(*thumbCanvas, 0, 0, thumbLook);
    lcd.blit565(TH_X, thumbY, TH_W, TH_H, thumbCanvas->getBuffer());
  } else {
    renderThumb(lcd, TH_X, thumbY, thumbLook);
  }
}

// Paint the thumb at y and repaint only the strip it left behind.
static void moveThumb(int ny) {
  const bool look = (ny + TH_H / 2) < (CARD_Y + CARD_H / 2);
  if (look != thumbLook) {
    thumbLook = look;
    thumbSense = look && senseNow();
    subFor(look, thumbSub, sizeof thumbSub);
    if (haveCanvas()) renderThumb(*thumbCanvas, 0, 0, look);
  }
  const int oy = thumbDrawnY;
  if (haveCanvas()) lcd.blit565(TH_X, ny, TH_W, TH_H, thumbCanvas->getBuffer());
  else renderThumb(lcd, TH_X, ny, thumbLook);               // no memory for the canvas: slower, flickers
  if (oy >= 0 && oy != ny) {
    if (abs(ny - oy) >= TH_H) lcd.fillRect(TH_X, oy, TH_W, TH_H, UI_CARD);
    else if (ny > oy) lcd.fillRect(TH_X, oy, TH_W, ny - oy, UI_CARD);
    else lcd.fillRect(TH_X, ny + TH_H, TH_W, oy - ny, UI_CARD);
  }
  thumbDrawnY = ny;
}

// Repaints the thumb only when its small text or its look (manual / sense) changed. The text changes about
// once a minute while a timer runs; the look changes when motion starts a run or a tap takes it over.
static void refreshSub() {
  if (thumbY != thumbTarget) return;                        // mid-slide: the slide repaints it
  char t[24];
  subFor(thumbLook, t, sizeof t);
  const bool sense = thumbLook && senseNow();
  if (!strcmp(t, thumbSub) && sense == thumbSense) return;
  strcpy(thumbSub, t);
  thumbSense = sense;
  redrawThumb();
}

// The faint hint of the other state: "Off" + down chevron under an ON thumb, up chevron + "On" above an OFF one.
static void clearHint() {
  if (hintShown == 1) lcd.fillRect(40, 178, 90, 44, UI_CARD);
  else if (hintShown == 0) lcd.fillRect(40, 56, 90, 44, UI_CARD);
  hintShown = -1;
}

static void chevron(int cx, int y, bool down) {
  const int ya = down ? y : y + 5, yb = down ? y + 5 : y;
  for (int t = 0; t < 2; t++) {
    lcd.drawLine(cx - 5, ya + t, cx, yb + t, UI_GREY);
    lcd.drawLine(cx, yb + t, cx + 5, ya + t, UI_GREY);
  }
}

static void drawHint(bool thumbOn) {
  clearHint();
  if (lockMode) return;                                     // locked: no hint to tap the other state
  lcd.setFont();
  lcd.setTextSize(1);
  lcd.setTextColor(UI_GREY, UI_CARD);
  if (thumbOn) {
    lcd.setCursor(CARD_X + CARD_W / 2 - 9, 192);
    lcd.print("Off");
    chevron(CARD_X + CARD_W / 2, 211, true);
    hintShown = 1;
  } else {
    chevron(CARD_X + CARD_W / 2, 63, false);
    lcd.setCursor(CARD_X + CARD_W / 2 - 6, 79);
    lcd.print("On");
    hintShown = 0;
  }
}

// ---- bottom bar icons (each repaints only its own box) ----
static void iconBox(int cx) { lcd.fillRect(cx - 13, ICON_Y - 12, 26, 24, UI_BG); }

static void arcPts(int cx, int cy, int r, int a0, int a1, uint16_t col) {
  for (int a = a0; a <= a1; a += 3) {
    const float rad = a * DEG_TO_RAD;
    lcd.fillRect(cx + (int)lroundf(cosf(rad) * r) - 1, cy + (int)lroundf(sinf(rad) * r) - 1, 2, 2, col);
  }
}

static void drawWifiIcon(bool up) {
  const uint16_t c = up ? UI_GREEN : UI_RED;
  iconBox(ICON_WIFI_X);
  const int cy = ICON_Y + 5;
  lcd.fillCircle(ICON_WIFI_X, cy, 2, c);
  for (int r = 4; r <= 12; r += 4) arcPts(ICON_WIFI_X, cy, r, 228, 312, c);
  if (!up) {                                                   // slash, so it also reads without colour
    lcd.drawLine(ICON_WIFI_X - 8, ICON_Y - 8, ICON_WIFI_X + 8, ICON_Y + 8, c);
    lcd.drawLine(ICON_WIFI_X - 8, ICON_Y - 7, ICON_WIFI_X + 8, ICON_Y + 9, c);
  }
  wifiShown = up ? 1 : 0;
}

static void drawMotionIcon(bool on) {                        // person: head + shoulders
  const uint16_t c = on ? UI_GREEN : UI_GREY;
  iconBox(ICON_MOTION_X);
  lcd.fillCircle(ICON_MOTION_X, ICON_Y - 4, 3, c);
  lcd.fillRoundRect(ICON_MOTION_X - 6, ICON_Y + 1, 12, 8, 4, c);
  motionShown = on ? 1 : 0;
}

static void drawGearIcon() {                                 // opens the settings screen
  const int cx = ICON_SET_X, cy = ICON_Y;
  iconBox(cx);
  for (int i = 0; i < 8; i++) {
    const float a = i * 45 * DEG_TO_RAD;
    lcd.fillCircle(cx + (int)lroundf(cosf(a) * 6), cy + (int)lroundf(sinf(a) * 6), 2, UI_GREY);
  }
  lcd.fillCircle(cx, cy, 5, UI_GREY);
  lcd.fillCircle(cx, cy, 2, UI_BG);
}

static void drawUi() {
  if (!lcdOk) return;
  if (!thumbCanvas) thumbCanvas = new GFXcanvas16(TH_W, TH_H);
  uiScreen = 0;
  uiDirty = false;
  lcd.fillScreen(UI_BG);
  lcd.fillRoundRect(CARD_X, CARD_Y, CARD_W, CARD_H, CARD_R, UI_CARD);
  lcd.fillRect(0, BAR_Y, LCD_W, 1, UI_LINE);
  swShown = swOn;
  thumbLook = swOn;
  thumbY = thumbTarget = swOn ? TH_TOP : TH_BOT;
  thumbDrawnY = -1;
  thumbSense = thumbLook && senseNow();
  subFor(thumbLook, thumbSub, sizeof thumbSub);
  if (haveCanvas()) renderThumb(*thumbCanvas, 0, 0, thumbLook);
  hintShown = -1;
  moveThumb(thumbY);
  drawHint(swOn);
  drawGearIcon();
  drawWifiIcon(WiFi.status() == WL_CONNECTED);
  drawMotionIcon(radarLevel);
  uiDrawn = true;
}

// Called every loop: follows switch changes made elsewhere (web page, timer, sensor, serial), animates
// the thumb, and keeps the status icons and the thumb's small text current. Nothing is repainted unless
// something changed.
static void uiTick() {
  if (!lcdOk) return;
  if (uiDirty && uiDrawn) {                                 // theme / sensor / lock changed from elsewhere
    redrawScreen();
    return;
  }
  if (!uiDrawn) return;
  const uint32_t now = millis();
  if (uiScreen >= 1) {                                      // a settings screen: back to the switch after 30 s idle
    if (now - lastUiTouchMs > 30000) drawUi();
    return;
  }
  if (swOn != swShown) {
    swShown = swOn;
    clearHint();
    thumbTarget = swOn ? TH_TOP : TH_BOT;
  }
  if (thumbY != thumbTarget && now - lastAnimMs >= 14) {
    lastAnimMs = now;
    const int diff = thumbTarget - thumbY;
    int step = abs(diff) / 3;
    if (step < 5) step = 5;
    thumbY = (abs(diff) <= step) ? thumbTarget : thumbY + (diff > 0 ? step : -step);
    moveThumb(thumbY);
    if (thumbY == thumbTarget) drawHint(swOn);
  }
  if (now - lastSubMs >= 250) {
    lastSubMs = now;
    refreshSub();
  }
  const int8_t wf = (WiFi.status() == WL_CONNECTED) ? 1 : 0;
  if (wf != wifiShown) drawWifiIcon(wf);
  const int8_t mo = radarLevel ? 1 : 0;
  if (mo != motionShown) drawMotionIcon(mo);
}

static void testPattern() {
  if (!lcdOk) return;
  lcd.fillScreen(C_BLACK);
  const int bw = LCD_W / 5;
  const uint16_t col[5] = {C_RED, C_GREEN, C_BLUE, C_WHITE, C_BLACK};
  const char* nm[5] = {"R", "G", "B", "W", "K"};
  for (int i = 0; i < 5; i++) {
    lcd.fillRect(i * bw, 20, bw, LCD_H - 40, col[i]);
    lcd.setTextSize(2);
    lcd.setTextColor(i == 3 ? C_BLACK : C_WHITE, col[i]);
    lcd.setCursor(i * bw + bw / 2 - 5, LCD_H / 2 - 8);
    lcd.print(nm[i]);
  }
  lcd.drawRect(0, 0, LCD_W, LCD_H, C_WHITE);
  lcd.fillRect(0, 0, 14, 14, C_RED);
  lcd.fillRect(LCD_W - 14, 0, 14, 14, C_GREEN);
  lcd.fillRect(0, LCD_H - 14, 14, 14, C_BLUE);
  lcd.fillRect(LCD_W - 14, LCD_H - 14, 14, 14, C_YELLOW);
  uiDrawn = false;
  dlog.println(F("test pattern: bars R G B W K; corners red/green (top), blue/yellow (bottom). `ui` returns."));
}

// ---------------------------------------------------------------------------------------------
// Settings: the gear opens a short menu with a sub-page per feature, so new features fit without
// crowding one screen. uiScreen: 1 = menu, 2 = Sens On, 3 = Color, 4 = Lock.
//   Menu:  Sens On > | Color > | Lock >   (room for a fourth row). Done returns to the switch.
//   Pages: the back arrow (top left) returns to the menu; 30 s without a touch returns to the switch.
// Sens On and the colour are saved at once. The lock is deliberately NOT saved (see lockSet()).
// ---------------------------------------------------------------------------------------------
static const int MENU_ROW_Y0 = 48, MENU_ROW_STEP = 58, MENU_ROW_H = 52, MENU_ROWS = 3;
static const int DONE_Y = 282, DONE_H = 30;
static const int ROW_A_Y = 52, ROW_A_H = 56;       // Sens page: the toggle
static const int ROW_B_Y = 116, ROW_B_H = 64;      // Sens page: the run time
static const int SW_X[4] = {51, 119, 51, 119};     // Color page: 2 x 2 swatches
static const int SW_Y[4] = {104, 104, 184, 184};
static const int LOCK_ROW_Y0 = 52, LOCK_ROW_STEP = 62, LOCK_ROW_H = 54;
static const uint8_t SENS_STEPS[8] = {1, 5, 10, 15, 20, 30, 45, 60};

static void textL(int x, int base, const char* s, uint16_t fg) {
  lcd.setFont(&FreeSans9pt7b);
  lcd.setTextSize(1);
  lcd.setTextColor(fg);
  lcd.setCursor(x, base);
  lcd.print(s);
  lcd.setFont();
}

static void textC(int cx, int base, const char* s, uint16_t fg) {
  int16_t x1, y1;
  uint16_t w, h;
  lcd.setFont(&FreeSans9pt7b);
  lcd.setTextSize(1);
  lcd.getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  lcd.setTextColor(fg);
  lcd.setCursor(cx - (int)w / 2 - x1, base);
  lcd.print(s);
  lcd.setFont();
}

static void smallText(int x, int y, const char* s, uint16_t fg) {
  lcd.setFont();
  lcd.setTextSize(1);
  lcd.setTextColor(fg);
  lcd.setCursor(x, y);
  lcd.print(s);
}

static void drawHeader(const char* title) {
  lcd.fillScreen(UI_BG);
  for (int t = 0; t < 2; t++) {                             // back chevron, two pixels thick
    lcd.drawLine(20, 14 + t, 12, 22 + t, UI_GREY);
    lcd.drawLine(12, 22 + t, 20, 30 + t, UI_GREY);
  }
  textL(32, 29, title, UI_WHITE);
}

static void chevR(int x, int cy, uint16_t col) {            // ">" at the right of a menu row
  for (int t = 0; t < 2; t++) {
    lcd.drawLine(x, cy - 6 + t, x + 5, cy + t, col);
    lcd.drawLine(x + 5, cy + t, x, cy + 6 + t, col);
  }
}

static void drawPadlock(int cx, int cy, uint16_t col) {      // small padlock: shackle + body
  lcd.drawRoundRect(cx - 4, cy - 8, 9, 11, 4, col);
  lcd.drawRoundRect(cx - 3, cy - 7, 7, 9, 3, col);
  lcd.fillRoundRect(cx - 7, cy - 1, 15, 11, 3, col);
  lcd.fillCircle(cx, cy + 4, 2, UI_CARD);
}

static void drawMenuRow(int i, const char* title, const char* sub) {
  const int y = MENU_ROW_Y0 + i * MENU_ROW_STEP;
  lcd.fillRoundRect(8, y, 154, MENU_ROW_H, 12, UI_CARD);
  textL(18, y + 23, title, UI_WHITE);
  smallText(18, y + 33, sub, UI_GREY);
  chevR(148, y + MENU_ROW_H / 2, UI_GREY);
}

static void drawSettings() {
  if (!lcdOk) return;
  uiScreen = 1;
  uiDirty = false;
  uiDrawn = true;
  lastUiTouchMs = millis();
  drawHeader("Settings");
  char b[20];
  if (sensOn) snprintf(b, sizeof b, "On - %u min", (unsigned)sensMin);
  else snprintf(b, sizeof b, "Off");
  drawMenuRow(0, "Sens On", b);
  drawMenuRow(1, "Color", THEMES[themeIdx].name);
  lcd.fillCircle(130, MENU_ROW_Y0 + MENU_ROW_STEP + MENU_ROW_H / 2, 7, uiAccent);   // the current colour
  drawMenuRow(2, "Lock", lockName());
  drawPadlock(130, MENU_ROW_Y0 + 2 * MENU_ROW_STEP + MENU_ROW_H / 2 - 1, lockMode ? uiAccent : UI_GREY);
  lcd.fillRoundRect(8, DONE_Y, 154, DONE_H, 12, uiAccent);
  textC(85, DONE_Y + 21, "Done", uiInk);
}

static void drawRowSens() {
  lcd.fillRoundRect(8, ROW_A_Y, 154, ROW_A_H, 12, UI_CARD);
  textL(18, 76, "Enabled", UI_WHITE);
  smallText(18, 90, "Motion turns it on", UI_GREY);
  const int tx = 110, ty = 58, tw = 44, th = 24;            // toggle
  lcd.fillRoundRect(tx, ty, tw, th, th / 2, sensOn ? uiAccent : UI_TRACK);
  lcd.fillCircle(sensOn ? tx + tw - 12 : tx + 12, ty + th / 2, 9, sensOn ? UI_WHITE : UI_KNOB);
}

static void drawRowTime() {
  char buf[12];
  lcd.fillRoundRect(8, ROW_B_Y, 154, ROW_B_H, 12, UI_CARD);
  textL(18, 138, "Run time", sensOn ? UI_WHITE : UI_GREY);
  lcd.fillCircle(34, 160, 14, UI_THUMB_OFF);                // minus
  lcd.fillRect(28, 159, 12, 3, UI_WHITE);
  lcd.fillCircle(136, 160, 14, UI_THUMB_OFF);               // plus
  lcd.fillRect(130, 159, 12, 3, UI_WHITE);
  lcd.fillRect(134, 154, 3, 12, UI_WHITE);
  snprintf(buf, sizeof buf, "%u min", (unsigned)sensMin);
  textC(85, 166, buf, sensOn ? uiAccent : UI_GREY);
}

static void drawSensPage() {
  if (!lcdOk) return;
  uiScreen = 2;
  uiDirty = false;
  uiDrawn = true;
  lastUiTouchMs = millis();
  drawHeader("Sens On");
  drawRowSens();
  drawRowTime();
  smallText(14, 196, "Motion turns the relay on.", UI_GREY);
  smallText(14, 208, "It switches off this long", UI_GREY);
  smallText(14, 220, "after the last motion.", UI_GREY);
  if (lockMode) smallText(14, 244, "Paused while locked.", uiAccent);
}

static void drawColorPage() {
  if (!lcdOk) return;
  uiScreen = 3;
  uiDirty = false;
  uiDrawn = true;
  lastUiTouchMs = millis();
  drawHeader("Color");
  for (int i = 0; i < 4; i++) {
    if (i == themeIdx) lcd.fillCircle(SW_X[i], SW_Y[i], 27, UI_WHITE);   // ring around the chosen one
    lcd.fillCircle(SW_X[i], SW_Y[i], 23, THEMES[i].accent);
    smallText(SW_X[i] - (int)strlen(THEMES[i].name) * 3, SW_Y[i] + 34, THEMES[i].name,
              i == themeIdx ? UI_WHITE : UI_GREY);
  }
}

static void drawLockPage() {
  static const char* const T[3] = {"Unlocked", "Lock On", "Lock Off"};
  static const char* const S[3] = {"Normal control", "Stays on", "Stays off"};
  if (!lcdOk) return;
  uiScreen = 4;
  uiDirty = false;
  uiDrawn = true;
  lastUiTouchMs = millis();
  drawHeader("Lock");
  for (int i = 0; i < 3; i++) {
    const int y = LOCK_ROW_Y0 + i * LOCK_ROW_STEP, cy = y + LOCK_ROW_H / 2;
    const bool sel = (i == lockMode);
    lcd.fillRoundRect(8, y, 154, LOCK_ROW_H, 12, UI_CARD);
    textL(18, y + 23, T[i], UI_WHITE);
    smallText(18, y + 33, S[i], UI_GREY);
    lcd.fillCircle(144, cy, 9, sel ? uiAccent : UI_TRACK);   // radio button
    lcd.fillCircle(144, cy, 6, UI_CARD);
    if (sel) lcd.fillCircle(144, cy, 3, uiAccent);
  }
  smallText(10, 244, "The screen, web page and", UI_GREY);
  smallText(10, 256, "Sens On cannot change it.", UI_GREY);
  smallText(10, 268, "A reboot clears the lock.", UI_GREY);
}

// Repaint whichever screen is showing (a setting changed from the web page or serial).
static void redrawScreen() {
  switch (uiScreen) {
    case 1: drawSettings(); break;
    case 2: drawSensPage(); break;
    case 3: drawColorPage(); break;
    case 4: drawLockPage(); break;
    default: drawUi(); break;
  }
}

static void stepSensMin(int dir) {
  const int n = (int)sizeof(SENS_STEPS);
  if (dir > 0) {
    for (int i = 0; i < n; i++) if (SENS_STEPS[i] > sensMin) { sensMin = SENS_STEPS[i]; break; }
  } else {
    for (int i = n - 1; i >= 0; i--) if (SENS_STEPS[i] < sensMin) { sensMin = SENS_STEPS[i]; break; }
  }
  settingsSave();
  drawRowTime();
}

static void settingsTap(int x, int y) {
  if (x < 60 && y < 46) {                                    // back arrow
    if (uiScreen == 1) drawUi();
    else drawSettings();
    return;
  }
  if (uiScreen == 1) {
    if (y >= DONE_Y - 2) { drawUi(); return; }
    for (int i = 0; i < MENU_ROWS; i++) {
      const int ry = MENU_ROW_Y0 + i * MENU_ROW_STEP;
      if (y >= ry && y < ry + MENU_ROW_H) {
        if (i == 0) drawSensPage();
        else if (i == 1) drawColorPage();
        else drawLockPage();
        return;
      }
    }
  } else if (uiScreen == 2) {
    if (y >= ROW_A_Y && y < ROW_A_Y + ROW_A_H) {
      sensOn = !sensOn;
      settingsSave();
      dlog.printf("[sens] %s, %u min\n", sensOn ? "ON" : "off", (unsigned)sensMin);
      drawRowSens();
      drawRowTime();
    } else if (y >= ROW_B_Y && y < ROW_B_Y + ROW_B_H) {
      if (x < 62) stepSensMin(-1);
      else if (x > 108) stepSensMin(1);
    }
  } else if (uiScreen == 3) {
    for (int i = 0; i < 4; i++) {
      if (abs(x - SW_X[i]) <= 34 && abs(y - SW_Y[i]) <= 38) {
        themeApply((uint8_t)i);
        settingsSave();
        drawColorPage();                                    // the accent colour changes everywhere
        return;
      }
    }
  } else if (uiScreen == 4) {
    for (int i = 0; i < 3; i++) {
      const int ry = LOCK_ROW_Y0 + i * LOCK_ROW_STEP;
      if (y >= ry && y < ry + LOCK_ROW_H) {
        lockSet((uint8_t)i);                                // 0 unlocked, 1 lock on, 2 lock off
        drawLockPage();
        return;
      }
    }
  }
}

// ---------------------------------------------------------------------------------------------
// Touch handling. Everything acts on a clean tap (finger down and up within 25 px).
//   Switch screen: tap the TOP half of the card = 60 min, and again = 30 / 20 / 10 min / always on.
//                  tap the BOTTOM half = off. Tap the gear = settings.
//   Settings:      see settingsTap(). Back arrow or Done returns; 30 s idle returns by itself.
// If the screen halves feel the wrong way round under your finger, use serial `t flipy 1`.
// ---------------------------------------------------------------------------------------------
static bool touching = false;
static uint8_t missCount = 0;
static int startX, startY, lastX, lastY;
static uint32_t lastPollMs = 0;
static bool rawPrint = false;

static bool inCard(int x, int y) { return x >= CARD_X && x < CARD_X + CARD_W && y >= CARD_Y && y < CARD_Y + CARD_H; }
static bool inGear(int x, int y) { return y >= BAR_Y && x >= ICON_SET_X - 20 && x <= ICON_SET_X + 20; }

static void onRelease() {
  if (rawPrint) dlog.printf("release: start %d,%d end %d,%d\n", startX, startY, lastX, lastY);   // quiet unless `touch raw`: the log is small
  lastUiTouchMs = millis();
  if (!uiDrawn) return;
  if (abs(lastX - startX) > 25 || abs(lastY - startY) > 25) return;       // a swipe is not a tap
  if (uiScreen >= 1) { settingsTap(startX, startY); return; }
  if (inGear(startX, startY)) { drawSettings(); return; }
  if (inCard(startX, startY)) {
    if (startY < CARD_Y + CARD_H / 2) cycleOn();
    else manualOff();
  }
}

static void touchTick() {
  if (millis() - lastPollMs < 10) return;
  lastPollMs = millis();
  int x = 0, y = 0;
  if (touchRead(x, y)) {
    missCount = 0;
    lastX = x;
    lastY = y;
    lastUiTouchMs = millis();
    if (!touching) {
      touching = true;
      startX = x;
      startY = y;
      if (rawPrint) dlog.printf("touch down: %d,%d (raw %d,%d)\n", x, y, touchRawX, touchRawY);
    }
    if (rawPrint) dlog.printf("raw %d,%d -> %d,%d\n", touchRawX, touchRawY, x, y);
  } else if (touching && ++missCount >= 3) {
    touching = false;
    missCount = 0;
    onRelease();
  }
}

// ---------------------------------------------------------------------------------------------
// Serial commands
// ---------------------------------------------------------------------------------------------
static String inputLine;

static String nextToken(String& s) {
  s.trim();
  const int sp = s.indexOf(' ');
  String t;
  if (sp < 0) { t = s; s = ""; }
  else { t = s.substring(0, sp); s = s.substring(sp + 1); }
  return t;
}

static int parseHex(String s, uint8_t* out, int maxn) {
  int n = 0;
  s.replace(",", " ");
  s.trim();
  while (s.length() && n < maxn) {
    const String t = nextToken(s);
    if (!t.length()) break;
    out[n++] = (uint8_t)strtoul(t.c_str(), nullptr, 16);
  }
  return n;
}

static void printHelp() {
  dlog.println(F(
      "commands (typed in the web page's Log & console card; also USB serial if SERIAL_CONSOLE is 1):\n"
      "  help | pins | status\n"
      "  init                re-run the stock ST7789 init and redraw\n"
      "  test | ui           colour test pattern / the UI\n"
      "  fill RRGGBB         fill the screen with a 24-bit hex colour\n"
      "  lcdhz N | lcdmode 0..3 | mad HH | inv 0|1    (then `init`)\n"
      "  bl 0..100 | blinv 0|1\n"
      "  touch scan | touch raw | t flipx|flipy|swap 0|1\n"
      "  radar               pin level + UART capture | radar stream 0|1\n"
      "  radar info          send the stock 'get info' frame 55 02 12 00 69\n"
      "  radar tx HH HH ..   send raw bytes (the checksum is yours to get right)\n"
      "  xbr                 I2C radar (Device 1): status + registers | xbr init | xbr th N | xbr light N | xbr hold N\n"
      "  xbr rd RR | xbr wr RR VV    raw register read / write (hex)\n"
      "  t1                  Tuya T1 capture | t1 stream 0|1 | t1 tx HH HH ..\n"
      "  meter | meter watch 0|1 | meter win MS | meter div N | meter cal KNOWN_WATTS | meter reset\n"
      "  relay on | off      the switch (same as tapping it)\n"
      "  relay map 1|2|3     which line the switch drives: 1 = GPIO32, 2 = GPIO33, 3 = both\n"
      "  relay arm | relay 1 0|1 | relay 2 0|1    direct line control\n"
      "  sens | sens on|off | sens min 1..60     motion turns the relay on for N minutes\n"
      "  lock | lock on | lock off | lock 0      pin the relay on / off, or unlock (not saved: a reboot unlocks)\n"
      "  theme 0|1|2|3       0 orange, 1 green, 2 blue, 3 grey"));
}

static void printPins() {
  dlog.printf("LCD   SCLK %d MOSI %d MISO %d CS %d DC %d RST none | %dx%d off %d,%d mode %u %lu Hz mad %02X inv %d\n",
                PIN_LCD_SCLK, PIN_LCD_MOSI, PIN_LCD_MISO, PIN_LCD_CS, PIN_LCD_DC, LCD_W, LCD_H, LCD_XO, LCD_YO,
                lcdMode, (unsigned long)lcdHz, madctl, lcdInvert);
  dlog.printf("BL    GPIO %d (LEDC 5 kHz 13 bit) %u%% inverted %d\n", PIN_BL, blPercent, blInverted);
  dlog.printf("TOUCH SDA %d SCL %d addr 0x%02X 100 kHz, no INT | flipx %d flipy %d swap %d\n", PIN_TOUCH_SDA,
                PIN_TOUCH_SCL, TOUCH_ADDR, tFlipX, tFlipY, tSwap);
  dlog.printf("RADAR UART2 9600 TX %d RX %d, presence GPIO %d\n", PIN_RADAR_TX, PIN_RADAR_RX, PIN_RADAR_OUT);
  dlog.printf("XBR   I2C 0x%02X on the touch bus (SDA %d SCL %d), found %d ready %d\n", XBR_ADDR, PIN_TOUCH_SDA, PIN_TOUCH_SCL,
                xbrFound, xbrReady);
  dlog.printf("T1    UART1 115200 TX %d RX %d\n", PIN_T1_TX, PIN_T1_RX);
  dlog.printf("RELAY GPIO %d / %d (armed %d)\n", PIN_RELAY1, PIN_RELAY2, relayArmed);
  dlog.printf("METER CF GPIO %d, ctrl GPIO %d, window %lu ms, scale %.3f\n", PIN_CF, PIN_CF_CTRL,
                (unsigned long)cfWindowMs, cfScale);
}

static void printStatus() {
  dlog.printf("%s | up %lu s | heap %u | lcd %s | touch bus %s (errors %lu)\n", FW_NAME, millis() / 1000,
                (unsigned)ESP.getFreeHeap(), lcdOk ? "ok" : "NOT started", touchBusOk ? "ok" : "no answer",
                (unsigned long)touchErrors);
  dlog.printf("radar pin %s | meter %.2f Hz ~%.2f W | relay armed %d (1:%d 2:%d)\n",
                radarLevel ? "HIGH" : "low", meterHz, meterWatts, relayArmed, relay1, relay2);
  printCap("radar uart", radarCap);
  printCap("t1 uart", t1Cap);
  xbrStatus();
}

static void cmdInit() {
  lcdOk = lcd.begin();
  dlog.println(lcdOk ? F("lcd: init done") : F("lcd: init failed"));
  if (lcdOk) { backlightApply(); drawUi(); }
}

static void cmdMeter(String rest) {
  const String sub = nextToken(rest);
  if (sub == "") {
    dlog.printf("meter: %.2f Hz ~%.2f W pulses %lu ctrl GPIO36 = %d window %lu ms scale %.4f\n", meterHz,
                  meterWatts, (unsigned long)cfPulses, digitalRead(PIN_CF_CTRL), (unsigned long)cfWindowMs, cfScale);
  } else if (sub == "watch") {
    meterWatch = rest.toInt() != 0;
    dlog.printf("meter watch %d\n", meterWatch);
  } else if (sub == "win") {
    cfWindowMs = constrain(rest.toInt(), 500, 60000);
    dlog.printf("window %lu ms\n", (unsigned long)cfWindowMs);
  } else if (sub == "div") {
    const float d = rest.toFloat();
    if (d > 0) { cfDivisor = d; dlog.printf("divisor %.3f (stock 5.0)\n", cfDivisor); }
    else dlog.println(F("usage: meter div N   (N > 0)"));
  } else if (sub == "reset") {
    cfPulses = 0; meterLastCount = 0; meterLastMs = millis(); meterHz = meterWatts = 0;
    dlog.println(F("meter reset"));
  } else if (sub == "cal") {
    const float known = rest.toFloat();
    const float raw = (meterHz > 0) ? rawWatts(fFromHz(meterHz)) : 0;
    if (known > 0 && raw > 0) {
      cfScale = known / raw;
      dlog.printf("scale set to %.4f (raw %.2f W -> %.2f W)\n", cfScale, raw, known);
    } else {
      dlog.println(F("need a load running and a non-zero reading, then `meter cal <known watts>`"));
    }
  } else {
    dlog.println(F("usage: meter | meter watch 0|1 | meter win MS | meter div N | meter cal W | meter reset"));
  }
}

static void cmdRadar(String rest) {
  const String sub = nextToken(rest);
  if (sub == "") {
    dlog.printf("radar GPIO%d = %s\n", PIN_RADAR_OUT, digitalRead(PIN_RADAR_OUT) ? "HIGH" : "low");
    printCap("radar uart", radarCap);
  } else if (sub == "stream") {
    radarCap.stream = rest.toInt() != 0;
    dlog.println();
  } else if (sub == "info") {
    const uint8_t f[] = {0x55, 0x02, 0x12, 0x00, 0x69};   // frame table @ 0x3F40E2E1 in the stock data
    Serial2.write(f, sizeof(f));
    dlog.println(F("radar: sent 55 02 12 00 69"));
  } else if (sub == "tx") {
    uint8_t b[32];
    const int n = parseHex(rest, b, sizeof(b));
    Serial2.write(b, n);
    dlog.printf("radar: sent %d bytes\n", n);
  } else {
    dlog.println(F("usage: radar | radar stream 0|1 | radar info | radar tx HH .."));
  }
}

static void cmdXbr(String rest) {
  const String sub = nextToken(rest);
  if (sub == "") {
    xbrStatus();
  } else if (sub == "init") {
    xbrInit();
  } else if (sub == "th") {
    const long n = strtol(rest.c_str(), nullptr, 0);
    if (n < 256 || n > 65535) { dlog.println(F("usage: xbr th 256..65535   (stock: 768 = 0x300 default, 1536 = 0x600)")); return; }
    xbrTh = (uint16_t)n;
    xbrInit();
  } else if (sub == "light") {
    const long n = strtol(rest.c_str(), nullptr, 0);
    if (n < 0 || n > 255) { dlog.println(F("usage: xbr light 0..255   (stock default 255)")); return; }
    xbrLight = (uint8_t)n;
    xbrInit();
  } else if (sub == "hold") {
    const long n = strtol(rest.c_str(), nullptr, 0);
    if (n < 1 || n > 255) { dlog.println(F("usage: xbr hold 1..255   (units of 100 ms, stock default 20 = 2 s)")); return; }
    xbrHoldN = (uint8_t)n;
    xbrInit();
  } else if (sub == "rd") {
    const uint8_t r = (uint8_t)strtoul(rest.c_str(), nullptr, 16);
    uint8_t v = 0;
    if (xbrRead(r, &v)) dlog.printf("xbr reg %02X = %02X\n", r, v);
    else dlog.printf("xbr reg %02X: no answer\n", r);
  } else if (sub == "wr") {
    const String a = nextToken(rest);
    const uint8_t r = (uint8_t)strtoul(a.c_str(), nullptr, 16);
    const uint8_t v = (uint8_t)strtoul(rest.c_str(), nullptr, 16);
    dlog.printf("xbr reg %02X <- %02X: %s\n", r, v, xbrWrite(r, v) ? "ok" : "no answer");
  } else {
    dlog.println(F("usage: xbr | xbr init | xbr th N | xbr light N | xbr hold N | xbr rd RR | xbr wr RR VV   (RR, VV in hex)"));
  }
}

static void cmdT1(String rest) {
  const String sub = nextToken(rest);
  if (sub == "") {
    printCap("t1 uart", t1Cap);
  } else if (sub == "stream") {
    t1Cap.stream = rest.toInt() != 0;
    dlog.println();
  } else if (sub == "tx") {
    uint8_t b[64];
    const int n = parseHex(rest, b, sizeof(b));
    Serial1.write(b, n);
    dlog.printf("t1: sent %d bytes\n", n);
  } else {
    dlog.println(F("usage: t1 | t1 stream 0|1 | t1 tx HH .."));
  }
}

static void cmdRelay(String rest) {
  const String sub = nextToken(rest);
  if (sub == "arm") { relayArm(); lockReapply(); }
  else if (sub == "off") manualOff();
  else if (sub == "on") {
    if (lockMode) { dlog.printf("[lock] %s: on refused\n", lockName()); return; }
    timerCancel();
    setSwitch(true);
  }
  else if (sub == "map") {
    const int m = rest.toInt();
    if (m < 1 || m > 3) { dlog.println(F("usage: relay map 1|2|3   (1 = GPIO32, 2 = GPIO33, 3 = both)")); return; }
    if (lockMode) { dlog.printf("[lock] %s: map change refused (unlock first)\n", lockName()); return; }
    timerCancel();
    if (relayArmed) setSwitch(false);          // never change the map while a line is on
    swMap = (uint8_t)m;
    dlog.printf("relay map %u: the switch drives %s\n", swMap, swMap == 1 ? "GPIO32" : (swMap == 2 ? "GPIO33" : "GPIO32 + GPIO33"));
  }
  else if (sub == "1" || sub == "2") {
    if (lockMode) { dlog.printf("[lock] %s: direct line control refused\n", lockName()); return; }
    relaySet(sub.toInt(), rest.toInt() != 0);
  }
  else dlog.println(F("usage: relay arm | on | off | map 1|2|3 | 1 0|1 | 2 0|1"));
}

static void cmdLock(String rest) {
  const String sub = nextToken(rest);
  if (sub == "") dlog.printf("lock: %s (0 unlocked, 1 on, 2 off)\n", lockName());
  else if (sub == "on" || sub == "1") lockSet(1);
  else if (sub == "off" || sub == "2") lockSet(2);
  else if (sub == "0" || sub == "none" || sub == "unlock") lockSet(0);
  else dlog.println(F("usage: lock | lock on | lock off | lock 0   (0 = unlock)"));
}

static void cmdSens(String rest) {
  const String sub = nextToken(rest);
  if (sub == "") {
    dlog.printf("sens: %s, %u min, radar pin %s, blocked %d, timer %s %u min (%ld s left)\n", sensOn ? "ON" : "off",
                  (unsigned)sensMin, radarLevel ? "HIGH" : "low", sensBlocked, timerActive ? "running" : "none",
                  (unsigned)timerMin, (long)timerLeftSec());
  } else if (sub == "on" || sub == "off") {
    sensOn = (sub == "on");
    settingsSave();
    uiDirty = true;
    dlog.printf("sens %s\n", sensOn ? "ON" : "off");
  } else if (sub == "min") {
    const int m = rest.toInt();
    if (m < 1 || m > 60) { dlog.println(F("usage: sens min 1..60")); return; }
    sensMin = (uint8_t)m;
    settingsSave();
    uiDirty = true;
    dlog.printf("sens run time %u min\n", (unsigned)sensMin);
  } else {
    dlog.println(F("usage: sens | sens on | sens off | sens min 1..60"));
  }
}

static void handleCommand(String line) {
  line.trim();
  if (!line.length()) return;
  String rest = line;
  const String c = nextToken(rest);

  if (c == "help" || c == "?") printHelp();
  else if (c == "pins") printPins();
  else if (c == "status") printStatus();
  else if (c == "init") cmdInit();
  else if (c == "test") testPattern();
  else if (c == "ui") drawUi();
  else if (c == "fill") {
    const uint32_t v = strtoul(rest.c_str(), nullptr, 16);
    const uint16_t c565 = (uint16_t)((((v >> 19) & 0x1F) << 11) | (((v >> 10) & 0x3F) << 5) | ((v >> 3) & 0x1F));
    if (lcdOk) lcd.fillScreen(c565);
    uiDrawn = false;
  } else if (c == "lcdhz") {
    lcdHz = strtoul(rest.c_str(), nullptr, 10);
    dlog.printf("lcdhz %lu (run `init`)\n", (unsigned long)lcdHz);
  } else if (c == "lcdmode") {
    lcdMode = rest.toInt() & 3;
    dlog.printf("lcdmode %u (run `init`)\n", lcdMode);
  } else if (c == "mad") {
    madctl = (uint8_t)strtoul(rest.c_str(), nullptr, 16);
    dlog.printf("mad %02X (run `init`)\n", madctl);
  } else if (c == "inv") {
    lcdInvert = rest.toInt() != 0;
    dlog.printf("inv %d (run `init`)\n", lcdInvert);
  } else if (c == "bl") {
    blPercent = (uint8_t)constrain(rest.toInt(), 0, 100);
    backlightApply();
    dlog.printf("backlight %u%%\n", blPercent);
  } else if (c == "blinv") {
    blInverted = rest.toInt() != 0;
    backlightApply();
    dlog.printf("backlight inverted %d\n", blInverted);
  } else if (c == "touch") {
    const String sub = nextToken(rest);
    if (sub == "scan") touchScan();
    else if (sub == "raw") { rawPrint = !rawPrint; dlog.printf("touch raw print %d\n", rawPrint); }
    else dlog.println(F("usage: touch scan | touch raw"));
  } else if (c == "t") {
    const String what = nextToken(rest);
    const bool v = rest.toInt() != 0;
    if (what == "flipx") tFlipX = v;
    else if (what == "flipy") tFlipY = v;
    else if (what == "swap") tSwap = v;
    else dlog.println(F("usage: t flipx|flipy|swap 0|1"));
  } else if (c == "radar") cmdRadar(rest);
  else if (c == "xbr") cmdXbr(rest);
  else if (c == "t1") cmdT1(rest);
  else if (c == "meter") cmdMeter(rest);
  else if (c == "relay") cmdRelay(rest);
  else if (c == "sens") cmdSens(rest);
  else if (c == "lock") cmdLock(rest);
  else if (c == "theme") {
    const String n = nextToken(rest);
    if (n == "") { dlog.printf("theme %u (%s)\n", themeIdx, THEMES[themeIdx].name); }
    else if (n.toInt() >= 0 && n.toInt() <= 3 && (n == "0" || n.toInt() > 0)) {
      themeApply((uint8_t)n.toInt());
      settingsSave();
      dlog.printf("theme %u (%s)\n", themeIdx, THEMES[themeIdx].name);
    } else dlog.println(F("usage: theme 0|1|2|3   (0 orange, 1 green, 2 blue, 3 grey)"));
  }
  else dlog.println(F("unknown command, type `help`"));
}

static void pollSerial() {
#if SERIAL_CONSOLE
  while (Serial.available()) {
    const char ch = (char)Serial.read();
    if (ch == '\n' || ch == '\r') {
      if (inputLine.length()) { handleCommand(inputLine); inputLine = ""; }
    } else if (inputLine.length() < 120) {
      inputLine += ch;
    }
  }
#endif
}

// ---------------------------------------------------------------------------------------------
void setup() {
#if SERIAL_CONSOLE
  Serial.begin(115200);
  delay(300);
#endif
  dlog.println();
  dlog.println(F("========================================"));
  dlog.println(FW_NAME);
  const esp_reset_reason_t rr = esp_reset_reason();
  dlog.printf("reset reason %d%s | chip rev %d | flash %u MB | cpu %u MHz\n", (int)rr,
                rr == ESP_RST_BROWNOUT ? " (BROWNOUT: check the 3.3 V supply)" : "", (int)ESP.getChipRevision(),
                (unsigned)(ESP.getFlashChipSize() / (1024 * 1024)), (unsigned)getCpuFrequencyMhz());

  // Radar presence pin: input with pull-down, as the stock firmware sets it up.
  pinMode(PIN_RADAR_OUT, INPUT_PULLDOWN);
  radarLevel = digitalRead(PIN_RADAR_OUT);
  sensPrev = radarLevel;            // presence already there at boot is not a "new motion": a reboot leaves the relay off
  Serial2.begin(9600, SERIAL_8N1, PIN_RADAR_RX, PIN_RADAR_TX);
  Serial1.begin(115200, SERIAL_8N1, PIN_T1_RX, PIN_T1_TX);

  // Power-meter pulse input. GPIO 35 and 36 are input only and have no internal pull-up.
  pinMode(PIN_CF, INPUT);
  pinMode(PIN_CF_CTRL, INPUT);
  attachInterrupt(digitalPinToInterrupt(PIN_CF), cfIsr, RISING);
  meterLastMs = millis();

  touchBegin();
  touchScan();
  xbrInit();                        // Device 1: program the I2C radar if it answers at 0x71; harmless without it

  settingsLoad();                   // theme, Sens On and its run time, before the first paint

  lcdOk = lcd.begin();
  dlog.println(lcdOk ? F("lcd: started") : F("lcd: FAILED"));
  backlightApply();
  if (lcdOk) drawUi();

  if (AUTO_ARM_RELAY) relayArm();   // outputs low, so nothing switches until the switch is touched
  webSetup();                       // Wi-Fi, web page, remote flash (Web.ino); does not wait for Wi-Fi
  dlog.println(F("touch the switch on the screen, or type `help`."));
}

void loop() {
  webLoop();
  pollSerial();
  pollUarts();
  pollRadarPin();
  meterTick();
  touchTick();
  timerTick();
  sensTick();
  uiTick();
}

