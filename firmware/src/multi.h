#pragma once
#include <stddef.h>
#include <stdint.h>

// "All providers": the daemon's extra write with every provider's limits
// (Claude, Codex, Gemini), drawn as three stacked rows (ui_multi.h). Pure: no
// Arduino, no LVGL, so it runs in the native unit tests.
//
// The write is its own JSON object, never mixed with the main payload:
//   {"mp":[{"p":"cl","w":1,"wr":8292,"wf":0,"rc":5,"rn":"Dec 10","a":3},
//          {"p":"cx","w":24,"wr":8206,"rc":3,"rn":"Dec 1","a":1},
//          {"p":"gm","s":0,"sr":-1,"w":0,"wr":-1,"a":4}]}
//   p   provider: "cl" Claude, "cx" Codex, "gm" Gemini (others ignored)
//   s   5-hour % used (absent: no 5-hour window)   sr  minutes to its reset, -1 unknown
//   w   weekly % used (absent: no weekly window)   wr  minutes to its reset, -1 unknown
//   wf  Claude's Fable weekly % used               rc  reset credits held
//   rn  the soonest held credit's expiry ("Dec 1") a   age of the numbers in minutes
//   fo  the burn-rate forecast ("Week out Thu 3 PM", "Lasts to reset")
//   fx  1: the forecast runs out before the reset
// Top level, `hd`: Clawd's pointer to the provider with headroom, when one
// runs short ("Claude weekly runs out Thu 3 PM. Codex has room.").
// A provider missing from `mp` has no numbers: its row says so.

enum MultiProvider { MP_CLAUDE, MP_CODEX, MP_GEMINI, MP_COUNT };

// Numbers older than this (minutes) dim their row and show their age.
#define MULTI_STALE_MIN 15

struct MultiRow {
    bool    present;
    int16_t session_pct;      // -1: no 5-hour window
    int32_t session_reset;    // minutes, -1 unknown
    int16_t weekly_pct;       // -1: no weekly window
    int32_t weekly_reset;     // minutes, -1 unknown
    int16_t fable_pct;        // -1: none
    int16_t resets_held;      // -1: unknown
    char    resets_next[8];   // "" unknown
    int32_t age_min;
    char    forecast[32];     // "" none yet
    bool    forecast_out;     // runs out before its reset
};

struct MultiData {
    bool     valid;
    MultiRow rows[MP_COUNT];
    char     hint[112];       // "" none
};

// The write is an all-providers one (has a top-level "mp" key).
bool multi_is(const char* json);

// Parse an all-providers write. False on malformed JSON or no "mp" array;
// `out` is then untouched.
bool multi_parse(const char* json, MultiData* out);

// % left of a % used, 0..100.
int multi_left(int used_pct);

// A reset countdown: "5d 14h", "3h 20m", "45m", "now"; "" when unknown (< 0).
void multi_fmt_reset(int32_t mins, char* buf, size_t cap);

// Where the rows go on a panel. `fits` false: the panel is too small or
// round for three rows, and the classic meters stay.
struct MultiLayout {
    bool fits;
    int  pad;         // outer margin
    int  gap;         // between rows
    int  row_h;       // each row's height
    int  inner_pad;   // inside a row
    bool big_pct;     // a single meter's % in the 48 px font (else 28 px)
};

MultiLayout multi_layout(int w, int h, bool round_panel);

// Pace: % used minus the % of the window already gone (an even burn).
// Positive is using faster than even. MULTI_PACE_UNKNOWN without a reset time.
#define MULTI_PACE_UNKNOWN (-1000)
#define MULTI_PACE_SLACK 3          // within this many points it's "On pace"
#define MULTI_WEEK_MIN (7 * 24 * 60)
#define MULTI_5H_MIN (5 * 60)
int multi_pace_diff(int used_pct, int32_t reset_min, int32_t window_min);
// "On pace", "4% over pace", "12% under pace"; "" when unknown.
void multi_fmt_pace(int diff, char* buf, size_t cap);