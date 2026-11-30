#pragma once

// A press on the panel, from where it went down to where it came up. Pure: no
// LVGL, so the native tests run it.
enum SwipeDir { SWIPE_NONE, SWIPE_LEFT, SWIPE_RIGHT, SWIPE_UP, SWIPE_DOWN };

// SWIPE_NONE (a tap) when the finger moved less than min_px; else the axis it
// moved most along. Screen y grows downward.
SwipeDir swipe_classify(int dx, int dy, int min_px);

const char* swipe_name(SwipeDir d);
