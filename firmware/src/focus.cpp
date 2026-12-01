#include "focus.h"
#include <stdio.h>

static bool reached(uint32_t now, uint32_t at) { return (int32_t)(now - at) >= 0; }

FocusEvent focus_step(Focus* f, uint32_t now, bool face_down) {
    if (!face_down) {
        f->down_since = 0;
        f->spent = false;
    } else if (!f->down_since) {
        f->down_since = now ? now : 1;
    }
    if (f->phase != FP_FOCUS && face_down && !f->spent &&
        reached(now, f->down_since + FOCUS_FLIP_HOLD_MS)) {
        f->phase = FP_FOCUS;
        f->ends_ms = now + (f->focus_ms ? f->focus_ms : FOCUS_MS);
        f->spent = true;
        return FE_STARTED;
    }
    if (f->phase == FP_FOCUS && reached(now, f->ends_ms)) {
        f->phase = FP_BREAK;
        f->ends_ms = now + FOCUS_BREAK_MS;
        return FE_FOCUS_DONE;
    }
    if (f->phase == FP_BREAK && reached(now, f->ends_ms)) {
        f->phase = FP_IDLE;
        return FE_BREAK_DONE;
    }
    return FE_NONE;
}

void focus_stop(Focus* f) { f->phase = FP_IDLE; }

uint32_t focus_left_ms(const Focus* f, uint32_t now) {
    if (f->phase == FP_IDLE || reached(now, f->ends_ms)) return 0;
    return f->ends_ms - now;
}

void focus_fmt(uint32_t ms, char* buf, size_t cap) {
    if (!cap) return;
    const uint32_t s = (ms + 999) / 1000;
    snprintf(buf, cap, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}
