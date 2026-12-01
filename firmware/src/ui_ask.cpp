#include "ui_ask.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <lvgl.h>
#include <string.h>
#include "ble.h"
#include "idle.h"
#include "theme.h"
#include "ui_focus.h"
#include "hal/board_caps.h"
#include "hal/sound_hal.h"

LV_FONT_DECLARE(font_styrene_28);
LV_FONT_DECLARE(font_styrene_20);
LV_FONT_DECLARE(font_styrene_16);

static lv_obj_t* root;
static lv_obj_t* tool_l;
static lv_obj_t* msg_l;
static lv_obj_t* proj_l;
static lv_obj_t* deny_b;
static lv_obj_t* allow_b;
static int       W, H;
static bool      open_;
static uint32_t  open_id;
static uint32_t  answered_id;   // a late re-send of this one is ignored
static bool      test_mode;

static lv_obj_t* plain(lv_obj_t* parent) {
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t* text(lv_obj_t* parent, const lv_font_t* f, int w) {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, w);
    lv_label_set_text(l, "");
    return l;
}

static lv_obj_t* button(const char* label, int x) {
    lv_obj_t* b = plain(root);
    lv_obj_set_pos(b, x, H * 70 / 100);
    lv_obj_set_size(b, W * 40 / 100, H * 20 / 100);
    lv_obj_set_style_radius(b, 18, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_t* l = text(b, &font_styrene_28, W * 40 / 100);
    lv_label_set_text(l, label);
    lv_obj_center(l);
    return b;
}

void ui_ask_init(void) {
    const BoardCaps& caps = board_caps();
    W = caps.width;
    H = caps.height;
    // On the top layer, above the alerts and the face: someone is waiting.
    root = plain(lv_layer_top());
    lv_obj_set_size(root, W, H);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t* title = text(root, &font_styrene_20, W);
    lv_obj_set_pos(title, 0, H * 7 / 100);
    lv_label_set_text(title, "Claude wants to use");
    lv_obj_set_style_text_color(title, THEME_DIM, 0);
    tool_l = text(root, &font_styrene_28, W);
    lv_obj_set_pos(tool_l, 0, H * 14 / 100);
    msg_l = text(root, &font_styrene_20, W * 84 / 100);
    lv_obj_set_pos(msg_l, W * 8 / 100, H * 27 / 100);
    lv_label_set_long_mode(msg_l, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(msg_l, H * 28 / 100);   // about four lines; the rest is clipped
    proj_l = text(root, &font_styrene_16, W);
    lv_obj_set_pos(proj_l, 0, H * 59 / 100);
    deny_b = button("Deny", W * 7 / 100);
    allow_b = button("Allow", W * 53 / 100);
}

static void hide(void) {
    open_ = false;
    if (root) lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

static void show(uint32_t id, const char* tool, const char* msg, const char* proj, bool chime) {
    const bool fresh = !open_ || id != open_id;
    open_ = true;
    open_id = id;
    lv_obj_set_style_bg_color(root, THEME_BG, 0);
    lv_label_set_text(tool_l, tool);
    lv_obj_set_style_text_color(tool_l, THEME_ACCENT, 0);
    lv_label_set_text(msg_l, msg);
    lv_obj_set_style_text_color(msg_l, THEME_TEXT, 0);
    lv_label_set_text(proj_l, proj);
    lv_obj_set_style_text_color(proj_l, THEME_DIM, 0);
    lv_obj_set_style_bg_color(deny_b, THEME_RED, 0);
    lv_obj_set_style_bg_color(allow_b, THEME_GREEN, 0);
    lv_obj_move_foreground(root);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN);
    if (fresh) {
        idle_note_activity();                    // wake the panel
        if (chime && !ui_focus_quiet()) sound_hal_chime();
        Serial.printf("ask: %lu shown\n", (unsigned long)id);
    }
}

bool ui_ask_is(const char* json) {
    return json && strncmp(json, "{\"ask\":", 7) == 0;
}

void ui_ask_handle(const char* json) {
    if (!root) return;
    JsonDocument doc;
    if (deserializeJson(doc, json)) {
        Serial.println("ask parse error");
        return;
    }
    JsonVariant a = doc["ask"];
    if (!a.is<JsonObject>()) {
        if (open_) Serial.println("ask: cleared");
        hide();
        return;
    }
    const uint32_t id = a["id"] | 0u;
    if (id == answered_id && !open_) return;   // answered here; the app hasn't caught up
    test_mode = false;
    show(id, a["t"] | "", a["m"] | "", a["p"] | "", a["c"] | true);
}

static bool inside(lv_obj_t* o, int x, int y) {
    lv_area_t r;
    lv_obj_get_coords(o, &r);
    const int slack = 12;
    return x >= r.x1 - slack && x <= r.x2 + slack && y >= r.y1 - slack && y <= r.y2 + slack;
}

bool ui_ask_touch(int x, int y, bool tap) {
    if (!open_) return false;
    if (!tap) return true;   // a swipe answers nothing and moves nothing underneath
    const bool allow = inside(allow_b, x, y);
    if (!allow && !inside(deny_b, x, y)) return true;   // covered: the tap goes nowhere else
    char buf[48];
    snprintf(buf, sizeof buf, "{\"ans\":%lu,\"ok\":%s}", (unsigned long)open_id, allow ? "true" : "false");
    if (!test_mode) ble_send_text(buf);
    Serial.printf("ask: %lu %s\n", (unsigned long)open_id, allow ? "allowed" : "denied");
    answered_id = open_id;
    hide();
    return true;
}

bool ui_ask_open(void) { return open_; }

void ui_ask_test(void) {
    test_mode = true;
    show(1, "Bash", "git push origin main", "Clawdmeter", true);
}
