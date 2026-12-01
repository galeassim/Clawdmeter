#pragma once
#include "multi.h"
#include "agents.h"

// The "All providers" view: Claude, Codex and Gemini as three stacked rows
// over the meters, from the daemon's `mp` write (multi.h). It shows while
// all-providers writes keep arriving and the view is on (the default); the
// classic meters return when they stop, or when the view is toggled off
// (button preset BTN_ACT_ALL_VIEW, serial `allview`). Clawd's face and
// alerts draw on the top layer, above it. Panels too small or round for
// three rows (multi_layout) never show it.

void multi_view_init(void);                   // after ui_init()
void multi_view_update(const MultiData* d);   // a parsed `mp` write
void multi_view_tick(void);                   // each loop: shows or hides it
void multi_view_toggle(void);
bool multi_view_visible(void);
// Steps the view: all three, Claude, Codex, Gemini, agents (step +1 or -1), turning it on.
void multi_view_cycle(int step);
// A tap at (x, y) while shown: on a row it goes full screen, in full screen it
// goes back to all three. On the agents page a session's row asks the app to
// bring that session's window forward ({"set":{"go":g,"r":row}}); elsewhere
// it goes back. False when the tap isn't the view's (the header).
bool multi_view_tap(int x, int y);
void multi_view_set_boxes(const uint8_t order[3], uint8_t hidden);   // device_settings.h
void multi_view_set_low(int pct);                                     // 0: no low warning
// A parsed `ag` write: the agents page (and, on `j`, show it).
void multi_view_show_agents(void);   // serial `agents page`: show it, print each row's y
void multi_view_agents(const AgentsData* d);
