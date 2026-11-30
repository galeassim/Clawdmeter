#include "swipe.h"

static int iabs(int v) { return v < 0 ? -v : v; }

SwipeDir swipe_classify(int dx, int dy, int min_px) {
    const int ax = iabs(dx), ay = iabs(dy);
    if ((ax > ay ? ax : ay) < min_px) return SWIPE_NONE;
    if (ax > ay) return dx < 0 ? SWIPE_LEFT : SWIPE_RIGHT;
    return dy < 0 ? SWIPE_UP : SWIPE_DOWN;
}

const char* swipe_name(SwipeDir d) {
    switch (d) {
    case SWIPE_LEFT:  return "left";
    case SWIPE_RIGHT: return "right";
    case SWIPE_UP:    return "up";
    case SWIPE_DOWN:  return "down";
    default:          return "tap";
    }
}
