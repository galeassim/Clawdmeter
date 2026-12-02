#include "agents.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

bool agents_is(const char* json) {
    return json && strstr(json, "\"ag\"") != nullptr;
}

bool agents_parse(const char* json, AgentsData* out) {
    JsonDocument doc;
    if (deserializeJson(doc, json)) return false;
    JsonVariant ag = doc["ag"];
    if (!ag.is<JsonArray>()) return false;
    AgentsData d = {};
    for (JsonVariant r : ag.as<JsonArray>()) {
        if (d.count >= AGENTS_MAX) break;
        if (!r.is<JsonArray>()) continue;
        AgentRow& row = d.rows[d.count];
        const char* tool = r[0] | "";
        const char* st = r[1] | "";
        row.codex = strcmp(tool, "cx") == 0;
        row.state = st[0] == 'w' ? AG_WAITING : st[0] == 'd' ? AG_DONE : AG_WORKING;
        row.minutes = r[2] | 0;
        if (row.minutes < 0) row.minutes = 0;
        const char* t = r[3] | "";
        size_t n = strlen(t);
        if (n >= sizeof(row.title)) n = sizeof(row.title) - 1;
        memcpy(row.title, t, n);
        row.title[n] = '\0';
        row.quiet = r[4] | 0;
        if (row.quiet < 0) row.quiet = 0;
        row.stuck = AG_NOT_STUCK;
        d.count++;
    }
    d.chime = (doc["c"] | 0) != 0;
    d.jump = (doc["j"] | 0) != 0;
    d.gen = doc["g"] | -1;
    d.valid = true;
    *out = d;
    return true;
}

int agents_mark_stuck(AgentsData* d, bool on, int after_min) {
    int n = 0;
    for (int i = 0; i < d->count; i++) {
        AgentRow& r = d->rows[i];
        r.stuck = AG_NOT_STUCK;
        if (!on || r.state != AG_WORKING || r.quiet <= 0) continue;
        if (r.quiet >= AGENT_LOOPING) r.stuck = AG_STUCK_LOOP;
        else if (r.quiet >= after_min) r.stuck = AG_STUCK_QUIET;
        if (r.stuck != AG_NOT_STUCK) n++;
    }
    return n;
}

void agents_stuck_text(const AgentRow& r, char* buf, size_t cap) {
    const char* t = r.title[0] ? r.title : (r.codex ? "A Codex session" : "A Claude session");
    if (r.stuck == AG_STUCK_LOOP) snprintf(buf, cap, "%s: same command failing", t);
    else snprintf(buf, cap, "%s: no tool call in %ld min", t, (long)r.quiet);
}

uint32_t agents_row_key(const AgentRow& r) {
    uint32_t h = r.codex ? 0x9e3779b9u : 0x811c9dc5u;
    for (const char* c = r.title; *c; c++) h = (h ^ (uint8_t)*c) * 0x01000193u;
    return h;
}

void agents_fmt_age(int32_t mins, char* buf, size_t cap) {
    if (!cap) return;
    if (mins <= 0) snprintf(buf, cap, "now");
    else if (mins >= 1440) snprintf(buf, cap, "%ldd %ldh", (long)(mins / 1440), (long)(mins % 1440 / 60));
    else if (mins >= 60) snprintf(buf, cap, "%ldh %ldm", (long)(mins / 60), (long)(mins % 60));
    else snprintf(buf, cap, "%ldm", (long)mins);
}
