#pragma once

// The device's own settings screen, opened by tapping the header clock.
// Four pages, < and > between them:
//   Sound   chime (every ding on the device), quiet hours from / until
//   Screen  dim when idle, low warning, focus length
//   Boxes   the Claude, Codex and Gemini boxes: order (Up), shown / hidden
//   Alerts  which alert types reach the device (the app's alert_on)
// The chime and alert types are the app's settings too: a change here goes
// to the app as {"set":{"ch":0|1}} or {"set":{"ao":N}}, and the app sends
// both back in `ch`. The rest live here (device_settings.h). The widgets
// exist only while the screen is open (LVGL's heap is small without PSRAM).

void ui_settings_init(void);
void ui_settings_open(void);
bool ui_settings_touch(int x, int y, bool tap);   // modal: true while open
bool ui_settings_is_open(void);
void ui_settings_toggle_chime(void);              // what a tap on the switch does (serial `settings chime`)
void ui_settings_close(void);
void ui_settings_serial(const char* arg);         // serial `settings page N`, `settings row R minus|plus|pill|up`
