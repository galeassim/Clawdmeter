#pragma once
#include <stddef.h>
#include <stdint.h>

// "Agents": the daemon's write listing recent Claude Code and Codex
// sessions and where each one is, drawn as a page of the all-providers view
// (ui_multi.h). Pure: no Arduino, no LVGL, so it runs in the native tests.
//
//   {"ag":[["cx","w",1,"Audit plan"],["cl","r",5,"Event import"]],"c":1,"j":1}
//   row  [tool "cl"|"cx", state "w" waiting | "r" working | "d" done,
//         minutes in that state, ASCII title, stuck signal]
//        stuck signal, working rows only, else absent: 255 when the last
//        tool calls were one command failing, else the minutes with no sign
//        of life (sent from 10). The device's threshold decides (agents_mark_stuck).
//   c    chime: a session newly waits or finished
//   j    jump: a session newly waits, so show the page
//   g    list id: a tapped row goes back as {"set":{"go":g,"r":row}} and the
//        app brings that session's window to the front

#define AGENTS_MAX 7
#define AGENT_TITLE_LEN 40
#define AGENT_LOOPING 255

enum AgentState { AG_WAITING, AG_WORKING, AG_DONE };
enum AgentStuck { AG_NOT_STUCK, AG_STUCK_QUIET, AG_STUCK_LOOP };

struct AgentRow {
    bool       codex;
    AgentState state;
    int32_t    minutes;
    char       title[AGENT_TITLE_LEN];
    int32_t    quiet;     // the stuck signal, 0 none
    AgentStuck stuck;     // from agents_mark_stuck
};

struct AgentsData {
    bool     valid;
    uint8_t  count;
    bool     chime;
    bool     jump;
    int32_t  gen;
    AgentRow rows[AGENTS_MAX];
};

bool agents_is(const char* json);
// False (out untouched) on anything that isn't an `ag` write.
bool agents_parse(const char* json, AgentsData* out);
// Mark each row stuck or not: off, or quiet for `after_min` or more, or looping.
// Returns how many rows are stuck.
int agents_mark_stuck(AgentsData* d, bool on, int after_min);
// The nudge for a stuck row ("Event import: same command failing").
void agents_stuck_text(const AgentRow& r, char* buf, size_t cap);
// A row's identity across writes (tool and title).
uint32_t agents_row_key(const AgentRow& r);
// "now", "4m", "2h 5m", "1d 3h"
void agents_fmt_age(int32_t mins, char* buf, size_t cap);
