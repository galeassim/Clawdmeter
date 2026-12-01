#include "ui_focus.h"
#include <Arduino.h>
#include <lvgl.h>
#include <math.h>
#include "focus.h"
#include "layout.h"
#include "theme.h"
#include "hal/board_caps.h"
#include "hal/imu_hal.h"
#include "hal/sound_hal.h"
#include "device_settings.h"

LV_FONT_DECLARE(font_tiempos_56);
LV_FONT_DECLARE(font_styrene_28);
LV_FONT_DECLARE(font_styrene_20);

// Face down: gravity along the panel's normal, on this side (calibrated with
// the `imu` serial command).
#define FACE_DOWN_SIGN   (1.0f)    // face up reads z = -1 g
#define FACE_DOWN_G      0.8f
#define TICK_MS          250
#define STOP_ARM_MS      3000
#define SECOND_CHIME_MS  700

static Focus     f;
static lv_obj_t* root;
static lv_obj_t* phase_l;
static lv_obj_t* time_l;
static lv_obj_t* track;
static lv_obj_t* fill;
static lv_obj_t* hint_l;
static int       W, H, top;
static uint32_t  last_tick, stop_armed_until, chime_at;
static uint32_t  block_ms;   // length of the running focus or break

static lv_obj_t* plain(lv_obj_t* parent) {
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t* text(lv_obj_t* parent, const lv_font_t* fnt) {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, fnt, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, W);
    lv_label_set_text(l, "");
    return l;
}

static bool face_down(void) {
    float x, y, z;
    return imu_hal_accel(&x, &y, &z) && z * FACE_DOWN_SIGN > FACE_DOWN_G;
}

void ui_focus_init(void) {
    const BoardCaps& caps = board_caps();
    W = caps.width;
    H = caps.height;
    const Layout L = layout_compute(LayoutShape{ (int16_t)W, (int16_t)H, caps.round_panel });
    top = L.logo_y + (L.small_icons ? LAYOUT_LOGO_SLOT_SMALL : LAYOUT_LOGO_SLOT);
    // Created after the all-providers view, so it sits above it; the face
    // and alerts are on lv_layer_top, above this.
    root = plain(lv_screen_active());
    lv_obj_set_pos(root, 0, top);
    lv_obj_set_size(root, W, H - top);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    const int y0 = (H - top) * 18 / 100;
    phase_l = text(root, &font_styrene_28);
    lv_obj_set_pos(phase_l, 0, y0);
    time_l = text(root, &font_tiempos_56);
    lv_obj_set_pos(time_l, 0, y0 + 48);
    track = plain(root);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(track, 6, 0);
    lv_obj_set_size(track, W * 7 / 10, 12);
    lv_obj_set_pos(track, W * 15 / 100, y0 + 140);
    fill = plain(track);
    lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(fill, 6, 0);
    lv_obj_set_height(fill, 12);
    hint_l = text(root, &font_styrene_20);
    lv_obj_set_pos(hint_l, 0, y0 + 180);
}

static void draw(uint32_t now) {
    if (f.phase == FP_IDLE) {
        lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    const bool focusing = f.phase == FP_FOCUS;
    const lv_color_t c = focusing ? THEME_ACCENT : THEME_GREEN;
    lv_obj_set_style_bg_color(root, THEME_BG, 0);
    lv_obj_set_style_bg_color(track, THEME_BAR_BG, 0);
    lv_obj_set_style_bg_color(fill, c, 0);
    lv_label_set_text(phase_l, focusing ? "Focus" : "Break");
    lv_obj_set_style_text_color(phase_l, c, 0);
    const uint32_t left = focus_left_ms(&f, now);
    char buf[16];
    focus_fmt(left, buf, sizeof buf);
    lv_label_set_text(time_l, buf);
    lv_obj_set_style_text_color(time_l, THEME_TEXT, 0);
    const int tw = W * 7 / 10;
    const uint32_t done = block_ms > left ? block_ms - left : 0;
    lv_obj_set_width(fill, block_ms ? (int)((uint64_t)tw * done / block_ms) : 0);
    const bool armed = (int32_t)(stop_armed_until - now) > 0;
    lv_label_set_text(hint_l, armed ? "Tap again to stop"
                              : focusing ? "Tap twice to stop" : "Flip face down to focus again");
    lv_obj_set_style_text_color(hint_l, armed ? THEME_AMBER : THEME_DIM, 0);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN);
}

void ui_focus_tick(void) {
    if (!root) return;
    const uint32_t now = millis();
    if (chime_at && (int32_t)(now - chime_at) >= 0) {
        chime_at = 0;
        if (devset_may_chime()) sound_hal_chime();
    }
    if (now - last_tick < TICK_MS) return;
    last_tick = now;
    switch (focus_step(&f, now, face_down())) {
    case FE_STARTED:
        block_ms = f.focus_ms ? f.focus_ms : FOCUS_MS;
        stop_armed_until = 0;
        if (devset_may_chime()) sound_hal_chime();
        Serial.printf("focus: started, %lu min\n", (unsigned long)(block_ms / 60000));
        break;
    case FE_FOCUS_DONE:
        block_ms = FOCUS_BREAK_MS;
        if (devset_may_chime()) sound_hal_chime();
        chime_at = now + SECOND_CHIME_MS;
        Serial.println("focus: done, break");
        break;
    case FE_BREAK_DONE:
        if (devset_may_chime()) sound_hal_chime();
        Serial.println("focus: break over");
        break;
    default:
        break;
    }
    draw(now);
}

bool ui_focus_tap(int x, int y) {
    (void)x;
    (void)y;
    if (!root || f.phase == FP_IDLE) return false;
    const uint32_t now = millis();
    if ((int32_t)(stop_armed_until - now) > 0) ui_focus_stop();
    else stop_armed_until = now + STOP_ARM_MS;
    draw(now);
    return true;
}

bool ui_focus_quiet(void) { return f.phase == FP_FOCUS; }

void ui_focus_set_minutes(int minutes) { f.focus_ms = (uint32_t)minutes * 60000u; }

void ui_focus_stop(void) {
    focus_stop(&f);
    stop_armed_until = 0;
    chime_at = 0;
    Serial.println("focus: stopped");
    if (root) draw(millis());
}

void ui_focus_test(uint32_t focus_s) {
    const uint32_t now = millis();
    f.phase = FP_FOCUS;
    f.ends_ms = now + focus_s * 1000u;
    block_ms = focus_s * 1000u;
    stop_armed_until = 0;
    sound_hal_chime();
    Serial.printf("focus: test, %lu s\n", (unsigned long)focus_s);
    if (root) draw(now);
}

void ui_focus_print_imu(void) {
    float x, y, z;
    if (!imu_hal_accel(&x, &y, &z)) {
        Serial.println("imu: no reading");
        return;
    }
    Serial.printf("imu: x=%.2f y=%.2f z=%.2f face_down=%d focus=%d\n", x, y, z,
                  face_down() ? 1 : 0, (int)f.phase);
}
