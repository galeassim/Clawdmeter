#include "ui_multi.h"
#include "agents.h"
#include <Arduino.h>
#include <lvgl.h>
#include <stdio.h>
#include <string.h>
#include "fable.h"
#include "layout.h"
#include "hal/board_caps.h"
#include "theme.h"
#include "ble.h"

LV_FONT_DECLARE(font_styrene_48);
LV_FONT_DECLARE(font_styrene_28);
LV_FONT_DECLARE(font_styrene_16);
LV_FONT_DECLARE(font_styrene_14);
LV_FONT_DECLARE(font_styrene_20);

// No `mp` write for this long: the daemon stopped sending them (stock app,
// disconnected), so the classic meters come back.
#define MULTI_SHOW_MS (3u * 60u * 1000u)
#define GEMINI_BLUE 0x7fa7f5
#define STALE_ROW_OPA 140

struct MeterW {
    lv_obj_t* pct;
    lv_obj_t* lbl;
    lv_obj_t* reset;
    lv_obj_t* track;
    lv_obj_t* fill;
    lv_obj_t* fable;
    lv_obj_t* tick;    // pace marker: where an even burn would be now
    lv_obj_t* foot;
};

struct RowW {
    lv_obj_t* box;
    lv_obj_t* pill;
    lv_obj_t* pill_lbl;
    lv_obj_t* extra;
    lv_obj_t* none;
    lv_obj_t* detail;  // full screen: credits and age, at the bottom
    lv_obj_t* fc;      // the burn-rate forecast, under the meters
    MeterW    m[3];   // [2]: Fable, in the full-screen view
};

static MultiLayout ML;
static lv_obj_t*   root;
static RowW        rows[MP_COUNT];
static MultiData   last;
static uint32_t    last_ms;
static bool        have_data;
static bool        enabled = true;
static bool        shown;
static int         focus = -1;   // a provider shown full screen, -1: all three
// Low: a window with low_pct or less left (0: never). Its box flashes red,
// and the update that makes a provider low shows it full screen (once per drop).
static int         low_pct = 10;
// The boxes' order, first on top, and the hidden ones (bit per provider).
static uint8_t     order[MP_COUNT] = { MP_CLAUDE, MP_CODEX, MP_GEMINI };
static uint8_t     hidden;
static bool        is_hidden(int i) { return hidden & (1 << i); }
static bool        low[MP_COUNT];
static int         flash_on = -1;
static int         W, H;
static int         header_h;   // the classic header's bottom (Clawd, clock, battery)

static const char* const NAMES[MP_COUNT] = { "Claude", "Codex", "Gemini" };

// The agents page: focus == AGENTS_PAGE, after the three providers.
#define AGENTS_PAGE MP_COUNT
struct AgentRowW {
    lv_obj_t* dot;
    lv_obj_t* tool;
    lv_obj_t* title;
    lv_obj_t* age;
};
static lv_obj_t*  ag_box;
static lv_obj_t*  ag_pill;
static lv_obj_t*  ag_sum;
static lv_obj_t*  ag_none;
static AgentRowW  ag_rows[AGENTS_MAX];
static AgentsData ag;
static int        ag_top, ag_line;      // row geometry inside ag_box, from draw_agents
static int        ag_hit = -1;          // the row just tapped, lit briefly
static uint32_t   ag_hit_ms;
#define AG_HIT_MS 400

