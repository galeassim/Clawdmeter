#pragma once
#include <stddef.h>
#include <stdint.h>

// Flip-to-focus: lay the board face down to start a focus block; when it
// ends a break follows, then it goes idle. Pure: no Arduino, no LVGL, so it
// runs in the native unit tests. ui_focus.h draws it.
//
// A start needs the board face down for FOCUS_FLIP_HOLD_MS, and after one
// start it must come face up again before the next (lying face down through
// a whole focus and break doesn't start another).

#define FOCUS_MS            (25u * 60u * 1000u)
#define FOCUS_BREAK_MS      (5u * 60u * 1000u)
#define FOCUS_FLIP_HOLD_MS  2000u

enum FocusPhase { FP_IDLE, FP_FOCUS, FP_BREAK };
enum FocusEvent { FE_NONE, FE_STARTED, FE_FOCUS_DONE, FE_BREAK_DONE };

struct Focus {
    FocusPhase phase;
    uint32_t   ends_ms;     // when the focus or break ends
    uint32_t   down_since;  // face down since (0: not face down)
    bool       spent;       // started on this flip; face up re-arms
    uint32_t   focus_ms;    // a focus block's length; 0: FOCUS_MS
};

// Call often with the time and whether the board lies face down.
FocusEvent focus_step(Focus* f, uint32_t now_ms, bool face_down);
void       focus_stop(Focus* f);
uint32_t   focus_left_ms(const Focus* f, uint32_t now_ms);
// "24:59" (minutes and seconds, rounded up)
void       focus_fmt(uint32_t ms, char* buf, size_t cap);
