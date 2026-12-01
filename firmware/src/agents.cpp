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
        d.count++;
    }
    d.chime = (doc["c"] | 0) != 0;
    d.jump = (doc["j"] | 0) != 0;
    d.gen = doc["g"] | -1;
    d.valid = true;
    *out = d;
    return true;
}

void agents_fmt_age(int32_t mins, char* buf, size_t cap) {
    if (!cap) return;
    if (mins <= 0) snprintf(buf, cap, "now");
    else if (mins >= 1440) snprintf(buf, cap, "%ldd %ldh", (long)(mins / 1440), (long)(mins % 1440 / 60));
    else if (mins >= 60) snprintf(buf, cap, "%ldh %ldm", (long)(mins / 60), (long)(mins % 60));
    else snprintf(buf, cap, "%ldm", (long)mins);
}
