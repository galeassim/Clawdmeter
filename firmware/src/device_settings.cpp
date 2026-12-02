#include "device_settings.h"
#include <Arduino.h>
#include <Preferences.h>
#include <lvgl.h>
#include "clawd_prefs.h"
#include "idle.h"
#include "ui.h"
#include "ui_focus.h"
#include "ui_multi.h"

#define DEVSET_VERSION      2
#define ALERTS_HOLD_MS      15000   // set here; the app's copy lags a payload or two
#define QUIET_TAP_LIFT_MS   60000   // a tap in quiet hours lights the screen this long
#define CHECK_MS            1000

static DevSettings s = {
    false, 44, 14,          // quiet 22:00 to 07:00, off
    0,                      // auto-dim: never
    10,                     // low warning at 10% left
    25,                     // focus 25 min
    {0, 1, 2}, 0,           // Claude, Codex, Gemini, all shown
    DEVSET_ALERTS_DEFAULT,
    true, 20,               // stuck agents: on, 20 min
};
static uint32_t alerts_local_at;
static uint32_t last_work_ms;
static bool     dimmed;

struct Stored {
    uint8_t     version;
    DevSettings s;
};
// Version 1, before the stuck nudge: kept to carry those settings over.
struct DevSettingsV1 {
    bool quiet_on; uint8_t quiet_from, quiet_to, dim_min, low_pct, focus_min, order[3], hidden, alerts;
};
struct StoredV1 {
    uint8_t       version;
    DevSettingsV1 s;
};

static void apply(void) {
    multi_view_set_boxes(s.order, s.hidden);
    multi_view_set_low(s.low_pct);
    ui_focus_set_minutes(s.focus_min);
}

static void save(void) {
    Stored st = { DEVSET_VERSION, s };
    Preferences prefs;
    prefs.begin("clawdmeter", false);
    prefs.putBytes("devset", &st, sizeof st);
    prefs.end();
}

static bool valid(const DevSettings& d) {
    if (d.quiet_from > 47 || d.quiet_to > 47 || d.focus_min < 5 || d.focus_min > 120 || d.low_pct > 50 ||
        d.stuck_min < 5 || d.stuck_min > 120) return false;
    bool seen[3] = {};
    for (uint8_t o : d.order) {
        if (o > 2 || seen[o]) return false;
        seen[o] = true;
    }
    return true;
}

void devset_init(void) {
    Preferences prefs;
    prefs.begin("clawdmeter", true);
    Stored st;
    StoredV1 v1;
    const size_t len = prefs.getBytesLength("devset");
    if (len == sizeof st && prefs.getBytes("devset", &st, sizeof st) == sizeof st &&
        st.version == DEVSET_VERSION && valid(st.s)) {
        s = st.s;
    } else if (len == sizeof v1 && prefs.getBytes("devset", &v1, sizeof v1) == sizeof v1 && v1.version == 1) {
        DevSettings n = s;
        n.quiet_on = v1.s.quiet_on;
        n.quiet_from = v1.s.quiet_from;
        n.quiet_to = v1.s.quiet_to;
        n.dim_min = v1.s.dim_min;
        n.low_pct = v1.s.low_pct;
        n.focus_min = v1.s.focus_min;
        memcpy(n.order, v1.s.order, sizeof n.order);
        n.hidden = v1.s.hidden;
        n.alerts = v1.s.alerts;
        if (valid(n)) s = n;
    }
    prefs.end();
    last_work_ms = millis();
    apply();
    devset_print();
}

const DevSettings& devset(void) { return s; }

void devset_change(const DevSettings& n) {
    if (!valid(n)) return;
    s = n;
    save();
    apply();
}

static void alerts_apply(uint8_t mask) {
    mask &= 0xF;
    if (mask == s.alerts) return;
    s.alerts = mask;
    save();
    Serial.printf("Alert types: 0x%x\n", mask);
}

void devset_alerts_set_local(uint8_t mask) {
    alerts_local_at = millis() | 1;
    alerts_apply(mask);
}

void devset_alerts_sync(uint8_t mask) {
    if (alerts_local_at && millis() - alerts_local_at < ALERTS_HOLD_MS) return;
    alerts_local_at = 0;
    alerts_apply(mask);
}

bool devset_quiet_now(void) {
    if (!s.quiet_on || s.quiet_from == s.quiet_to) return false;
    int m;
    if (!ui_local_minute(&m)) return false;   // no clock from the app: never quiet
    const int from = s.quiet_from * 30, to = s.quiet_to * 30;
    return from < to ? (m >= from && m < to) : (m >= from || m < to);
}

bool devset_may_chime(void) { return device_chime_get() && !devset_quiet_now(); }

void devset_note_work(void) { last_work_ms = millis(); }

void devset_tick(void) {
    static uint32_t last_check;
    const uint32_t now = millis();
    if (now - last_check < CHECK_MS) return;
    last_check = now;
    // A touch counts as you being here (LVGL keeps the time since the last one).
    const uint32_t since_touch = lv_display_get_inactive_time(NULL);
    uint32_t since_work = now - last_work_ms;
    if (since_touch < since_work) since_work = since_touch;
    const bool quiet = devset_quiet_now() && since_touch >= QUIET_TAP_LIFT_MS;
    const bool idle = s.dim_min && since_work >= (uint32_t)s.dim_min * 60000u;
    const bool dim = quiet || idle;
    if (dim == dimmed) return;
    dimmed = dim;
    idle_set_dim(dim);
    Serial.printf("Screen %s%s\n", dim ? "dimmed" : "bright", dim ? (quiet ? " (quiet hours)" : " (idle)") : "");
}

void devset_print(void) {
    Serial.printf("Device settings: quiet %s %02d:%02d-%02d:%02d (now %s), dim %d min, low %d%%, focus %d min, "
                  "order %d%d%d, hidden 0x%x, alerts 0x%x, stuck %s %d min, chime %s\n",
                  s.quiet_on ? "on" : "off", s.quiet_from / 2, s.quiet_from % 2 * 30, s.quiet_to / 2,
                  s.quiet_to % 2 * 30, devset_quiet_now() ? "quiet" : "not quiet", s.dim_min, s.low_pct,
                  s.focus_min, s.order[0], s.order[1], s.order[2], s.hidden, s.alerts, s.stuck_on ? "on" : "off", s.stuck_min,
                  device_chime_get() ? "on" : "off");
    Serial.printf("Device settings: untouched %lu s, no work %lu s, %s\n",
                  (unsigned long)(lv_display_get_inactive_time(NULL) / 1000),
                  (unsigned long)((millis() - last_work_ms) / 1000), dimmed ? "dimmed" : "bright");
}
