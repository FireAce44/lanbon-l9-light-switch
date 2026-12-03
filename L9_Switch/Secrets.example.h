// Secrets.example.h -- copy this file to Secrets.h (same folder) and fill in your own values.
// Secrets.h is listed in .gitignore. NEVER commit it, post it, or paste it into an issue.
//
// The build refuses to compile while the placeholder values below are still in place (see the static_assert
// lines in Web.ino), so a switch cannot be flashed with a known password by accident.
#pragma once

// Your 2.4 GHz Wi-Fi network (the ESP32 does not do 5 GHz).
#define WIFI_SSID "your-wifi-name"
#define WIFI_PASS "your-wifi-password"

// Optional: a home-automation hub that accepts POST /api/devices. Leave PI_HOST empty ("") to turn the heartbeat off.
#define PI_HOST ""
#define PI_PORT 8765

// One login protects the control page, the firmware upload and the Arduino IDE network port.
// Pick a long password. Use the same one on every switch if you want to flash them from one IDE session.
#define OTA_ADMIN_USER "admin"
#define OTA_ADMIN_PASS "change-me"
