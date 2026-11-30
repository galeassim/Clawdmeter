// focus_step: flip-to-focus timing.
//   pio test -d firmware -e native -f test_focus
#include <unity.h>
#include "focus.h"

void setUp(void) {}
void tearDown(void) {}

static void test_flip_starts_after_hold(void) {
    Focus f = {};
    TEST_ASSERT_EQUAL_INT(FE_NONE, focus_step(&f, 1000, true));
    TEST_ASSERT_EQUAL_INT(FE_NONE, focus_step(&f, 2500, true));
    TEST_ASSERT_EQUAL_INT(FE_STARTED, focus_step(&f, 3000, true));
    TEST_ASSERT_EQUAL_INT(FP_FOCUS, f.phase);
    TEST_ASSERT_EQUAL_UINT32(FOCUS_MS, focus_left_ms(&f, 3000));
}

static void test_brief_flip_does_nothing(void) {
    Focus f = {};
    focus_step(&f, 1000, true);
    focus_step(&f, 2000, false);
    TEST_ASSERT_EQUAL_INT(FE_NONE, focus_step(&f, 2500, true));
    TEST_ASSERT_EQUAL_INT(FE_NONE, focus_step(&f, 4000, true));
    TEST_ASSERT_EQUAL_INT(FE_STARTED, focus_step(&f, 4500, true));
}

static void test_focus_then_break_then_idle(void) {
    Focus f = {};
    focus_step(&f, 1000, true);
    focus_step(&f, 3000, true);
    focus_step(&f, 4000, false);
    TEST_ASSERT_EQUAL_INT(FE_FOCUS_DONE, focus_step(&f, 3000 + FOCUS_MS, false));
    TEST_ASSERT_EQUAL_INT(FP_BREAK, f.phase);
    TEST_ASSERT_EQUAL_INT(FE_BREAK_DONE, focus_step(&f, 3000 + FOCUS_MS + FOCUS_BREAK_MS, false));
    TEST_ASSERT_EQUAL_INT(FP_IDLE, f.phase);
    TEST_ASSERT_EQUAL_UINT32(0, focus_left_ms(&f, 3000 + FOCUS_MS + FOCUS_BREAK_MS));
}

static void test_staying_face_down_does_not_restart(void) {
    Focus f = {};
    focus_step(&f, 1000, true);
    focus_step(&f, 3000, true);
    focus_step(&f, 3000 + FOCUS_MS, true);
    focus_step(&f, 3000 + FOCUS_MS + FOCUS_BREAK_MS, true);
    TEST_ASSERT_EQUAL_INT(FE_NONE, focus_step(&f, 3000 + FOCUS_MS + FOCUS_BREAK_MS + 5000, true));
    TEST_ASSERT_EQUAL_INT(FP_IDLE, f.phase);
    // Up, then down again: a new start.
    uint32_t t = 3000 + FOCUS_MS + FOCUS_BREAK_MS + 6000;
    focus_step(&f, t, false);
    focus_step(&f, t + 100, true);
    TEST_ASSERT_EQUAL_INT(FE_STARTED, focus_step(&f, t + 2100, true));
}

static void test_flip_during_break_starts_focus(void) {
    Focus f = {};
    focus_step(&f, 1000, true);
    focus_step(&f, 3000, true);
    focus_step(&f, 4000, false);
    const uint32_t t = 3000 + FOCUS_MS;
    focus_step(&f, t, false);
    focus_step(&f, t + 1000, true);
    TEST_ASSERT_EQUAL_INT(FE_STARTED, focus_step(&f, t + 3000, true));
    focus_stop(&f);
    TEST_ASSERT_EQUAL_INT(FP_IDLE, f.phase);
}

static void test_fmt(void) {
    char b[12];
    focus_fmt(FOCUS_MS, b, sizeof b);   TEST_ASSERT_EQUAL_STRING("25:00", b);
    focus_fmt(61001, b, sizeof b);      TEST_ASSERT_EQUAL_STRING("1:02", b);
    focus_fmt(0, b, sizeof b);          TEST_ASSERT_EQUAL_STRING("0:00", b);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_flip_starts_after_hold);
    RUN_TEST(test_brief_flip_does_nothing);
    RUN_TEST(test_focus_then_break_then_idle);
    RUN_TEST(test_staying_face_down_does_not_restart);
    RUN_TEST(test_flip_during_break_starts_focus);
    RUN_TEST(test_fmt);
    return UNITY_END();
}
