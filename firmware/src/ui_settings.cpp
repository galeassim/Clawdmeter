#include "ui_settings.h"
#include <Arduino.h>
#include <lvgl.h>
#include "ble.h"
#include "clawd_prefs.h"
#include "device_settings.h"
#include "idle.h"
#include "theme.h"
#include "hal/board_caps.h"

LV_FONT_DECLARE(font_styrene_28);
LV_FONT_DECLARE(font_styrene_24);
LV_FONT_DECLARE(font_styrene_20);
LV_FONT_DECLARE(font_styrene_16);

// Items, by page. A row is one of: a switch (On / Off pill), a stepper
// (- value +), or a provider box (Up, Shown / Hidden pill).
enum Item {
    I_CHIME, I_QUIET, I_QFROM, I_QTO,
    I_DIM, I_LOW, I_FOCUS,
    I_BOX0, I_BOX1, I_BOX2,
    I_A_PERM, I_A_QUESTION, I_A_IDLE, I_A_ELICIT,
    I_STUCK, I_STUCK_MIN,
    I_NONE,
};
enum Kind { K_SWITCH, K_STEP, K_BOX };

#define ROWS 4
#define PAGES 5
static const char* const PAGE_NAMES[PAGES] = { "Sound", "Screen", "Boxes", "Alerts", "Agents" };
static const Item PAGE_ITEMS[PAGES][ROWS] = {
    { I_CHIME, I_QUIET, I_QFROM, I_QTO },
    { I_DIM, I_LOW, I_FOCUS, I_NONE },
    { I_BOX0, I_BOX1, I_BOX2, I_NONE },
    { I_A_PERM, I_A_QUESTION, I_A_IDLE, I_A_ELICIT },
    { I_STUCK, I_STUCK_MIN, I_NONE, I_NONE },
};
static const char* const PROVIDERS[3] = { "Claude", "Codex", "Gemini" };
static const uint8_t DIM_STEPS[] = { 0, 2, 5, 10, 15, 30, 60 };
static const uint8_t LOW_STEPS[] = { 0, 5, 10, 15, 20, 25, 30 };
static const uint8_t STUCK_STEPS[] = { 10, 15, 20, 30, 45, 60 };

struct Button { lv_obj_t* box; lv_obj_t* lbl; };
struct RowW {
    lv_obj_t* name;
    Button    minus;    // "-", or "Up" for a box
    lv_obj_t* value;    // a stepper's value
    Button    plus;     // "+"
    Button    pill;     // a switch's On / Off, a box's Shown / Hidden
};

static lv_obj_t* root;
static lv_obj_t* title_l;
static lv_obj_t* page_l;
static RowW      rows[ROWS];
static Button    prev_b, done_b, next_b;
static int       W, H;
static int       page;
static bool      open_;

