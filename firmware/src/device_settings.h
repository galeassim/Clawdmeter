#pragma once
#include <stdint.h>

// The settings made on the device itself (ui_settings.h), saved in NVS:
//   quiet hours      no chime, and the screen dimmed (a tap lifts it for a
//                    minute); needs the clock from the app
//   auto-dim         dim after N minutes with no Claude or Codex activity; a
//                    tap or an alert lifts it
//   provider boxes   the order of the Claude, Codex and Gemini boxes, and
//                    which are hidden
//   low warning      a box flashes red at this % left or less (0 = off)
//   focus length     the focus timer's block (ui_focus.h)
//   stuck nudge      a working agent quiet this many minutes, or looping on
//                    one failing command, is marked and nudged (agents.h)
//   alert types      the app's `alert_on`, sent here in `ch` bits 1 to 4, back as
//                    {"set":{"ao":N}}: bit 0 permission, 1 question, 2 idle,
//                    3 elicitation
// The chime switch itself lives in clawd_prefs.h (`ch`).

#define DEVSET_ALERT_PERMISSION  0x1
#define DEVSET_ALERT_QUESTION    0x2
#define DEVSET_ALERT_IDLE        0x4
#define DEVSET_ALERT_ELICITATION 0x8
#define DEVSET_ALERTS_DEFAULT    (DEVSET_ALERT_PERMISSION | DEVSET_ALERT_QUESTION | DEVSET_ALERT_ELICITATION)

struct DevSettings {
    bool    quiet_on;
    uint8_t quiet_from;   // half hours after midnight, 0..47
    uint8_t quiet_to;
    uint8_t dim_min;      // 0 = never
    uint8_t low_pct;      // 0 = off
    uint8_t focus_min;
    uint8_t order[3];     // MultiProvider indexes, first box first
    uint8_t hidden;       // bit per MultiProvider
    uint8_t alerts;       // DEVSET_ALERT_* bits
    bool    stuck_on;     // mark and nudge stuck agents
    uint8_t stuck_min;    // quiet this long is stuck
};

void               devset_init(void);       // after multi_view_init() and ui_focus_init()
const DevSettings& devset(void);
void               devset_change(const DevSettings& s);   // save and apply (the settings page)
void               devset_alerts_set_local(uint8_t mask); // set here: saved, the app's `ao` ignored for a moment
void               devset_alerts_sync(uint8_t mask);      // the app's `ao`
bool               devset_quiet_now(void);
bool               devset_may_chime(void);  // the chime is on and it isn't quiet hours
void               devset_note_work(void);  // Claude or Codex activity, an alert: undim
void               devset_tick(void);
void               devset_print(void);      // serial `devset`
