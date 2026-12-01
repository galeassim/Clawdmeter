#pragma once

// The device's own settings screen, opened by tapping the header clock.
// One setting so far: the chime (the attention alert, approvals, the
// session-reset ding and agent alerts all go quiet when it is off). A change
// is saved on the device and sent to the app as {"set":{"ch":0|1}}, which
// keeps the app's alert chime setting in step; the app sends its value back
// as `ch` in every payload (clawd_prefs.h).

void ui_settings_init(void);
void ui_settings_open(void);
bool ui_settings_touch(int x, int y, bool tap);   // modal: true while open
bool ui_settings_is_open(void);
void ui_settings_toggle_chime(void);              // what a tap on the switch does (serial `settings chime`)
void ui_settings_close(void);
