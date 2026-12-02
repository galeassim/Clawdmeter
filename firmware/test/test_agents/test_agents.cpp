// agents_parse: the agents write.
//   pio test -d firmware -e native -f test_agents
#include <unity.h>
#include <string.h>
#include "agents.h"

void setUp(void) {}
void tearDown(void) {}

static void test_parses_rows_and_flags(void) {
    AgentsData d = {};
    TEST_ASSERT_TRUE(agents_is("{\"ag\":[]}"));
    TEST_ASSERT_FALSE(agents_is("{\"mp\":[]}"));
    TEST_ASSERT_TRUE(agents_parse(
        "{\"ag\":[[\"cx\",\"w\",1,\"Audit plan\"],[\"cl\",\"r\",5,\"Event import\"],[\"cl\",\"d\",12,\"Done one\"]],\"c\":1,\"j\":1}", &d));
    TEST_ASSERT_TRUE(d.valid);
    TEST_ASSERT_EQUAL_INT(3, d.count);
    TEST_ASSERT_TRUE(d.rows[0].codex);
    TEST_ASSERT_EQUAL_INT(AG_WAITING, d.rows[0].state);
    TEST_ASSERT_EQUAL_STRING("Audit plan", d.rows[0].title);
    TEST_ASSERT_FALSE(d.rows[1].codex);
    TEST_ASSERT_EQUAL_INT(AG_WORKING, d.rows[1].state);
    TEST_ASSERT_EQUAL_INT(5, d.rows[1].minutes);
    TEST_ASSERT_EQUAL_INT(AG_DONE, d.rows[2].state);
    TEST_ASSERT_TRUE(d.chime);
    TEST_ASSERT_TRUE(d.jump);
}

static void test_empty_and_bad(void) {
    AgentsData d = {};
    TEST_ASSERT_TRUE(agents_parse("{\"ag\":[]}", &d));
    TEST_ASSERT_EQUAL_INT(0, d.count);
    TEST_ASSERT_FALSE(d.chime);
    d.count = 2;
    TEST_ASSERT_FALSE(agents_parse("{\"ag\":", &d));
    TEST_ASSERT_FALSE(agents_parse("{\"mp\":[]}", &d));
    TEST_ASSERT_EQUAL_INT(2, d.count);
}

static void test_caps_rows_and_title(void) {
    AgentsData d = {};
    TEST_ASSERT_TRUE(agents_parse("{\"ag\":[[\"cl\",\"r\",0,\"a\"],[\"cl\",\"r\",0,\"b\"],[\"cl\",\"r\",0,\"c\"],"
        "[\"cl\",\"r\",0,\"d\"],[\"cl\",\"r\",0,\"e\"],[\"cl\",\"r\",0,\"f\"],[\"cl\",\"r\",0,\"g\"],[\"cl\",\"r\",0,\"h\"],"
        "[\"cl\",\"r\",0,\"0123456789012345678901234567890123456789012345\"]]}", &d));
    TEST_ASSERT_EQUAL_INT(AGENTS_MAX, d.count);
    TEST_ASSERT_TRUE(agents_parse("{\"ag\":[[\"cl\",\"r\",0,\"0123456789012345678901234567890123456789012345\"]]}", &d));
    TEST_ASSERT_EQUAL_INT(AGENT_TITLE_LEN - 1, (int)strlen(d.rows[0].title));
}

static void test_age(void) {
    char b[16];
    agents_fmt_age(0, b, sizeof b);   TEST_ASSERT_EQUAL_STRING("now", b);
    agents_fmt_age(4, b, sizeof b);   TEST_ASSERT_EQUAL_STRING("4m", b);
    agents_fmt_age(125, b, sizeof b); TEST_ASSERT_EQUAL_STRING("2h 5m", b);
    agents_fmt_age(1620, b, sizeof b); TEST_ASSERT_EQUAL_STRING("1d 3h", b);
}

static void test_stuck(void) {
    AgentsData d;
    TEST_ASSERT_TRUE(agents_parse(
        "{\"ag\":[[\"cl\",\"r\",40,\"Quiet\",25],[\"cx\",\"r\",3,\"Loop\",255],"
        "[\"cl\",\"r\",2,\"Fresh\"],[\"cl\",\"w\",9,\"Wait\",30]]}", &d));
    TEST_ASSERT_EQUAL(25, d.rows[0].quiet);
    TEST_ASSERT_EQUAL(0, d.rows[2].quiet);
    TEST_ASSERT_EQUAL(2, agents_mark_stuck(&d, true, 20));
    TEST_ASSERT_EQUAL(AG_STUCK_QUIET, d.rows[0].stuck);
    TEST_ASSERT_EQUAL(AG_STUCK_LOOP, d.rows[1].stuck);
    TEST_ASSERT_EQUAL(AG_NOT_STUCK, d.rows[2].stuck);
    TEST_ASSERT_EQUAL(AG_NOT_STUCK, d.rows[3].stuck);   // waiting is not stuck
    TEST_ASSERT_EQUAL(1, agents_mark_stuck(&d, true, 30));
    TEST_ASSERT_EQUAL(0, agents_mark_stuck(&d, false, 20));
    agents_mark_stuck(&d, true, 20);
    char buf[80];
    agents_stuck_text(d.rows[0], buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("Quiet: no tool call in 25 min", buf);
    agents_stuck_text(d.rows[1], buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("Loop: same command failing", buf);
    TEST_ASSERT_NOT_EQUAL(agents_row_key(d.rows[0]), agents_row_key(d.rows[1]));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_parses_rows_and_flags);
    RUN_TEST(test_empty_and_bad);
    RUN_TEST(test_caps_rows_and_title);
    RUN_TEST(test_age);
    RUN_TEST(test_stuck);
    return UNITY_END();
}
