#include "common.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "automation/action.h"
#include "util/strbuf.h"

static const struct sc_size SIZE = {1080, 2400};

static void test_classify_tap(void) {
    struct sc_point p = {540, 1200};
    enum sc_automation_action_type type =
        sc_automation_classify_gesture(SIZE, p, p, SC_TICK_FROM_MS(80));
    assert(type == SC_AUTOMATION_ACTION_TAP);

    // Small jitter is still a tap (threshold is 2% of 1080 = 21.6 px)
    struct sc_point q = {550, 1210};
    type = sc_automation_classify_gesture(SIZE, p, q, SC_TICK_FROM_MS(80));
    assert(type == SC_AUTOMATION_ACTION_TAP);
}

static void test_classify_long_press(void) {
    struct sc_point p = {100, 200};
    enum sc_automation_action_type type =
        sc_automation_classify_gesture(SIZE, p, p, SC_TICK_FROM_MS(499));
    assert(type == SC_AUTOMATION_ACTION_TAP);

    type = sc_automation_classify_gesture(SIZE, p, p, SC_TICK_FROM_MS(500));
    assert(type == SC_AUTOMATION_ACTION_LONG_PRESS);
}

static void test_classify_swipe(void) {
    struct sc_point a = {540, 2000};
    struct sc_point b = {540, 600};
    enum sc_automation_action_type type =
        sc_automation_classify_gesture(SIZE, a, b, SC_TICK_FROM_MS(300));
    assert(type == SC_AUTOMATION_ACTION_SWIPE);

    // A slow drag is a swipe, not a long press
    type = sc_automation_classify_gesture(SIZE, a, b, SC_TICK_FROM_MS(2000));
    assert(type == SC_AUTOMATION_ACTION_SWIPE);

    // Just above the threshold (2% of 1080 = 21.6 px)
    struct sc_point c = {540 + 22, 2000};
    type = sc_automation_classify_gesture(SIZE, a, c, SC_TICK_FROM_MS(100));
    assert(type == SC_AUTOMATION_ACTION_SWIPE);
}

static void test_classify_small_screen(void) {
    // On a tiny frame, the minimum threshold applies (8 px)
    struct sc_size size = {100, 200};
    struct sc_point a = {50, 50};
    struct sc_point b = {57, 50};
    enum sc_automation_action_type type =
        sc_automation_classify_gesture(size, a, b, SC_TICK_FROM_MS(100));
    assert(type == SC_AUTOMATION_ACTION_TAP);

    struct sc_point c = {59, 50};
    type = sc_automation_classify_gesture(size, a, c, SC_TICK_FROM_MS(100));
    assert(type == SC_AUTOMATION_ACTION_SWIPE);
}

static void test_screenshot_name(void) {
    char name[SC_AUTOMATION_FILENAME_MAX];
    bool ok = sc_automation_screenshot_name(name, sizeof(name), 3, "tap",
                                            "png");
    assert(ok);
    assert(!strcmp(name, "003_tap.png"));

    ok = sc_automation_screenshot_name(name, sizeof(name), 1234, "before",
                                       "bmp");
    assert(ok);
    assert(!strcmp(name, "1234_before.bmp"));

    char small[8];
    ok = sc_automation_screenshot_name(small, sizeof(small), 1, "long_press",
                                       "png");
    assert(!ok);
}

static void test_script_empty(void) {
    struct sc_strbuf buf;
    bool ok = sc_strbuf_init(&buf, 64);
    assert(ok);

    ok = sc_automation_script_to_json(NULL, 0, SC_TICK_FROM_MS(1000), &buf);
    assert(ok);

    const char *expected =
        "{\n"
        "  \"version\": 1,\n"
        "  \"settle_delay_ms\": 1000,\n"
        "  \"actions\": []\n"
        "}\n";
    assert(!strcmp(buf.s, expected));

    free(buf.s);
}

static void test_script_actions(void) {
    struct sc_automation_action actions[2] = {
        {
            .index = 1,
            .type = SC_AUTOMATION_ACTION_TAP,
            .time = SC_TICK_FROM_MS(0),
            .duration = SC_TICK_FROM_MS(85),
            .screen_size = {1080, 2400},
            .start = {540, 1200},
            .end = {540, 1200},
            .precondition_screenshot = "001_before.png",
            .expected_screenshot = "001_tap.png",
        },
        {
            .index = 2,
            .type = SC_AUTOMATION_ACTION_SWIPE,
            .time = SC_TICK_FROM_MS(2500),
            .duration = SC_TICK_FROM_MS(300),
            .screen_size = {1080, 2400},
            .start = {540, 2000},
            .end = {540, 600},
            .precondition_screenshot = "",
            .expected_screenshot = "", // no frame available
        },
    };

    struct sc_strbuf buf;
    bool ok = sc_strbuf_init(&buf, 64);
    assert(ok);

    ok = sc_automation_script_to_json(actions, 2, SC_TICK_FROM_MS(750), &buf);
    assert(ok);

    const char *expected =
        "{\n"
        "  \"version\": 1,\n"
        "  \"settle_delay_ms\": 750,\n"
        "  \"actions\": [\n"
        "    {\n"
        "      \"index\": 1,\n"
        "      \"type\": \"tap\",\n"
        "      \"time_ms\": 0,\n"
        "      \"duration_ms\": 85,\n"
        "      \"screen_size\": {\"width\": 1080, \"height\": 2400},\n"
        "      \"start\": {\"x\": 540, \"y\": 1200},\n"
        "      \"end\": {\"x\": 540, \"y\": 1200},\n"
        "      \"precondition_screenshot\": \"001_before.png\",\n"
        "      \"expected_screenshot\": \"001_tap.png\"\n"
        "    },\n"
        "    {\n"
        "      \"index\": 2,\n"
        "      \"type\": \"swipe\",\n"
        "      \"time_ms\": 2500,\n"
        "      \"duration_ms\": 300,\n"
        "      \"screen_size\": {\"width\": 1080, \"height\": 2400},\n"
        "      \"start\": {\"x\": 540, \"y\": 2000},\n"
        "      \"end\": {\"x\": 540, \"y\": 600},\n"
        "      \"expected_screenshot\": null\n"
        "    }\n"
        "  ]\n"
        "}\n";
    if (strcmp(buf.s, expected)) {
        fprintf(stderr, "Unexpected JSON:\n%s\n", buf.s);
        assert(!"unexpected JSON");
    }

    free(buf.s);
}

static void test_json_escape(void) {
    struct sc_automation_action action = {
        .index = 1,
        .type = SC_AUTOMATION_ACTION_LONG_PRESS,
        .screen_size = {100, 100},
        .expected_screenshot = "a\"b\\c\n.png",
    };

    struct sc_strbuf buf;
    bool ok = sc_strbuf_init(&buf, 64);
    assert(ok);

    ok = sc_automation_action_to_json(&action, &buf);
    assert(ok);

    assert(strstr(buf.s, "\"type\": \"long_press\""));
    assert(strstr(buf.s, "\"expected_screenshot\": \"a\\\"b\\\\c\\u000a.png\""));
    // No precondition
    assert(!strstr(buf.s, "precondition_screenshot"));

    free(buf.s);
}

int main(int argc, char *argv[]) {
    (void) argc;
    (void) argv;

    test_classify_tap();
    test_classify_long_press();
    test_classify_swipe();
    test_classify_small_screen();
    test_screenshot_name();
    test_script_empty();
    test_script_actions();
    test_json_escape();
    return 0;
}
