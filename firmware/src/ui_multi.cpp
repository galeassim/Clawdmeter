#include "ui_multi.h"
#include <lvgl.h>
#include <stdio.h>
#include <string.h>
#include "fable.h"
#include "layout.h"
#include "hal/board_caps.h"
#include "theme.h"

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
    lv_obj_t* foot;
};

struct RowW {
    lv_obj_t* box;
    lv_obj_t* pill;
    lv_obj_t* pill_lbl;
    lv_obj_t* extra;
    lv_obj_t* none;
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
static int         W, H;
static int         header_h;   // the classic header's bottom (Clawd, clock, battery)

static const char* const NAMES[MP_COUNT] = { "Claude", "Codex", "Gemini" };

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
        lv_label_set_text(r.none, "no data");
        for (MeterW& m : r.m) make_meter(r.box, &m);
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
static int draw_meter(MeterW* m, int x, int y, int w, bool wide, int used, int32_t reset_min,
                       const char* what, int fable_pct) {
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

    const int bar_h = big ? 14 : 12;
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

    lv_obj_set_style_text_color(m->foot, THEME_DIM, 0);
    lv_obj_set_pos(m->foot, x, bar_y + bar_h + 3);
    lv_obj_set_width(m->foot, w);
    if (fable_pct >= 0) {
        snprintf(buf, sizeof buf, "Fable %d%% left", multi_left(fable_pct));
        lv_label_set_text(m->foot, buf);
    } else if (!wide && rs[0]) {
        snprintf(buf, sizeof buf, "resets %s", rs);
        lv_label_set_text(m->foot, buf);
    } else {
        lv_obj_add_flag(m->foot, LV_OBJ_FLAG_HIDDEN);
        return bar_y + bar_h;
    }
    return bar_y + bar_h + 3 + font_styrene_16.line_height;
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

    // Header right: reset credits, or the age of stale numbers.
    char buf[48] = "";
    const bool stale = d.present && d.age_min >= MULTI_STALE_MIN;
    if (stale) {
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
    if (!d.present) {
        lv_obj_clear_flag(r.none, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(r.none, THEME_DIM, 0);
        lv_obj_set_pos(r.none, ML.inner_pad, top);
        return top + font_styrene_20.line_height + bottom_pad;
    }
    lv_obj_add_flag(r.none, LV_OBJ_FLAG_HIDDEN);
    const bool has_s = d.session_pct >= 0, has_w = d.weekly_pct >= 0;
    if (full_h > 0) {
        // Full screen: every window as its own wide meter, Fable included,
        // spread down the box.
        struct { int used; int32_t reset; const char* what; } ms[3];
        int n = 0;
        if (has_s) ms[n++] = { d.session_pct, d.session_reset, "left this 5-hour" };
        if (has_w) ms[n++] = { d.weekly_pct, d.weekly_reset, "left this week" };
        if (d.fable_pct >= 0) ms[n++] = { d.fable_pct, d.weekly_reset, "Fable this week" };
        int y = top, gap = 14;
        for (int k = 0; k < n; k++) {
            const int b = draw_meter(&r.m[k], ML.inner_pad, y, iw, true, ms[k].used, ms[k].reset, ms[k].what, -1);
            if (k == 0 && n > 1) {   // every meter is this tall: share the spare height between them
                const int mh = b - top;
                gap = (full_h - top - bottom_pad - n * mh) / n;
                if (gap < 14) gap = 14;
                if (gap > 48) gap = 48;
                y = top + gap / 2;
                draw_meter(&r.m[k], ML.inner_pad, y, iw, true, ms[k].used, ms[k].reset, ms[k].what, -1);
                y += mh + gap;
            } else {
                y = b + gap;
            }
        }
        return full_h;
    }
    if (has_s && has_w) {
        const int hw = (iw - 16) / 2;
        const int b0 = draw_meter(&r.m[0], ML.inner_pad, top, hw, false, d.session_pct, d.session_reset,
                                  "5-hour", -1);
        const int b1 = draw_meter(&r.m[1], ML.inner_pad + hw + 16, top, hw, false, d.weekly_pct,
                                  d.weekly_reset, "weekly", d.fable_pct);
        return (b0 > b1 ? b0 : b1) + bottom_pad;
    } else if (has_w) {
        return draw_meter(&r.m[0], ML.inner_pad, top, iw, true, d.weekly_pct, d.weekly_reset,
                          "left this week", d.fable_pct) + bottom_pad;
    } else {
        return draw_meter(&r.m[0], ML.inner_pad, top, iw, true, d.session_pct, d.session_reset,
                          "left this 5-hour", -1) + bottom_pad;
    }
}

static void relayout(void) {
    if (!root || !have_data) return;
    lv_obj_set_style_bg_color(root, THEME_BG, 0);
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
    int need[MP_COUNT], total = 2 * ML.gap;
    for (int i = 0; i < MP_COUNT; i++) {
        lv_obj_clear_flag(rows[i].box, LV_OBJ_FLAG_HIDDEN);
        total += need[i] = draw_row(i, 0);
    }
    // Each row is as tall as its content. Under the classic header when the
    // three fit there; else full screen. Spare height is shared out evenly.
    const int y0 = header_h + ML.gap + total + ML.pad <= H ? header_h + ML.gap : ML.pad;
    const int spare = (H - ML.pad - y0 - total) / MP_COUNT;
    const int root_y = y0 == ML.pad ? 0 : header_h;
    lv_obj_set_pos(root, 0, root_y);
    lv_obj_set_size(root, W, H - root_y);
    int y = y0 - root_y;
    for (int i = 0; i < MP_COUNT; i++) {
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
    relayout();
}

void multi_view_tick(void) {
    if (!root) return;
    const bool show = enabled && have_data && lv_tick_get() - last_ms < MULTI_SHOW_MS;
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
    // -1 (all), 0 Claude, 1 Codex, 2 Gemini, round and round.
    focus = (focus + 1 + step + 2 * (MP_COUNT + 1)) % (MP_COUNT + 1) - 1;
    relayout();
    multi_view_tick();
}

bool multi_view_tap(int x, int y) {
    (void)x;
    if (!root || !shown) return false;
    if (focus >= 0) {
        focus = -1;                   // back to all three
    } else {
        const int ry = y - lv_obj_get_y(root);
        for (int i = 0; i < MP_COUNT; i++) {
            const int by = lv_obj_get_y(rows[i].box);
            if (ry >= by && ry < by + lv_obj_get_height(rows[i].box)) focus = i;
        }
        if (focus < 0) return false;  // the header: the director has it
    }
    relayout();
    return true;
}