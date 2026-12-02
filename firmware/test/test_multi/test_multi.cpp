// multi_parse and friends: the all-providers write.
//   pio test -d firmware -e native -f test_multi
#include <unity.h>
#include "multi.h"
#include "payload.h"

void setUp(void) {}
void tearDown(void) {}

static const char* LIVE =
    "{\"mp\":[{\"p\":\"cl\",\"w\":1,\"wr\":7671,\"wf\":0,\"rc\":5,\"rn\":\"Dec 10\",\"a\":4},"
    "{\"p\":\"cx\",\"w\":25,\"wr\":7586,\"rc\":3,\"rn\":\"Dec 1\",\"a\":1},"
    "{\"p\":\"gm\",\"s\":0,\"sr\":-1,\"w\":0,\"wr\":-1,\"a\":4}]}";

static void test_detects_only_multi_writes(void) {
    TEST_ASSERT_TRUE(multi_is(LIVE));
    TEST_ASSERT_FALSE(multi_is("{\"s\":10,\"w\":3,\"ok\":true}"));
    TEST_ASSERT_FALSE(multi_is(nullptr));
}

static void test_parses_the_live_write(void) {
    MultiData d = {};
    TEST_ASSERT_TRUE(multi_parse(LIVE, &d));
    TEST_ASSERT_TRUE(d.valid);
    const MultiRow& cl = d.rows[MP_CLAUDE];
    TEST_ASSERT_TRUE(cl.present);
    TEST_ASSERT_EQUAL_INT(-1, cl.session_pct);
    TEST_ASSERT_EQUAL_INT(1, cl.weekly_pct);
    TEST_ASSERT_EQUAL_INT(7671, cl.weekly_reset);
    TEST_ASSERT_EQUAL_INT(0, cl.fable_pct);
    TEST_ASSERT_EQUAL_INT(5, cl.resets_held);
    TEST_ASSERT_EQUAL_STRING("Dec 10", cl.resets_next);
    TEST_ASSERT_EQUAL_INT(4, cl.age_min);
    const MultiRow& cx = d.rows[MP_CODEX];
    TEST_ASSERT_EQUAL_INT(-1, cx.fable_pct);
    TEST_ASSERT_EQUAL_INT(3, cx.resets_held);
    const MultiRow& gm = d.rows[MP_GEMINI];
    TEST_ASSERT_EQUAL_INT(0, gm.session_pct);
    TEST_ASSERT_EQUAL_INT(-1, gm.session_reset);
    TEST_ASSERT_EQUAL_INT(-1, gm.resets_held);
    TEST_ASSERT_EQUAL_STRING("", gm.resets_next);
}

static void test_missing_provider_is_absent(void) {
    MultiData d = {};
    TEST_ASSERT_TRUE(multi_parse("{\"mp\":[{\"p\":\"cx\",\"w\":50},{\"p\":\"zz\",\"w\":1}]}", &d));
    TEST_ASSERT_FALSE(d.rows[MP_CLAUDE].present);
    TEST_ASSERT_TRUE(d.rows[MP_CODEX].present);
    TEST_ASSERT_EQUAL_INT(-1, d.rows[MP_CODEX].weekly_reset);
    TEST_ASSERT_FALSE(d.rows[MP_GEMINI].present);
}

static void test_bad_input_leaves_out_untouched(void) {
    MultiData d = {};
    d.rows[MP_CLAUDE].weekly_pct = 42;
    TEST_ASSERT_FALSE(multi_parse("{\"mp\":", &d));
    TEST_ASSERT_FALSE(multi_parse("{\"s\":1}", &d));
    TEST_ASSERT_EQUAL_INT(42, d.rows[MP_CLAUDE].weekly_pct);
}

static void test_main_parser_unchanged(void) {
    // The main payload parser still sees a normal write the same way.
    UsageData u;
    TEST_ASSERT_TRUE(payload_parse("{\"s\":10,\"ok\":true}", &u, nullptr));
    TEST_ASSERT_TRUE(u.ok);
}

