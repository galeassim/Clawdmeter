// swipe_classify: taps vs swipes.
//   pio test -d firmware -e native -f test_swipe
#include <unity.h>
#include "swipe.h"

void setUp(void) {}
void tearDown(void) {}

static void test_small_moves_are_taps(void) {
    TEST_ASSERT_EQUAL_INT(SWIPE_NONE, swipe_classify(0, 0, 48));
    TEST_ASSERT_EQUAL_INT(SWIPE_NONE, swipe_classify(30, -40, 48));
}

static void test_directions(void) {
    TEST_ASSERT_EQUAL_INT(SWIPE_LEFT, swipe_classify(-120, 20, 48));
    TEST_ASSERT_EQUAL_INT(SWIPE_RIGHT, swipe_classify(90, -60, 48));
    TEST_ASSERT_EQUAL_INT(SWIPE_UP, swipe_classify(10, -80, 48));
    TEST_ASSERT_EQUAL_INT(SWIPE_DOWN, swipe_classify(-30, 200, 48));
}

static void test_names(void) {
    TEST_ASSERT_EQUAL_STRING("down", swipe_name(SWIPE_DOWN));
    TEST_ASSERT_EQUAL_STRING("tap", swipe_name(SWIPE_NONE));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_small_moves_are_taps);
    RUN_TEST(test_directions);
    RUN_TEST(test_names);
    return UNITY_END();
}
