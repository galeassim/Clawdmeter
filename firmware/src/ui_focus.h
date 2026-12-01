#pragma once
#include <stdint.h>

// Flip-to-focus screen (focus.h): lay the board face down for 2 s to start a
// 25 min focus block, then a 5 min break. While either runs, this screen
// covers everything under the header. Two taps stop it.

void ui_focus_init(void);
void ui_focus_tick(void);                // reads the IMU, steps the timer, draws
bool ui_focus_tap(int x, int y);         // true: the focus screen used the tap
bool ui_focus_quiet(void);               // in a focus block: do not disturb
void ui_focus_test(uint32_t focus_s);    // serial test: a short focus block
void ui_focus_stop(void);
void ui_focus_set_minutes(int minutes);  // a focus block's length (device_settings.h)
void ui_focus_print_imu(void);           // serial: the accelerometer and face-down state