static void test_left_and_countdown(void) {
    TEST_ASSERT_EQUAL_INT(99, multi_left(1));
    TEST_ASSERT_EQUAL_INT(0, multi_left(130));
    char b[16];
    multi_fmt_reset(7671, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("5d 7h", b);
    multi_fmt_reset(200, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("3h 20m", b);
    multi_fmt_reset(45, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("45m", b);
    multi_fmt_reset(0, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("now", b);
    multi_fmt_reset(-1, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("", b);
}

static void test_layout_shapes(void) {
    // Square 480: three rows, big numbers, everything on the panel.
    MultiLayout l = multi_layout(480, 480, false);
    TEST_ASSERT_TRUE(l.fits);
    TEST_ASSERT_TRUE(l.big_pct);
    TEST_ASSERT_TRUE(2 * l.pad + 3 * l.row_h + 2 * l.gap <= 480);
    TEST_ASSERT_TRUE(l.row_h >= 140);
    // Round panels and small panels keep the classic meters.
    TEST_ASSERT_FALSE(multi_layout(466, 466, true).fits);
    TEST_ASSERT_FALSE(multi_layout(240, 280, false).fits);
    TEST_ASSERT_FALSE(multi_layout(320, 240, false).fits);
    // A tall narrow-ish panel fits, with the smaller numbers.
    MultiLayout t = multi_layout(320, 340, false);
    TEST_ASSERT_TRUE(t.fits);
    TEST_ASSERT_FALSE(t.big_pct);
    TEST_ASSERT_TRUE(2 * t.pad + 3 * t.row_h + 2 * t.gap <= 340);
}

static void test_pace(void) {
    // 5d 5h left of a week: 1d 19h gone, 25% of the week.
    TEST_ASSERT_EQUAL_INT(2, multi_pace_diff(27, 7500, MULTI_WEEK_MIN));
    TEST_ASSERT_EQUAL_INT(-25, multi_pace_diff(0, 7560, MULTI_WEEK_MIN));
    TEST_ASSERT_EQUAL_INT(MULTI_PACE_UNKNOWN, multi_pace_diff(10, -1, MULTI_WEEK_MIN));
    TEST_ASSERT_EQUAL_INT(50, multi_pace_diff(50, 99999, MULTI_5H_MIN));   // reset past the window: none gone
    char b[24];
    multi_fmt_pace(2, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("On pace", b);
    multi_fmt_pace(9, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("9% over pace", b);
    multi_fmt_pace(-25, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("25% under pace", b);
    multi_fmt_pace(MULTI_PACE_UNKNOWN, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("", b);
}

static void test_forecast_fields(void) {
    MultiData d;
    TEST_ASSERT_TRUE(multi_parse(
        "{\"mp\":[{\"p\":\"cl\",\"w\":80,\"wr\":3000,\"a\":0,\"fo\":\"Week out Thu 3 PM\",\"fx\":1},"
        "{\"p\":\"cx\",\"w\":20,\"wr\":3000,\"a\":0,\"fo\":\"Lasts to reset\"}],"
        "\"hd\":\"Claude weekly runs out Thu 3 PM. Codex has room.\"}", &d));
    TEST_ASSERT_EQUAL_STRING("Week out Thu 3 PM", d.rows[MP_CLAUDE].forecast);
    TEST_ASSERT_TRUE(d.rows[MP_CLAUDE].forecast_out);
    TEST_ASSERT_EQUAL_STRING("Lasts to reset", d.rows[MP_CODEX].forecast);
    TEST_ASSERT_FALSE(d.rows[MP_CODEX].forecast_out);
    TEST_ASSERT_EQUAL_STRING("", d.rows[MP_GEMINI].forecast);
    TEST_ASSERT_EQUAL_STRING("Claude weekly runs out Thu 3 PM. Codex has room.", d.hint);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_detects_only_multi_writes);
    RUN_TEST(test_parses_the_live_write);
    RUN_TEST(test_missing_provider_is_absent);
    RUN_TEST(test_bad_input_leaves_out_untouched);
    RUN_TEST(test_main_parser_unchanged);
    RUN_TEST(test_left_and_countdown);
    RUN_TEST(test_layout_shapes);
    RUN_TEST(test_pace);
    RUN_TEST(test_forecast_fields);
    return UNITY_END();
}
