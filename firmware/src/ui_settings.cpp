#include "ui_settings.h"
#include <Arduino.h>
#include <lvgl.h>
#include "ble.h"
#include "clawd_prefs.h"
#include "idle.h"
#include "theme.h"
#include "hal/board_caps.h"

LV_FONT_DECLARE(font_styrene_28);
LV_FONT_DECLARE(font_styrene_20);
LV_FONT_DECLARE(font_styrene_16);

static lv_obj_t* root;
static lv_obj_t* title_l;
static lv_obj_t* chime_l;
static lv_obj_t* chime_hint;
static lv_obj_t* chime_b;
static lv_obj_t* chime_bl;
static lv_obj_t* done_b;
static lv_obj_t* done_l;
static int       W, H;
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

void ui_settings_init(void) {
    const BoardCaps& caps = board_caps();
    W = caps.width;
    H = caps.height;
    root = plain(lv_layer_top());
    lv_obj_set_size(root, W, H);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);

    title_l = text(root, &font_styrene_28, W, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_pos(title_l, 0, H * 10 / 100);
    lv_label_set_text(title_l, "Settings");

    // The chime row: name and hint on the left, an On / Off pill on the right.
    chime_l = text(root, &font_styrene_28, W * 50 / 100, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_pos(chime_l, W * 10 / 100, H * 32 / 100);
    lv_label_set_text(chime_l, "Chime");
    chime_hint = text(root, &font_styrene_16, W * 50 / 100, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_pos(chime_hint, W * 10 / 100, H * 41 / 100);
    lv_label_set_long_mode(chime_hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(chime_hint, "Dings when Claude needs you");
    chime_b = plain(root);
    lv_obj_set_pos(chime_b, W * 62 / 100, H * 32 / 100);
    lv_obj_set_size(chime_b, W * 28 / 100, H * 14 / 100);
    lv_obj_set_style_radius(chime_b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(chime_b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(chime_b, 2, 0);
    chime_bl = text(chime_b, &font_styrene_28, W * 28 / 100, LV_TEXT_ALIGN_CENTER);
    lv_obj_center(chime_bl);

    done_b = plain(root);
    lv_obj_set_pos(done_b, W * 25 / 100, H * 72 / 100);
    lv_obj_set_size(done_b, W * 50 / 100, H * 16 / 100);
    lv_obj_set_style_radius(done_b, 18, 0);
    lv_obj_set_style_bg_opa(done_b, LV_OPA_COVER, 0);
    done_l = text(done_b, &font_styrene_28, W * 50 / 100, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(done_l, "Done");
    lv_obj_center(done_l);
}

// Paint in the current palette (it can change while closed).
static void paint(void) {
    const bool on = device_chime_get();
    lv_obj_set_style_bg_color(root, THEME_BG, 0);
    lv_obj_set_style_text_color(title_l, THEME_TEXT, 0);
    lv_obj_set_style_text_color(chime_l, THEME_TEXT, 0);
    lv_obj_set_style_text_color(chime_hint, THEME_DIM, 0);
    lv_label_set_text(chime_bl, on ? "On" : "Off");
    lv_obj_set_style_bg_color(chime_b, on ? THEME_GREEN : THEME_BG, 0);
    lv_obj_set_style_border_color(chime_b, on ? THEME_GREEN : THEME_DIM, 0);
    lv_obj_set_style_text_color(chime_bl, on ? THEME_BG : THEME_DIM, 0);
    lv_obj_set_style_bg_color(done_b, THEME_ACCENT, 0);
    lv_obj_set_style_text_color(done_l, THEME_BG, 0);
}

void ui_settings_open(void) {
    if (!root) return;
    open_ = true;
    paint();
    lv_obj_move_foreground(root);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN);
    idle_note_activity();
    Serial.println("settings: open");
}

void ui_settings_close(void) {
    if (!open_) return;
    open_ = false;
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    Serial.println("settings: closed");
}

static bool inside(lv_obj_t* o, int x, int y) {
    lv_area_t r;
    lv_obj_get_coords(o, &r);
    const int slack = 12;
    return x >= r.x1 - slack && x <= r.x2 + slack && y >= r.y1 - slack && y <= r.y2 + slack;
}

bool ui_settings_touch(int x, int y, bool tap) {
    if (!open_) return false;
    if (!tap) return true;   // a swipe changes nothing here or underneath
    if (inside(chime_b, x, y)) ui_settings_toggle_chime();
    else if (inside(done_b, x, y)) ui_settings_close();
    return true;
}

void ui_settings_toggle_chime(void) {
    const bool on = !device_chime_get();
    device_chime_set_local(on);
    char buf[32];
    snprintf(buf, sizeof buf, "{\"set\":{\"ch\":%d}}", on ? 1 : 0);
    ble_send_text(buf);
    if (open_) paint();
}

bool ui_settings_is_open(void) { return open_; }