static lv_obj_t* plain(lv_obj_t* parent) {
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t* text(lv_obj_t* parent, const lv_font_t* f) {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_label_set_text(l, "");
    return l;
}

static void make_meter(lv_obj_t* box, MeterW* m) {
    m->pct = text(box, &font_styrene_48);
    m->lbl = text(box, &font_styrene_20);
    m->reset = text(box, &font_styrene_20);
    lv_obj_set_style_text_align(m->reset, LV_TEXT_ALIGN_RIGHT, 0);
    m->track = plain(box);
    lv_obj_set_style_bg_opa(m->track, LV_OPA_COVER, 0);
    m->fill = plain(m->track);
    lv_obj_set_style_bg_opa(m->fill, LV_OPA_COVER, 0);
    m->fable = plain(m->track);
    lv_obj_set_style_bg_opa(m->fable, LV_OPA_COVER, 0);
    m->tick = plain(m->track);
    lv_obj_set_style_bg_opa(m->tick, LV_OPA_COVER, 0);
    m->foot = text(box, &font_styrene_16);
}

void multi_view_init(void) {
    const BoardCaps& caps = board_caps();
    W = caps.width;
    H = caps.height;
    ML = multi_layout(W, H, caps.round_panel);
    if (!ML.fits) return;
    // Created after the meters, so it sits above them; the face and alerts
    // are on lv_layer_top, above this.
    // The rows go under the classic header when they fit there (update()).
    const Layout L = layout_compute(LayoutShape{ (int16_t)W, (int16_t)H, caps.round_panel });
    header_h = L.logo_y + (L.small_icons ? LAYOUT_LOGO_SLOT_SMALL : LAYOUT_LOGO_SLOT);
    root = plain(lv_screen_active());
    lv_obj_set_size(root, W, H);
    lv_obj_set_pos(root, 0, 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < MP_COUNT; i++) {
        RowW& r = rows[i];
        r.box = plain(root);
        lv_obj_set_pos(r.box, ML.pad, ML.pad + i * (ML.row_h + ML.gap));
        lv_obj_set_size(r.box, W - 2 * ML.pad, ML.row_h);
        lv_obj_set_style_bg_opa(r.box, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(r.box, ML.row_h / 7, 0);
        r.pill = plain(r.box);
        lv_obj_set_size(r.pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(r.pill, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(r.pill, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_hor(r.pill, 12, 0);
        lv_obj_set_style_pad_ver(r.pill, 3, 0);
        lv_obj_set_pos(r.pill, ML.inner_pad, ML.inner_pad);
        r.pill_lbl = text(r.pill, &font_styrene_20);
        lv_label_set_text(r.pill_lbl, NAMES[i]);
        r.extra = text(r.box, &font_styrene_20);
        lv_obj_set_style_text_align(r.extra, LV_TEXT_ALIGN_RIGHT, 0);
        r.none = text(r.box, &font_styrene_20);
        // Gemini's only source is T3 Code's cache.
        lv_label_set_text(r.none, i == MP_GEMINI ? "No numbers from T3 Code yet" : "No numbers yet");
        r.fc = text(r.box, &font_styrene_16);
        r.detail = text(r.box, &font_styrene_20);
        lv_obj_set_style_text_line_space(r.detail, 6, 0);
        lv_obj_add_flag(r.detail, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_border_color(r.box, THEME_RED, 0);
        lv_obj_set_style_border_width(r.box, 3, 0);
        lv_obj_set_style_border_opa(r.box, LV_OPA_TRANSP, 0);
        for (MeterW& m : r.m) make_meter(r.box, &m);
    }
    ag_box = plain(root);
    lv_obj_set_style_bg_opa(ag_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ag_box, ML.row_h / 7, 0);
    lv_obj_add_flag(ag_box, LV_OBJ_FLAG_HIDDEN);
    ag_pill = plain(ag_box);
    lv_obj_set_size(ag_pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(ag_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ag_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(ag_pill, 12, 0);
    lv_obj_set_style_pad_ver(ag_pill, 3, 0);
    lv_obj_set_pos(ag_pill, ML.inner_pad, ML.inner_pad);
    lv_label_set_text(text(ag_pill, &font_styrene_20), "Agents");
    ag_sum = text(ag_box, &font_styrene_20);
    lv_obj_set_style_text_align(ag_sum, LV_TEXT_ALIGN_RIGHT, 0);
    ag_none = text(ag_box, &font_styrene_20);
    lv_label_set_text(ag_none, "No active sessions");
    for (AgentRowW& a : ag_rows) {
        a.dot = plain(ag_box);
        lv_obj_set_style_bg_opa(a.dot, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(a.dot, LV_RADIUS_CIRCLE, 0);
        a.tool = text(ag_box, &font_styrene_16);
        a.title = text(ag_box, &font_styrene_20);
        lv_label_set_long_mode(a.title, LV_LABEL_LONG_DOT);
        a.age = text(ag_box, &font_styrene_16);
        lv_obj_set_style_text_align(a.age, LV_TEXT_ALIGN_RIGHT, 0);
    }
}

static lv_color_t used_color(int used) {
    return used >= 90 ? THEME_RED : used >= 70 ? THEME_AMBER : THEME_GREEN;
}

static void hide_meter(MeterW* m) {
    lv_obj_t* parts[] = { m->pct, m->lbl, m->reset, m->track, m->foot };
    for (lv_obj_t* o : parts) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

// One meter at (x, y), w wide: "% left" + label, the reset, a bar, a footer.
// window_min > 0: the window's length, for the pace tick (and, full screen,
// the pace footer). tall: the full-screen view's thicker bar.
static int draw_meter(MeterW* m, int x, int y, int w, bool wide, int used, int32_t reset_min,
                       const char* what, int fable_pct, int32_t window_min, bool tall = false) {
    lv_obj_t* parts[] = { m->pct, m->lbl, m->reset, m->track, m->foot };
    for (lv_obj_t* o : parts) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    const bool big = wide && ML.big_pct;
    const lv_font_t* pf = big ? &font_styrene_48 : &font_styrene_28;
    const lv_font_t* lf = wide ? &font_styrene_20 : &font_styrene_16;
    char buf[40];
    char rs[16];
    multi_fmt_reset(reset_min, rs, sizeof rs);

    lv_obj_set_style_text_font(m->pct, pf, 0);
    lv_obj_set_style_text_color(m->pct, THEME_TEXT, 0);
    snprintf(buf, sizeof buf, "%d%%", multi_left(used));
    lv_label_set_text(m->pct, buf);
    lv_obj_set_pos(m->pct, x, y);
    lv_obj_update_layout(m->pct);
    const int pct_w = lv_obj_get_width(m->pct);
    const int pct_h = pf->line_height;

    // Label beside the %, on its baseline.
    lv_obj_set_style_text_font(m->lbl, lf, 0);
    lv_obj_set_style_text_color(m->lbl, THEME_DIM, 0);
    lv_label_set_text(m->lbl, what);
    const int lbl_y = y + pct_h - pf->base_line - (lf->line_height - lf->base_line);
    lv_obj_set_pos(m->lbl, x + pct_w + 8, lbl_y);

    // Reset: right of the label row on a wide meter, in the footer on a half one.
    lv_obj_set_style_text_color(m->reset, THEME_DIM, 0);
    if (wide) {
        if (rs[0]) snprintf(buf, sizeof buf, "resets %s", rs);
        else buf[0] = '\0';
        lv_label_set_text(m->reset, buf);
        lv_obj_set_width(m->reset, w / 2);
        lv_obj_set_pos(m->reset, x + w - w / 2, lbl_y);
    } else {
        lv_obj_add_flag(m->reset, LV_OBJ_FLAG_HIDDEN);
    }

    const int bar_h = tall ? 22 : big ? 14 : 12;
    // Digits have no descent: the bar sits just under the label's descenders.
    const int bar_y = y + pct_h - pf->base_line + lf->base_line + 3;
    lv_obj_set_pos(m->track, x, bar_y);
    lv_obj_set_size(m->track, w, bar_h);
    lv_obj_set_style_radius(m->track, bar_h / 2, 0);
    lv_obj_set_style_bg_color(m->track, THEME_BAR_BG, 0);
    const int v = used < 0 ? 0 : used > 100 ? 100 : used;
    const int fill_w = fable_fill_w(w, v);
    lv_obj_set_size(m->fill, fill_w, bar_h);
    lv_obj_set_style_radius(m->fill, bar_h / 2, 0);
    lv_obj_set_style_bg_color(m->fill, used_color(used), 0);
    const int fw = fable_overlay_w(fable_pct, v, w, fill_w);
    if (fw > 0) {
        lv_obj_clear_flag(m->fable, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(m->fable, 0, 3);
        lv_obj_set_size(m->fable, fw, bar_h - 6);
        lv_obj_set_style_radius(m->fable, (bar_h - 6) / 2, 0);
        lv_obj_set_style_bg_color(m->fable, lv_color_hex(theme_fable_hex()), 0);
    } else {
        lv_obj_add_flag(m->fable, LV_OBJ_FLAG_HIDDEN);
    }

    // Pace tick: where an even burn through the window would have the bar now.
    const int pace = multi_pace_diff(v, reset_min, window_min);
    if (pace != MULTI_PACE_UNKNOWN) {
        const int even = v - pace;
        int tx = (int)((int64_t)w * even / 100) - 1;
        if (tx < 2) tx = 2;
        if (tx > w - 5) tx = w - 5;
        lv_obj_clear_flag(m->tick, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(m->tick, tx, 0);
        lv_obj_set_size(m->tick, 3, bar_h);
        lv_obj_set_style_bg_color(m->tick, THEME_TEXT, 0);
    } else {
        lv_obj_add_flag(m->tick, LV_OBJ_FLAG_HIDDEN);
    }

    const lv_font_t* ff = tall ? &font_styrene_20 : &font_styrene_16;
    lv_obj_set_style_text_font(m->foot, ff, 0);
    lv_obj_set_style_text_color(m->foot, THEME_DIM, 0);
    lv_obj_set_pos(m->foot, x, bar_y + bar_h + 3);
    lv_obj_set_width(m->foot, w);
    if (tall && pace != MULTI_PACE_UNKNOWN) {
        multi_fmt_pace(pace, buf, sizeof buf);
        lv_label_set_text(m->foot, buf);
        if (pace > MULTI_PACE_SLACK) lv_obj_set_style_text_color(m->foot, THEME_AMBER, 0);
    } else if (fable_pct >= 0) {
        snprintf(buf, sizeof buf, "Fable %d%% left", multi_left(fable_pct));
        lv_label_set_text(m->foot, buf);
    } else if (!wide && rs[0]) {
        snprintf(buf, sizeof buf, "resets %s", rs);
        lv_label_set_text(m->foot, buf);
    } else {
        lv_obj_add_flag(m->foot, LV_OBJ_FLAG_HIDDEN);
        return bar_y + bar_h;
    }
    return bar_y + bar_h + 3 + ff->line_height;
}

// Draws row i and returns the height its content needs.
// full_h > 0: the full-screen view, the box that tall.
static int draw_row(int i, int full_h) {
    RowW& r = rows[i];
    const MultiRow& d = last.rows[i];
    const int bw = W - 2 * ML.pad;
    const int iw = bw - 2 * ML.inner_pad;
    lv_obj_set_style_bg_color(r.box, THEME_PANEL, 0);
    lv_obj_set_style_bg_color(r.pill, THEME_BAR_BG, 0);
    lv_obj_set_style_text_color(r.pill_lbl, i == MP_CLAUDE ? THEME_ACCENT : i == MP_GEMINI
                                ? lv_color_hex(GEMINI_BLUE) : THEME_TEXT, 0);

    // Header right: reset credits, or the age of stale numbers. Full screen,
    // they go in the detail block at the bottom instead.
    char buf[96] = "";
    const bool stale = d.present && d.age_min >= MULTI_STALE_MIN;
    if (full_h > 0) {
        // left empty
    } else if (stale) {
        if (d.age_min >= 120) snprintf(buf, sizeof buf, "updated %ldh ago", (long)(d.age_min / 60));
        else snprintf(buf, sizeof buf, "updated %ldm ago", (long)d.age_min);
    } else if (d.resets_held > 0 && d.resets_next[0]) {
        snprintf(buf, sizeof buf, "%d resets held, next %s", d.resets_held, d.resets_next);
    } else if (d.resets_held >= 0) {
        snprintf(buf, sizeof buf, "%d resets held", d.resets_held);
    }
    lv_label_set_text(r.extra, buf);
    lv_obj_set_style_text_color(r.extra, THEME_DIM, 0);
    lv_obj_set_width(r.extra, iw * 2 / 3);
    lv_obj_set_pos(r.extra, ML.inner_pad + iw - iw * 2 / 3, ML.inner_pad + 3);
    lv_obj_set_style_opa(r.box, stale ? STALE_ROW_OPA : LV_OPA_COVER, 0);

    const int top = ML.inner_pad + font_styrene_20.line_height + 10;   // under the pill
    const int bottom_pad = ML.inner_pad + 4;
    for (MeterW& m : r.m) hide_meter(&m);
    lv_obj_add_flag(r.detail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(r.fc, LV_OBJ_FLAG_HIDDEN);
    if (!d.present) {
        lv_obj_clear_flag(r.none, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(r.none, THEME_DIM, 0);
        lv_obj_set_pos(r.none, ML.inner_pad, top);
        return full_h > 0 ? full_h : top + font_styrene_20.line_height + bottom_pad;
    }
    lv_obj_add_flag(r.none, LV_OBJ_FLAG_HIDDEN);
    const bool has_s = d.session_pct >= 0, has_w = d.weekly_pct >= 0;
    if (full_h > 0) {
        // Full screen: every window as its own wide meter with a pace line,
        // Fable included, centred above a detail block (credits, age).
        int len = 0, lines = 0;
        if (d.forecast[0]) {
            len += snprintf(buf + len, sizeof buf - len, "%s", d.forecast);
            lines++;
        }
        if (d.resets_held >= 0) {
            len += snprintf(buf + len, sizeof buf - len, "%s%d reset credit%s held", lines ? "\n" : "", d.resets_held,
                            d.resets_held == 1 ? "" : "s");
            lines++;
        }
        if (d.resets_next[0]) {
            len += snprintf(buf + len, sizeof buf - len, "%sNext one expires %s", lines ? "\n" : "", d.resets_next);
            lines++;
        }
        if (d.age_min >= 1) snprintf(buf + len, sizeof buf - len, "%sUpdated %ldm ago", lines ? "\n" : "", (long)d.age_min);
        else snprintf(buf + len, sizeof buf - len, "%sUpdated just now", lines ? "\n" : "");
        lines++;
        const int detail_h = lines * font_styrene_20.line_height + (lines - 1) * 6;
        const int detail_y = full_h - bottom_pad - detail_h;
        lv_label_set_text(r.detail, buf);
        lv_obj_set_style_text_color(r.detail, THEME_DIM, 0);
        lv_obj_set_pos(r.detail, ML.inner_pad, detail_y);
        lv_obj_clear_flag(r.detail, LV_OBJ_FLAG_HIDDEN);

        struct { int used; int32_t reset; int32_t win; const char* what; } ms[3];
        int n = 0;
        if (has_s) ms[n++] = { d.session_pct, d.session_reset, MULTI_5H_MIN, "left this 5-hour" };
        if (has_w) ms[n++] = { d.weekly_pct, d.weekly_reset, MULTI_WEEK_MIN, "left this week" };
        if (d.fable_pct >= 0) ms[n++] = { d.fable_pct, d.weekly_reset, MULTI_WEEK_MIN, "Fable this week" };
        // Measure one meter, then centre them all between the pill and the details.
        const int mh = n ? draw_meter(&r.m[0], ML.inner_pad, top, iw, true, ms[0].used, ms[0].reset,
                                      ms[0].what, -1, ms[0].win, true) - top : 0;
        const int room = detail_y - 16 - top;
        int gap = n > 1 ? (room - n * mh) / (n + 1) : 0;
        if (gap > 40) gap = 40;
        if (gap < 12) gap = 12;
        int y = top + (room - n * mh - (n - 1) * gap) / 2;
        if (y < top) y = top;
        for (int k = 0; k < n; k++) {
            draw_meter(&r.m[k], ML.inner_pad, y, iw, true, ms[k].used, ms[k].reset, ms[k].what, -1, ms[k].win, true);
            y += mh + gap;
        }
        return full_h;
    }
    int b;
    if (has_s && has_w) {
        const int hw = (iw - 16) / 2;
        const int b0 = draw_meter(&r.m[0], ML.inner_pad, top, hw, false, d.session_pct, d.session_reset,
                                  "5-hour", -1, MULTI_5H_MIN);
        const int b1 = draw_meter(&r.m[1], ML.inner_pad + hw + 16, top, hw, false, d.weekly_pct,
                                  d.weekly_reset, "weekly", d.fable_pct, MULTI_WEEK_MIN);
        b = b0 > b1 ? b0 : b1;
    } else if (has_w) {
        b = draw_meter(&r.m[0], ML.inner_pad, top, iw, true, d.weekly_pct, d.weekly_reset,
                       "left this week", d.fable_pct, MULTI_WEEK_MIN);
    } else {
        b = draw_meter(&r.m[0], ML.inner_pad, top, iw, true, d.session_pct, d.session_reset,
                       "left this 5-hour", -1, MULTI_5H_MIN);
    }
    if (d.forecast[0]) {
        lv_label_set_text(r.fc, d.forecast);
        lv_obj_set_style_text_color(r.fc, d.forecast_out ? THEME_AMBER : THEME_DIM, 0);
        lv_obj_set_pos(r.fc, ML.inner_pad, b + 4);
        lv_obj_clear_flag(r.fc, LV_OBJ_FLAG_HIDDEN);
        b += 4 + font_styrene_16.line_height;
    }
    return b + bottom_pad;
}
static lv_color_t agent_color(AgentState s) {
    return s == AG_WAITING ? THEME_AMBER : s == AG_WORKING ? THEME_GREEN : THEME_DIM;
}

// The agents page in a box h tall: a summary, then one line per session.
static void draw_agents(int h) {
    const int bw = W - 2 * ML.pad;
    const int iw = bw - 2 * ML.inner_pad;
    lv_obj_set_style_bg_color(ag_box, THEME_PANEL, 0);
    lv_obj_set_style_bg_color(ag_pill, THEME_BAR_BG, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(ag_pill, 0), THEME_TEXT, 0);
    int n[3] = { 0, 0, 0 }, stuck = 0;
    for (int i = 0; i < ag.count; i++) {
        n[ag.rows[i].state]++;
        if (ag.rows[i].stuck) stuck++;
    }
    char buf[64] = "";
    int len = 0;
    if (stuck) len += snprintf(buf + len, sizeof buf - len, "%d stuck", stuck);
    if (n[AG_WAITING]) len += snprintf(buf + len, sizeof buf - len, "%s%d waiting", len ? ", " : "", n[AG_WAITING]);
    if (n[AG_WORKING]) len += snprintf(buf + len, sizeof buf - len, "%s%d working", len ? ", " : "", n[AG_WORKING]);
    if (!len && n[AG_DONE]) snprintf(buf, sizeof buf, "%d done", n[AG_DONE]);
    lv_label_set_text(ag_sum, buf);
    lv_obj_set_style_text_color(ag_sum, stuck ? THEME_RED : n[AG_WAITING] ? THEME_AMBER : THEME_DIM, 0);
    lv_obj_set_width(ag_sum, iw * 2 / 3);
    lv_obj_set_pos(ag_sum, ML.inner_pad + iw - iw * 2 / 3, ML.inner_pad + 3);

    const int top = ML.inner_pad + font_styrene_20.line_height + 14;
    const int room = h - top - ML.inner_pad;
    int line = ag.count ? room / ag.count : 0;
    if (line > 52) line = 52;
    ag_top = top;
    ag_line = line;
    if (ag.count == 0) {
        lv_obj_clear_flag(ag_none, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(ag_none, THEME_DIM, 0);
        lv_obj_set_pos(ag_none, ML.inner_pad, top);
    } else {
        lv_obj_add_flag(ag_none, LV_OBJ_FLAG_HIDDEN);
    }
    const int dot = 14, tool_w = 34, age_w = 64;
    const int tf = font_styrene_20.line_height, sf = font_styrene_16.line_height;
    for (int i = 0; i < AGENTS_MAX; i++) {
        AgentRowW& w = ag_rows[i];
        lv_obj_t* parts[] = { w.dot, w.tool, w.title, w.age };
        if (i >= ag.count) {
            for (lv_obj_t* o : parts) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        for (lv_obj_t* o : parts) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
        const AgentRow& a = ag.rows[i];
        const int y = top + i * line;
        lv_obj_set_size(w.dot, dot, dot);
        lv_obj_set_pos(w.dot, ML.inner_pad, y + (tf - dot) / 2);
        lv_obj_set_style_bg_color(w.dot, a.stuck ? THEME_RED : agent_color(a.state), 0);
        lv_obj_set_style_bg_opa(w.dot, LV_OPA_COVER, 0);
        int x = ML.inner_pad + dot + 10;
        lv_label_set_text(w.tool, a.codex ? "CX" : "CL");
        lv_obj_set_style_text_color(w.tool, a.codex ? THEME_TEXT : THEME_ACCENT, 0);
        lv_obj_set_pos(w.tool, x, y + (tf - sf) / 2 + 1);
        x += tool_w;
        lv_label_set_text(w.title, a.title[0] ? a.title : "(untitled)");
        lv_obj_set_style_text_color(w.title, a.state == AG_DONE ? THEME_DIM : THEME_TEXT, 0);
        lv_obj_set_width(w.title, ML.inner_pad + iw - age_w - 8 - x);
        lv_obj_set_pos(w.title, x, y);
        if (a.stuck == AG_STUCK_LOOP) snprintf(buf, sizeof buf, "loop");
        else if (a.stuck) snprintf(buf, sizeof buf, "stuck");
        else agents_fmt_age(a.minutes, buf, sizeof buf);
        lv_label_set_text(w.age, buf);
        lv_obj_set_style_text_color(w.age, a.stuck ? THEME_RED : a.state == AG_WAITING ? THEME_AMBER : THEME_DIM, 0);
        lv_obj_set_width(w.age, age_w);
        lv_obj_set_pos(w.age, ML.inner_pad + iw - age_w, y + (tf - sf) / 2 + 1);
    }
}

static void relayout(void) {
    if (!root || !have_data) return;
    lv_obj_set_style_bg_color(root, THEME_BG, 0);
    if (focus == AGENTS_PAGE) {
        const int y0 = header_h + ML.gap;
        const int h = H - ML.pad - y0;
        lv_obj_set_pos(root, 0, header_h);
        lv_obj_set_size(root, W, H - header_h);
        for (int i = 0; i < MP_COUNT; i++) lv_obj_add_flag(rows[i].box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(ag_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(ag_box, ML.pad, y0 - header_h);
        lv_obj_set_size(ag_box, W - 2 * ML.pad, h);
        draw_agents(h);
        return;
    }
    lv_obj_add_flag(ag_box, LV_OBJ_FLAG_HIDDEN);
    if (focus >= 0) {
        // One provider under the header, the box filling the rest.
        const int y0 = header_h + ML.gap;
        const int h = H - ML.pad - y0;
        lv_obj_set_pos(root, 0, header_h);
        lv_obj_set_size(root, W, H - header_h);
        for (int i = 0; i < MP_COUNT; i++) {
            if (i != focus) { lv_obj_add_flag(rows[i].box, LV_OBJ_FLAG_HIDDEN); continue; }
            lv_obj_clear_flag(rows[i].box, LV_OBJ_FLAG_HIDDEN);
            draw_row(i, h);
            lv_obj_set_pos(rows[i].box, ML.pad, y0 - header_h);
            lv_obj_set_height(rows[i].box, h);
        }
        return;
    }
    int need[MP_COUNT], total = 2 * ML.gap, n = 0;
    for (int i = 0; i < MP_COUNT; i++) {
        need[i] = 0;
        if (is_hidden(i)) { lv_obj_add_flag(rows[i].box, LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_clear_flag(rows[i].box, LV_OBJ_FLAG_HIDDEN);
        total += need[i] = draw_row(i, 0);
        n++;
    }
    if (n == 0) return;
    // Each row is as tall as its content. Under the classic header when the
    // three fit there; else full screen. Spare height is shared out evenly.
    const int y0 = header_h + ML.gap + total + ML.pad <= H ? header_h + ML.gap : ML.pad;
    const int spare = (H - ML.pad - y0 - total) / n;
    const int root_y = y0 == ML.pad ? 0 : header_h;
    lv_obj_set_pos(root, 0, root_y);
    lv_obj_set_size(root, W, H - root_y);
    int y = y0 - root_y;
    for (int k = 0; k < MP_COUNT; k++) {
        const int i = order[k];
        if (is_hidden(i)) continue;
        lv_obj_set_pos(rows[i].box, ML.pad, y);
        lv_obj_set_height(rows[i].box, need[i] + spare);
        y += need[i] + spare + ML.gap;
    }
}

void multi_view_update(const MultiData* d) {
    if (!root || !d || !d->valid) return;
    last = *d;
    have_data = true;
    last_ms = lv_tick_get();
    // A provider newly low takes the screen (the lowest, if several), once:
    // a tap or swipe moves on and it stays put until it recovers and drops again.
    int grab = -1, grab_left = 101;
    for (int i = 0; i < MP_COUNT; i++) {
        const MultiRow& r = d->rows[i];
        int left = 101;
        if (r.present && r.session_pct >= 0) left = multi_left(r.session_pct);
        if (r.present && r.weekly_pct >= 0 && multi_left(r.weekly_pct) < left) left = multi_left(r.weekly_pct);
        const bool now_low = low_pct > 0 && !is_hidden(i) && left <= low_pct;
        if (now_low && !low[i] && left < grab_left) { grab = i; grab_left = left; }
        if (!now_low) lv_obj_set_style_border_opa(rows[i].box, LV_OPA_TRANSP, 0);
        low[i] = now_low;
    }
    if (grab >= 0) {
        focus = grab;
        enabled = true;
        Serial.printf("allview: %s low (%d%% left), full screen\n", NAMES[grab], grab_left);
    }
    relayout();
    multi_view_tick();
}

void multi_view_tick(void) {
    if (!root) return;
    const bool show = enabled && have_data && lv_tick_get() - last_ms < MULTI_SHOW_MS;
    // Low boxes keep a steady, half-strength red border (a flash was too much).
    const int phase = (int)((lv_tick_get() / 500) & 1);
    if (show && phase != flash_on) {
        flash_on = phase;
        for (int i = 0; i < MP_COUNT; i++)
            if (low[i]) lv_obj_set_style_border_opa(rows[i].box, LV_OPA_50, 0);
        // Waiting and stuck sessions' dots blink on the agents page.
        if (focus == AGENTS_PAGE)
            for (int i = 0; i < ag.count; i++)
                if (ag.rows[i].state == AG_WAITING || ag.rows[i].stuck)
                    lv_obj_set_style_bg_opa(ag_rows[i].dot, phase ? LV_OPA_COVER : LV_OPA_30, 0);
    }
    if (ag_hit >= 0 && lv_tick_get() - ag_hit_ms >= AG_HIT_MS) {
        lv_obj_set_style_bg_opa(ag_rows[ag_hit].title, LV_OPA_TRANSP, 0);
        ag_hit = -1;
    }
    if (show == shown) return;
    shown = show;
    if (show) lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

void multi_view_toggle(void) {
    enabled = !enabled;
    multi_view_tick();
}

bool multi_view_visible(void) { return shown; }

void multi_view_cycle(int step) {
    if (!root) return;
    enabled = true;
    // All, then each shown provider in order, then agents, round and round.
    int seq[MP_COUNT + 2], pages = 0;
    seq[pages++] = -1;
    for (int k = 0; k < MP_COUNT; k++)
        if (!is_hidden(order[k])) seq[pages++] = order[k];
    seq[pages++] = AGENTS_PAGE;
    int at = 0;
    for (int k = 0; k < pages; k++)
        if (seq[k] == focus) at = k;
    focus = seq[(at + step + 2 * pages) % pages];
    relayout();
    multi_view_tick();
}

// Which session row a y (relative to root) falls on, or -1.
static int agent_row_at(int ry) {
    if (!ag_line || lv_obj_has_flag(ag_box, LV_OBJ_FLAG_HIDDEN)) return -1;
    const int by = ry - lv_obj_get_y(ag_box) - ag_top;
    if (by < -ag_line / 4) return -1;
    int r = by < 0 ? 0 : by / ag_line;
    return r < ag.count ? r : -1;
}

bool multi_view_tap(int x, int y) {
    (void)x;
    if (!root || !shown) return false;
    if (focus == AGENTS_PAGE) {
        // A session's row: ask the app to bring its window forward.
        const int r = agent_row_at(y - lv_obj_get_y(root));
        if (r >= 0) {
            char msg[48];
            snprintf(msg, sizeof msg, "{\"set\":{\"go\":%ld,\"r\":%d}}", (long)ag.gen, r);
            ble_send_text(msg);
            ag_hit = r;
            ag_hit_ms = lv_tick_get();
            lv_obj_set_style_bg_color(ag_rows[r].title, THEME_BAR_BG, 0);
            lv_obj_set_style_bg_opa(ag_rows[r].title, LV_OPA_COVER, 0);
            Serial.printf("agents: row %d tapped, %s\n", r, msg);
            return true;
        }
        focus = -1;
    } else if (focus >= 0) {
        focus = -1;                   // back to all three
    } else {
        const int ry = y - lv_obj_get_y(root);
        for (int i = 0; i < MP_COUNT; i++) {
            if (is_hidden(i)) continue;
            const int by = lv_obj_get_y(rows[i].box);
            if (ry >= by && ry < by + lv_obj_get_height(rows[i].box)) focus = i;
        }
        if (focus < 0) return false;  // the header: the director has it
    }
    relayout();
    return true;
}

static void clear_low(int i) {
    low[i] = false;
    if (rows[i].box) lv_obj_set_style_border_opa(rows[i].box, LV_OPA_TRANSP, 0);
}

void multi_view_set_boxes(const uint8_t o[3], uint8_t h) {
    memcpy(order, o, sizeof order);
    hidden = h & 0x7;
    for (int i = 0; i < MP_COUNT; i++)
        if (is_hidden(i)) clear_low(i);
    if (focus >= 0 && focus < MP_COUNT && is_hidden(focus)) focus = -1;
    relayout();
}

void multi_view_set_low(int pct) {
    low_pct = pct;
    // Clear what no longer counts; the next update judges afresh.
    for (int i = 0; i < MP_COUNT; i++) {
        if (!low[i]) continue;
        const MultiRow& r = last.rows[i];
        int left = 101;
        if (r.present && r.session_pct >= 0) left = multi_left(r.session_pct);
        if (r.present && r.weekly_pct >= 0 && multi_left(r.weekly_pct) < left) left = multi_left(r.weekly_pct);
        if (!(pct > 0 && left <= pct)) clear_low(i);
    }
}

void multi_view_show_agents(void) {
    focus = AGENTS_PAGE;
    enabled = true;
    relayout();
    multi_view_tick();
    for (int i = 0; i < ag.count; i++)
        Serial.printf("agents: row %d at y %d\n", i,
                      (int)(lv_obj_get_y(root) + lv_obj_get_y(ag_box) + ag_top + i * ag_line + ag_line / 2));
}

void multi_view_agents(const AgentsData* d) {
    if (!root || !d || !d->valid) return;
    ag = *d;
    if (d->jump) {
        focus = AGENTS_PAGE;
        enabled = true;
        Serial.println("allview: a session is waiting, agents page");
    }
    if (focus == AGENTS_PAGE) relayout();
    multi_view_tick();
}
