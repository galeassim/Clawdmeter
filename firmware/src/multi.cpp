#include "multi.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

bool multi_is(const char* json) {
    // Cheap check before a full parse: the main payload never has this key.
    return json && strstr(json, "\"mp\"") != nullptr;
}

static int16_t pct_field(JsonVariant v) {
    if (!v.is<float>() && !v.is<int32_t>()) return -1;
    const float f = v.as<float>();
    return (int16_t)(f < 0 ? 0 : f > 999 ? 999 : (int)(f + 0.5f));
}

static int32_t mins_field(JsonVariant v) {
    if (!v.is<int32_t>()) return -1;
    const int32_t n = v.as<int32_t>();
    return n < 0 ? -1 : n;
}

static void copy_str(char* dst, size_t cap, const char* src) {
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

bool multi_parse(const char* json, MultiData* out) {
    JsonDocument doc;
    if (deserializeJson(doc, json)) return false;
    JsonVariant mp = doc["mp"];
    if (!mp.is<JsonArray>()) return false;

    MultiData d = {};
    for (JsonVariant r : mp.as<JsonArray>()) {
        const char* p = r["p"] | "";
        int i = strcmp(p, "cl") == 0 ? MP_CLAUDE : strcmp(p, "cx") == 0 ? MP_CODEX
              : strcmp(p, "gm") == 0 ? MP_GEMINI : -1;
        if (i < 0) continue;
        MultiRow& row = d.rows[i];
        row.present = true;
        row.session_pct = pct_field(r["s"]);
        row.session_reset = mins_field(r["sr"]);
        row.weekly_pct = pct_field(r["w"]);
        row.weekly_reset = mins_field(r["wr"]);
        row.fable_pct = pct_field(r["wf"]);
        row.resets_held = r["rc"].is<int32_t>() ? pct_field(r["rc"]) : -1;
        const char* rn = r["rn"] | "";
        size_t n = strlen(rn);
        if (n >= sizeof(row.resets_next)) n = sizeof(row.resets_next) - 1;
        memcpy(row.resets_next, rn, n);
        row.resets_next[n] = '\0';
        copy_str(row.forecast, sizeof row.forecast, r["fo"] | "");
        row.forecast_out = (r["fx"] | 0) == 1;
        row.age_min = r["a"] | 0;
        if (row.age_min < 0) row.age_min = 0;
        if (row.session_pct < 0 && row.weekly_pct < 0) row.present = false;
    }
    copy_str(d.hint, sizeof d.hint, doc["hd"] | "");
    d.valid = true;
    *out = d;
    return true;
}

int multi_left(int used_pct) {
    const int left = 100 - used_pct;
    return left < 0 ? 0 : left > 100 ? 100 : left;
}

void multi_fmt_reset(int32_t mins, char* buf, size_t cap) {
    if (!cap) return;
    if (mins < 0) {
        buf[0] = '\0';
    } else if (mins == 0) {
        snprintf(buf, cap, "now");
    } else if (mins >= 24 * 60) {
        snprintf(buf, cap, "%ldd %ldh", (long)(mins / 1440), (long)(mins % 1440 / 60));
    } else if (mins >= 60) {
        snprintf(buf, cap, "%ldh %ldm", (long)(mins / 60), (long)(mins % 60));
    } else {
        snprintf(buf, cap, "%ldm", (long)mins);
    }
}

MultiLayout multi_layout(int w, int h, bool round_panel) {
    MultiLayout l = {};
    // Three rows of a pill, a % and a bar need about 100 px each, and the
    // corners of a round panel would clip the first and last row.
    l.fits = !round_panel && w >= 300 && h >= 330;
    if (!l.fits) return l;
    l.pad = w / 48 > 6 ? w / 48 : 6;
    l.gap = h / 60 > 4 ? h / 60 : 4;
    l.row_h = (h - 2 * l.pad - 2 * l.gap) / 3;
    l.inner_pad = l.row_h / 18 > 6 ? l.row_h / 18 : 6;
    // pill line 22 + 48 px font line 51 + bar 14 + footer 14, with spacing
    l.big_pct = l.row_h - 2 * l.inner_pad >= 110;
    return l;
}

int multi_pace_diff(int used_pct, int32_t reset_min, int32_t window_min) {
    if (used_pct < 0 || reset_min < 0 || window_min <= 0) return MULTI_PACE_UNKNOWN;
    int32_t left = reset_min > window_min ? window_min : reset_min;
    const int even = (int)((int64_t)(window_min - left) * 100 / window_min);
    return used_pct - even;
}

void multi_fmt_pace(int diff, char* buf, size_t cap) {
    if (!cap) return;
    if (diff == MULTI_PACE_UNKNOWN) buf[0] = '\0';
    else if (diff >= -MULTI_PACE_SLACK && diff <= MULTI_PACE_SLACK) snprintf(buf, cap, "On pace");
    else if (diff > 0) snprintf(buf, cap, "%d%% over pace", diff);
    else snprintf(buf, cap, "%d%% under pace", -diff);
}