static lv_obj_t* plain(lv_obj_t* parent) {
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t* text(lv_obj_t* parent, const lv_font_t* f, int w, lv_text_align_t align) {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_obj_set_width(l, w);
    lv_label_set_text(l, "");
    return l;
}

static Button button(int x, int y, int w, int h, const lv_font_t* f) {
    Button b;
    b.box = plain(root);
    lv_obj_set_pos(b.box, x, y);
    lv_obj_set_size(b.box, w, h);
    lv_obj_set_style_radius(b.box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(b.box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b.box, 2, 0);
    b.lbl = text(b.box, f, w, LV_TEXT_ALIGN_CENTER);
    lv_obj_center(b.lbl);
    return b;
}

static int px(int pct) { return W * pct / 100; }
static int py(int pct) { return H * pct / 100; }

void ui_settings_init(void) {
    const BoardCaps& caps = board_caps();
    W = caps.width;
    H = caps.height;
}

// The widgets exist only while the screen is open: without PSRAM, LVGL's
// heap can't also hold them next to the dashboard while it draws.
static void build(void) {
    root = plain(lv_layer_top());
    lv_obj_set_size(root, W, H);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);

    title_l = text(root, &font_styrene_28, W, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_pos(title_l, 0, py(5));
    page_l = text(root, &font_styrene_16, W, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_pos(page_l, 0, py(12));

    const int row_h = py(11);
    for (int i = 0; i < ROWS; i++) {
        const int y = py(19 + 15 * i);
        RowW& r = rows[i];
        r.name = text(root, &font_styrene_24, px(40), LV_TEXT_ALIGN_LEFT);
        lv_label_set_long_mode(r.name, LV_LABEL_LONG_DOT);
        lv_obj_set_pos(r.name, px(6), y + (row_h - font_styrene_24.line_height) / 2);
        r.minus = button(px(48), y, px(14), row_h, &font_styrene_24);
        r.value = text(root, &font_styrene_20, px(18), LV_TEXT_ALIGN_CENTER);
        lv_obj_set_pos(r.value, px(62), y + (row_h - font_styrene_20.line_height) / 2);
        r.plus = button(px(80), y, px(14), row_h, &font_styrene_24);
        r.pill = button(px(64), y, px(30), row_h, &font_styrene_20);
        lv_label_set_text(r.minus.lbl, "-");
        lv_label_set_text(r.plus.lbl, "+");
    }
    const int nav_y = py(81), nav_h = py(13);
    prev_b = button(px(6), nav_y, px(20), nav_h, &font_styrene_28);
    done_b = button(px(30), nav_y, px(40), nav_h, &font_styrene_28);
    next_b = button(px(74), nav_y, px(20), nav_h, &font_styrene_28);
    lv_label_set_text(prev_b.lbl, "<");
    lv_label_set_text(done_b.lbl, "Done");
    lv_label_set_text(next_b.lbl, ">");
}

static Kind kind(Item it) {
    if (it == I_QFROM || it == I_QTO || it == I_DIM || it == I_LOW || it == I_FOCUS || it == I_STUCK_MIN) return K_STEP;
    if (it >= I_BOX0 && it <= I_BOX2) return K_BOX;
    return K_SWITCH;
}

static uint8_t alert_bit(Item it) {
    return it == I_A_PERM ? DEVSET_ALERT_PERMISSION : it == I_A_QUESTION ? DEVSET_ALERT_QUESTION
         : it == I_A_IDLE ? DEVSET_ALERT_IDLE : DEVSET_ALERT_ELICITATION;
}

static const char* name(Item it) {
    switch (it) {
    case I_CHIME: return "Chime";
    case I_QUIET: return "Quiet hours";
    case I_QFROM: return "From";
    case I_QTO: return "Until";
    case I_DIM: return "Dim when idle";
    case I_LOW: return "Low warning";
    case I_FOCUS: return "Focus length";
    case I_BOX0: case I_BOX1: case I_BOX2: return PROVIDERS[devset().order[it - I_BOX0]];
    case I_A_PERM: return "Permission";
    case I_A_QUESTION: return "Question";
    case I_A_IDLE: return "Idle prompt";
    case I_A_ELICIT: return "MCP input";
    case I_STUCK: return "Stuck nudge";
    case I_STUCK_MIN: return "Stuck after";
    default: return "";
    }
}

static bool switch_on(Item it) {
    const DevSettings& s = devset();
    if (it == I_CHIME) return device_chime_get();
    if (it == I_QUIET) return s.quiet_on;
    if (it == I_STUCK) return s.stuck_on;
    if (it >= I_BOX0 && it <= I_BOX2) return !(s.hidden & (1 << s.order[it - I_BOX0]));
    return s.alerts & alert_bit(it);
}

static void step_text(Item it, char* buf, size_t cap) {
    const DevSettings& s = devset();
    switch (it) {
    case I_QFROM: case I_QTO: {
        const int h = it == I_QFROM ? s.quiet_from : s.quiet_to;
        snprintf(buf, cap, "%d:%02d", h / 2, h % 2 * 30);
        break;
    }
    case I_DIM: if (s.dim_min) snprintf(buf, cap, "%d min", s.dim_min); else snprintf(buf, cap, "Never"); break;
    case I_LOW: if (s.low_pct) snprintf(buf, cap, "%d%%", s.low_pct); else snprintf(buf, cap, "Off"); break;
    case I_FOCUS: snprintf(buf, cap, "%d min", s.focus_min); break;
    case I_STUCK_MIN: snprintf(buf, cap, "%d min", s.stuck_min); break;
    default: buf[0] = 0;
    }
}

// solid: a pill, filled green when on. Otherwise an outline button, dim when
// it does nothing.
static void paint_button(const Button& b, bool on, bool solid) {
    lv_obj_set_style_bg_color(b.box, solid && on ? THEME_GREEN : THEME_BG, 0);
    lv_obj_set_style_border_color(b.box, solid && on ? THEME_GREEN : THEME_DIM, 0);
    lv_obj_set_style_text_color(b.lbl, solid && on ? THEME_BG : on ? THEME_TEXT : THEME_DIM, 0);
}

static void show(lv_obj_t* o, bool on) {
    if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void set_button_x(Button& b, int x, int w) {
    lv_obj_set_x(b.box, x);
    lv_obj_set_width(b.box, w);
    lv_obj_set_width(b.lbl, w);
    lv_obj_center(b.lbl);
}

// Paint the page in the current palette and values.
static void paint(void) {
    if (!root) return;
    lv_obj_set_style_bg_color(root, THEME_BG, 0);
    lv_label_set_text(title_l, PAGE_NAMES[page]);
    lv_obj_set_style_text_color(title_l, THEME_TEXT, 0);
    char buf[48];
    snprintf(buf, sizeof buf, "Settings  %d of %d", page + 1, PAGES);
    lv_label_set_text(page_l, buf);
    lv_obj_set_style_text_color(page_l, THEME_DIM, 0);
    const bool quiet_on = devset().quiet_on;
    const bool stuck_on = devset().stuck_on;
    for (int i = 0; i < ROWS; i++) {
        RowW& r = rows[i];
        const Item it = PAGE_ITEMS[page][i];
        const Kind k = kind(it);
        show(r.name, it != I_NONE);
        show(r.minus.box, it != I_NONE && k != K_SWITCH);
        show(r.value, it != I_NONE && k == K_STEP);
        show(r.plus.box, it != I_NONE && k == K_STEP);
        show(r.pill.box, it != I_NONE && k != K_STEP);
        if (it == I_NONE) continue;
        lv_label_set_text(r.name, name(it));
        const bool greyed = ((it == I_QFROM || it == I_QTO) && !quiet_on) || (it == I_STUCK_MIN && !stuck_on);
        lv_obj_set_style_text_color(r.name, greyed ? THEME_DIM : THEME_TEXT, 0);
        if (k == K_STEP) {
            step_text(it, buf, sizeof buf);
            lv_label_set_text(r.value, buf);
            lv_obj_set_style_text_color(r.value, greyed ? THEME_DIM : THEME_TEXT, 0);
            set_button_x(r.minus, px(48), px(14));
            lv_label_set_text(r.minus.lbl, "-");
            paint_button(r.minus, !greyed, false);
            paint_button(r.plus, !greyed, false);
        } else {
            const bool on = switch_on(it);
            if (k == K_BOX) {
                lv_label_set_text(r.pill.lbl, on ? "Shown" : "Hidden");
                set_button_x(r.minus, px(44), px(17));
                lv_label_set_text(r.minus.lbl, "Up");
                paint_button(r.minus, it != I_BOX0, false);
            } else {
                lv_label_set_text(r.pill.lbl, on ? "On" : "Off");
            }
            paint_button(r.pill, on, true);
        }
    }
    paint_button(prev_b, true, false);
    paint_button(next_b, true, false);
    lv_obj_set_style_bg_color(done_b.box, THEME_ACCENT, 0);
    lv_obj_set_style_border_color(done_b.box, THEME_ACCENT, 0);
    lv_obj_set_style_text_color(done_b.lbl, THEME_BG, 0);
}

void ui_settings_open(void) {
    if (!root) build();
    open_ = true;
    page = 0;
    paint();
    lv_obj_move_foreground(root);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN);
    idle_note_activity();
    Serial.println("settings: open");
}

void ui_settings_close(void) {
    if (!open_) return;
    open_ = false;
    lv_obj_delete(root);
    root = nullptr;
    Serial.println("settings: closed");
}

static void turn_page(int step) {
    page = (page + step + PAGES) % PAGES;
    paint();
}

static bool inside(lv_obj_t* o, int x, int y) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false;
    lv_area_t r;
    lv_obj_get_coords(o, &r);
    const int slack = 6;
    return x >= r.x1 - slack && x <= r.x2 + slack && y >= r.y1 - slack && y <= r.y2 + slack;
}

// The next value in `steps` from `cur`, in direction `dir`.
static int step_in(const uint8_t* steps, int n, int cur, int dir) {
    int i = 0;
    while (i < n - 1 && steps[i] < cur) i++;
    i += dir;
    return steps[i < 0 ? 0 : i >= n ? n - 1 : i];
}

static void send_set(const char* key, int v) {
    char buf[40];
    snprintf(buf, sizeof buf, "{\"set\":{\"%s\":%d}}", key, v);
    ble_send_text(buf);
}

void ui_settings_toggle_chime(void) {
    const bool on = !device_chime_get();
    device_chime_set_local(on);
    send_set("ch", on ? 1 : 0);
    if (open_) paint();
}

// A tap on an item's control: dir -1 the minus (or Up), +1 the plus, 0 the pill.
static void act(Item it, int dir) {
    DevSettings s = devset();
    switch (it) {
    case I_CHIME: ui_settings_toggle_chime(); return;
    case I_QUIET: s.quiet_on = !s.quiet_on; break;
    case I_QFROM: if (!s.quiet_on || !dir) return; s.quiet_from = (s.quiet_from + dir + 48) % 48; break;
    case I_QTO:   if (!s.quiet_on || !dir) return; s.quiet_to = (s.quiet_to + dir + 48) % 48; break;
    case I_DIM:   s.dim_min = step_in(DIM_STEPS, sizeof DIM_STEPS, s.dim_min, dir); break;
    case I_LOW:   s.low_pct = step_in(LOW_STEPS, sizeof LOW_STEPS, s.low_pct, dir); break;
    case I_STUCK: s.stuck_on = !s.stuck_on; break;
    case I_STUCK_MIN: if (!s.stuck_on || !dir) return; s.stuck_min = step_in(STUCK_STEPS, sizeof STUCK_STEPS, s.stuck_min, dir); break;
    case I_FOCUS: {
        const int m = s.focus_min + 5 * dir;
        s.focus_min = m < 5 ? 5 : m > 90 ? 90 : m;
        break;
    }
    case I_BOX0: case I_BOX1: case I_BOX2: {
        const int k = it - I_BOX0;
        if (dir < 0) {   // Up: swap with the box above
            if (k == 0) return;
            const uint8_t t = s.order[k - 1];
            s.order[k - 1] = s.order[k];
            s.order[k] = t;
        } else {         // Shown / Hidden; the last shown box stays
            const uint8_t bit = 1 << s.order[k];
            if (!(s.hidden & bit) && (s.hidden | bit) == 0x7) return;
            s.hidden ^= bit;
        }
        break;
    }
    case I_A_PERM: case I_A_QUESTION: case I_A_IDLE: case I_A_ELICIT: {
        const uint8_t mask = devset().alerts ^ alert_bit(it);
        devset_alerts_set_local(mask);
        send_set("ao", mask);
        paint();
        return;
    }
    default: return;
    }
    devset_change(s);
    paint();
}

bool ui_settings_touch(int x, int y, bool tap) {
    if (!open_) return false;
    if (!tap) return true;   // a swipe changes nothing here or underneath
    if (inside(prev_b.box, x, y)) { turn_page(-1); return true; }
    if (inside(next_b.box, x, y)) { turn_page(1); return true; }
    if (inside(done_b.box, x, y)) { ui_settings_close(); return true; }
    for (int i = 0; i < ROWS; i++) {
        const Item it = PAGE_ITEMS[page][i];
        if (it == I_NONE) continue;
        RowW& r = rows[i];
        if (inside(r.minus.box, x, y)) act(it, -1);
        else if (inside(r.plus.box, x, y)) act(it, 1);
        else if (inside(r.pill.box, x, y)) act(it, 0);
        else continue;
        return true;
    }
    return true;
}

bool ui_settings_is_open(void) { return open_; }

void ui_settings_serial(const char* arg) {
    int n = 0;
    char what[8] = "";
    if (sscanf(arg, "page %d", &n) == 1) {
        if (!open_) ui_settings_open();
        page = ((n - 1) % PAGES + PAGES) % PAGES;
        paint();
        Serial.printf("settings: page %d %s\n", page + 1, PAGE_NAMES[page]);
    } else if (sscanf(arg, "row %d %7s", &n, what) == 2 && n >= 1 && n <= ROWS) {
        act(PAGE_ITEMS[page][n - 1], strcmp(what, "minus") == 0 || strcmp(what, "up") == 0 ? -1
                                     : strcmp(what, "plus") == 0 ? 1 : 0);
        devset_print();
    }
}
