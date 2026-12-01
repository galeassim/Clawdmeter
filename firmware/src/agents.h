#pragma once
#include <stddef.h>
#include <stdint.h>

// "Agents": the daemon's write listing recent Claude Code and Codex
// sessions and where each one is, drawn as a page of the all-providers view
// (ui_multi.h). Pure: no Arduino, no LVGL, so it runs in the native tests.
//
//   {"ag":[["cx","w",1,"Audit plan"],["cl","r",5,"Event import"]],"c":1,"j":1}
//   row  [tool "cl"|"cx", state "w" waiting | "r" working | "d" done,
//         minutes in that state, ASCII title]
//   c    chime: a session newly waits or finished
//   j    jump: a session newly waits, so show the page
//   g    list id: a tapped row goes back as {"set":{"go":g,"r":row}} and the
//        app brings that session's window to the front

#define AGENTS_MAX 7
#define AGENT_TITLE_LEN 40

enum AgentState { AG_WAITING, AG_WORKING, AG_DONE };

struct AgentRow {
    bool       codex;
    AgentState state;
    int32_t    minutes;
    char       title[AGENT_TITLE_LEN];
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
// "now", "4m", "2h 5m", "1d 3h"
void agents_fmt_age(int32_t mins, char* buf, size_t cap);
