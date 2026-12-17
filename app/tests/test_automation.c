#include "common.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "automation/action.h"
#include "automation/compare.h"
#include "automation/json.h"
#include "automation/panel_layout.h"
#include "automation/script.h"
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

static struct sc_json_value *
parse(const char *s) {
    return sc_json_parse(s, strlen(s));
}

static void test_json_parse_values(void) {
    struct sc_json_value *v = parse(
        " {\"a\": [1, -2.5, 3e2, 0, true, false, null],"
        "  \"s\": \"x\\\"y\\\\z\\n\\u00e9\\ud83d\\ude00\", \"o\": {}} ");
    assert(v);
    assert(v->type == SC_JSON_OBJECT);
    assert(v->object.count == 3);

    const struct sc_json_value *a = sc_json_object_get(v, "a");
    assert(a && a->type == SC_JSON_ARRAY && a->array.count == 7);
    assert(a->array.items[0]->number == 1);
    assert(a->array.items[1]->number == -2.5);
    assert(a->array.items[2]->number == 300);
    assert(a->array.items[3]->number == 0);
    assert(a->array.items[4]->type == SC_JSON_BOOL
            && a->array.items[4]->boolean);
    assert(a->array.items[5]->type == SC_JSON_BOOL
            && !a->array.items[5]->boolean);
    assert(a->array.items[6]->type == SC_JSON_NULL);

    const struct sc_json_value *str = sc_json_object_get(v, "s");
    assert(str && str->type == SC_JSON_STRING);
    assert(!strcmp(str->string, "x\"y\\z\n\xc3\xa9\xf0\x9f\x98\x80"));

    const struct sc_json_value *o = sc_json_object_get(v, "o");
    assert(o && o->type == SC_JSON_OBJECT && !o->object.count);

    assert(!sc_json_object_get(v, "missing"));
    assert(!sc_json_object_get(a, "a")); // not an object

    sc_json_free(v);
}

static void test_json_parse_errors(void) {
    const char *invalid[] = {
        "",
        "{",
        "[1,]",
        "{\"a\" 1}",
        "{\"a\": 1,}",
        "01",
        "1.",
        "-",
        "\"unterminated",
        "\"bad \\x escape\"",
        "\"\\ud800\"", // lone surrogate
        "\"\\u0000\"",
        "tru",
        "[1] 2",
        "{a: 1}",
        "\"control \x01 char\"",
    };

    for (size_t i = 0; i < ARRAY_LEN(invalid); ++i) {
        struct sc_json_value *v = parse(invalid[i]);
        if (v) {
            fprintf(stderr, "Unexpectedly parsed: %s\n", invalid[i]);
        }
        assert(!v);
    }

    // Maximum depth
    char deep[200];
    memset(deep, '[', 100);
    memset(deep + 100, ']', 100);
    assert(!sc_json_parse(deep, sizeof(deep)));
}

static void test_script_roundtrip(void) {
    struct sc_automation_action actions[2] = {
        {
            .index = 1,
            .type = SC_AUTOMATION_ACTION_TAP,
            .time = SC_TICK_FROM_MS(0),
            .duration = SC_TICK_FROM_MS(85),
            .screen_size = {1080, 2400},
            .start = {540, 1200},
            .end = {541, 1201},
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
            .expected_screenshot = "",
        },
    };

    struct sc_strbuf buf;
    bool ok = sc_strbuf_init(&buf, 64);
    assert(ok);
    ok = sc_automation_script_to_json(actions, 2, SC_TICK_FROM_MS(750), &buf);
    assert(ok);

    struct sc_automation_script script;
    ok = sc_automation_script_parse(buf.s, buf.len, &script);
    assert(ok);
    free(buf.s);

    assert(script.settle_delay == SC_TICK_FROM_MS(750));
    assert(script.count == 2);
    for (size_t i = 0; i < 2; ++i) {
        const struct sc_automation_action *a = &actions[i];
        const struct sc_automation_action *b = &script.actions[i];
        assert(a->index == b->index);
        assert(a->type == b->type);
        assert(a->time == b->time);
        assert(a->duration == b->duration);
        assert(a->screen_size.width == b->screen_size.width);
        assert(a->screen_size.height == b->screen_size.height);
        assert(a->start.x == b->start.x && a->start.y == b->start.y);
        assert(a->end.x == b->end.x && a->end.y == b->end.y);
        assert(!strcmp(a->precondition_screenshot,
                       b->precondition_screenshot));
        assert(!strcmp(a->expected_screenshot, b->expected_screenshot));
    }

    sc_automation_script_destroy(&script);
}

static void test_script_parse_errors(void) {
    const char *base_action =
        "\"index\": 1, \"time_ms\": 0, \"duration_ms\": 10, "
        "\"screen_size\": {\"width\": 100, \"height\": 200}, "
        "\"start\": {\"x\": 1, \"y\": 2}, \"end\": {\"x\": 1, \"y\": 2}";

    char json[1024];
    struct sc_automation_script script;

    // Valid reference
    snprintf(json, sizeof(json), "{\"version\": 1, \"settle_delay_ms\": 1000, "
             "\"actions\": [{\"type\": \"tap\", %s}]}", base_action);
    assert(sc_automation_script_parse(json, strlen(json), &script));
    assert(script.count == 1);
    assert(!script.actions[0].expected_screenshot[0]);
    sc_automation_script_destroy(&script);

    // Unsupported version
    snprintf(json, sizeof(json), "{\"version\": 2, \"settle_delay_ms\": 1000, "
             "\"actions\": []}");
    assert(!sc_automation_script_parse(json, strlen(json), &script));

    // Unknown type
    snprintf(json, sizeof(json), "{\"version\": 1, \"settle_delay_ms\": 1000, "
             "\"actions\": [{\"type\": \"fly\", %s}]}", base_action);
    assert(!sc_automation_script_parse(json, strlen(json), &script));

    // Unsafe screenshot names
    const char *unsafe[] = {"../x.png", "a/b.png", "a\\\\b.png", ".hidden",
                            "c:x.png", ""};
    for (size_t i = 0; i < ARRAY_LEN(unsafe); ++i) {
        snprintf(json, sizeof(json), "{\"version\": 1, \"settle_delay_ms\": "
                 "1000, \"actions\": [{\"type\": \"tap\", %s, "
                 "\"expected_screenshot\": \"%s\"}]}", base_action, unsafe[i]);
        assert(!sc_automation_script_parse(json, strlen(json), &script));
    }

    // Non-integer coordinate
    snprintf(json, sizeof(json), "{\"version\": 1, \"settle_delay_ms\": 1000, "
             "\"actions\": [{\"type\": \"tap\", \"index\": 1, \"time_ms\": 0, "
             "\"duration_ms\": 10, \"screen_size\": {\"width\": 100, "
             "\"height\": 200}, \"start\": {\"x\": 1.5, \"y\": 2}, "
             "\"end\": {\"x\": 1, \"y\": 2}}]}");
    assert(!sc_automation_script_parse(json, strlen(json), &script));

    // Invalid screen size
    snprintf(json, sizeof(json), "{\"version\": 1, \"settle_delay_ms\": 1000, "
             "\"actions\": [{\"type\": \"tap\", \"index\": 1, \"time_ms\": 0, "
             "\"duration_ms\": 10, \"screen_size\": {\"width\": 0, "
             "\"height\": 200}, \"start\": {\"x\": 1, \"y\": 2}, "
             "\"end\": {\"x\": 1, \"y\": 2}}]}");
    assert(!sc_automation_script_parse(json, strlen(json), &script));
}

static void test_scale_and_interpolate(void) {
    struct sc_size from = {1080, 2400};
    struct sc_size to = {540, 1200};
    struct sc_point p = sc_automation_scale_point((struct sc_point) {541, 1199},
                                                  from, to);
    assert(p.x == 271 && p.y == 600); // rounded to nearest

    p = sc_automation_scale_point((struct sc_point) {1079, 2399}, from, to);
    assert(p.x == 539 && p.y == 1199); // clamped

    p = sc_automation_scale_point((struct sc_point) {100, 200}, from, from);
    assert(p.x == 100 && p.y == 200);

    struct sc_point a = {100, 1000};
    struct sc_point b = {300, 200};
    p = sc_automation_interpolate(a, b, 0, SC_TICK_FROM_MS(100));
    assert(p.x == 100 && p.y == 1000);
    p = sc_automation_interpolate(a, b, SC_TICK_FROM_MS(50),
                                  SC_TICK_FROM_MS(100));
    assert(p.x == 200 && p.y == 600);
    p = sc_automation_interpolate(a, b, SC_TICK_FROM_MS(150),
                                  SC_TICK_FROM_MS(100));
    assert(p.x == 300 && p.y == 200);
    p = sc_automation_interpolate(a, b, 0, 0);
    assert(p.x == 300 && p.y == 200);
}

static void test_min_verify_delay(void) {
    struct sc_automation_action actions[3] = {
        {.time = SC_TICK_FROM_MS(0), .duration = SC_TICK_FROM_MS(100)},
        {.time = SC_TICK_FROM_MS(400), .duration = SC_TICK_FROM_MS(100)},
        {.time = SC_TICK_FROM_MS(5000), .duration = SC_TICK_FROM_MS(100)},
    };
    struct sc_automation_script script = {
        .settle_delay = SC_TICK_FROM_MS(1000),
        .actions = actions,
        .count = 3,
    };

    // The next action started 300 ms after the end of the first one
    assert(sc_automation_script_min_verify_delay(&script, 0)
            == SC_TICK_FROM_MS(300));
    // Large gap: the settle delay applies
    assert(sc_automation_script_min_verify_delay(&script, 1)
            == SC_TICK_FROM_MS(1000));
    // Last action: the settle delay applies
    assert(sc_automation_script_min_verify_delay(&script, 2)
            == SC_TICK_FROM_MS(1000));
}

// Fill an RGB24 image with a color
static void
fill(uint8_t *data, uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b) {
    for (uint32_t i = 0; i < w * h; ++i) {
        data[3 * i] = r;
        data[3 * i + 1] = g;
        data[3 * i + 2] = b;
    }
}

static void
fill_rect(uint8_t *data, uint32_t w, uint32_t x0, uint32_t y0, uint32_t x1,
          uint32_t y1, uint8_t r, uint8_t g, uint8_t b) {
    for (uint32_t y = y0; y < y1; ++y) {
        for (uint32_t x = x0; x < x1; ++x) {
            uint8_t *p = &data[3 * (y * w + x)];
            p[0] = r;
            p[1] = g;
            p[2] = b;
        }
    }
}

static void test_image_compare(void) {
    enum { W = 64, H = 128 };
    static uint8_t expected[W * H * 3];
    static uint8_t actual[W * H * 3];
    fill(expected, W, H, 200, 100, 50);
    fill(actual, W, H, 210, 90, 60); // small noise, within tolerance

    struct sc_image exp = {expected, W, H, W * 3};
    struct sc_image act = {actual, W, H, W * 3};
    struct sc_image_compare_params params = {
        .block_size = 16,
        .tolerance = 24,
    };

    uint32_t bx, by;
    sc_image_compare_grid(&exp, 16, &bx, &by);
    assert(bx == 4 && by == 8);
    uint8_t mask[4 * 8];

    struct sc_image_compare_result result;
    sc_image_compare(&exp, &act, &params, &result, mask);
    assert(result.comparable);
    assert(result.mismatched_blocks == 0);
    assert(result.similarity == 1.f);

    // Change exactly 2 blocks
    fill_rect(actual, W, 16, 32, 48, 48, 0, 0, 255);
    sc_image_compare(&exp, &act, &params, &result, mask);
    assert(result.mismatched_blocks == 2);
    assert(result.similarity == 30.f / 32);
    assert(mask[2 * 4 + 1] && mask[2 * 4 + 2]);
    assert(!mask[0] && !mask[2 * 4 + 0] && !mask[2 * 4 + 3]);

    // Diff rendering highlights the mismatching blocks
    static uint8_t diff[W * H * 3];
    sc_image_render_diff(&act, W, H, 16, mask, bx, by, diff, W * 3);
    const uint8_t *in = &diff[3 * (40 * W + 20)]; // inside a mismatch
    const uint8_t *out = &diff[3 * (5 * W + 5)]; // outside
    assert(in[0] > in[1] && in[1] == in[2]);
    assert(out[0] == out[1] && out[1] == out[2]);
}

static void test_image_compare_scaled(void) {
    // Actual image at half resolution (e.g. replay with --max-size)
    enum { W = 64, H = 128 };
    static uint8_t expected[W * H * 3];
    static uint8_t actual[(W / 2) * (H / 2) * 3];
    fill(expected, W, H, 10, 20, 30);
    fill_rect(expected, W, 0, 0, 32, 32, 250, 250, 250);
    fill(actual, W / 2, H / 2, 10, 20, 30);
    fill_rect(actual, W / 2, 0, 0, 16, 16, 250, 250, 250);

    struct sc_image exp = {expected, W, H, W * 3};
    struct sc_image act = {actual, W / 2, H / 2, (W / 2) * 3};
    struct sc_image_compare_params params = {16, 24};

    struct sc_image_compare_result result;
    sc_image_compare(&exp, &act, &params, &result, NULL);
    assert(result.comparable);
    assert(result.similarity == 1.f);

    // Different aspect ratio (e.g. rotated device): not comparable
    struct sc_image rotated = {actual, H / 2, W / 2, (H / 2) * 3};
    sc_image_compare(&exp, &rotated, &params, &result, NULL);
    assert(!result.comparable);
    assert(result.similarity == 0);
}

static void test_report_json(void) {
    struct sc_automation_check checks[2] = {
        {
            .action_index = 1,
            .action_type = SC_AUTOMATION_ACTION_TAP,
            .kind = SC_AUTOMATION_CHECK_PRECONDITION,
            .status = SC_AUTOMATION_CHECK_PASSED,
            .screenshot = "001_before.png",
            .similarity = 1.f,
            .elapsed = SC_TICK_FROM_MS(12),
        },
        {
            .action_index = 1,
            .action_type = SC_AUTOMATION_ACTION_TAP,
            .kind = SC_AUTOMATION_CHECK_EXPECTED,
            .status = SC_AUTOMATION_CHECK_FAILED,
            .screenshot = "001_tap.png",
            .similarity = 0.87654f,
            .elapsed = SC_TICK_FROM_MS(5000),
            .actual_screenshot = "001_tap_actual.png",
            .diff_screenshot = "001_tap_diff.png",
        },
    };

    struct sc_automation_report report = {
        .result = SC_AUTOMATION_REPLAY_FAILED,
        .match_threshold = 0.995f,
        .actions_total = 3,
        .actions_played = 1,
        .checks = checks,
        .check_count = 2,
    };

    struct sc_strbuf buf;
    bool ok = sc_strbuf_init(&buf, 64);
    assert(ok);
    ok = sc_automation_report_to_json(&report, &buf);
    assert(ok);

    const char *expected =
        "{\n"
        "  \"version\": 1,\n"
        "  \"result\": \"failed\",\n"
        "  \"match_threshold\": 99.50,\n"
        "  \"actions_total\": 3,\n"
        "  \"actions_played\": 1,\n"
        "  \"checks\": [\n"
        "    {\n"
        "      \"action\": 1,\n"
        "      \"type\": \"tap\",\n"
        "      \"kind\": \"precondition\",\n"
        "      \"status\": \"passed\",\n"
        "      \"screenshot\": \"001_before.png\",\n"
        "      \"similarity\": 100.00,\n"
        "      \"elapsed_ms\": 12\n"
        "    },\n"
        "    {\n"
        "      \"action\": 1,\n"
        "      \"type\": \"tap\",\n"
        "      \"kind\": \"expected\",\n"
        "      \"status\": \"failed\",\n"
        "      \"screenshot\": \"001_tap.png\",\n"
        "      \"similarity\": 87.65,\n"
        "      \"elapsed_ms\": 5000,\n"
        "      \"actual_screenshot\": \"001_tap_actual.png\",\n"
        "      \"diff_screenshot\": \"001_tap_diff.png\"\n"
        "    }\n"
        "  ]\n"
        "}\n";
    if (strcmp(buf.s, expected)) {
        fprintf(stderr, "Unexpected JSON:\n%s\n", buf.s);
        assert(!"unexpected JSON");
    }

    // The report must be valid JSON
    struct sc_json_value *v = sc_json_parse(buf.s, buf.len);
    assert(v);
    sc_json_free(v);
    free(buf.s);
}

static void test_offset_point(void) {
    struct sc_size size = {1080, 2400};
    struct sc_point p = {500, 1000};

    struct sc_point r = sc_automation_offset_point(p, size, 3, -4);
    assert(r.x == 503 && r.y == 996);

    r = sc_automation_offset_point(p, size, 0, 0);
    assert(r.x == 500 && r.y == 1000);

    // Clamped to the screen
    struct sc_point corner = {1, 2398};
    r = sc_automation_offset_point(corner, size, -5, 5);
    assert(r.x == 0 && r.y == 2399);

    struct sc_point origin = {0, 0};
    r = sc_automation_offset_point(origin, size, -10, -10);
    assert(r.x == 0 && r.y == 0);
}

static void test_panel_layout(void) {
    // Density 1: text scale 2, characters of 16 pixels
    assert(sc_automation_panel_get_scale(1.0f) == 2);
    assert(sc_automation_panel_get_scale(2.0f) == 3);
    assert(sc_automation_panel_get_scale(0.5f) == 1);
    assert(sc_automation_panel_get_width(1.0f)
            == SC_AUTOMATION_PANEL_COLUMNS * 8 * 2);

    float width = sc_automation_panel_get_width(1.0f);
    SDL_FRect rect = {1000, 0, width, 800};
    struct sc_automation_panel_layout l;
    sc_automation_panel_compute_layout(&l, &rect, 1.0f);

    assert(l.scale == 2);
    assert(l.ch == 16);
    // One character of padding on each side
    assert(l.columns == SC_AUTOMATION_PANEL_COLUMNS - 2);

    // Buttons: 2x2 grid inside the panel, without overlap
    assert(l.record.x >= rect.x && l.record.y > l.title_y);
    assert(l.play.x >= l.record.x + l.record.w);
    assert(l.play.x + l.play.w <= rect.x + rect.w);
    assert(l.pause.y >= l.record.y + l.record.h);
    assert(l.stop.x == l.play.x && l.stop.y == l.pause.y);

    // Sections below the buttons, in order, inside the panel
    assert(l.status_y >= l.pause.y + l.pause.h);
    assert(l.recordings_title_y > l.status_y);
    assert(l.recordings.y > l.recordings_title_y);
    assert(l.recordings_rows == SC_AUTOMATION_PANEL_RECORDINGS_ROWS);
    assert(l.results.y >= l.recordings.y + l.recordings.h);
    assert(l.results_rows > 0);
    assert(l.results.y + l.results.h <= rect.y + rect.h);

    // A small panel: the lists shrink, but nothing goes outside
    SDL_FRect small = {0, 0, width, 300};
    struct sc_automation_panel_layout s;
    sc_automation_panel_compute_layout(&s, &small, 1.0f);
    assert(s.results_rows == 0);
    assert(s.recordings.y + s.recordings.h <= small.h);
}

static void test_panel_hit_test(void) {
    float width = sc_automation_panel_get_width(1.0f);
    SDL_FRect rect = {500, 0, width, 800};
    struct sc_automation_panel_layout l;
    sc_automation_panel_compute_layout(&l, &rect, 1.0f);

    struct sc_automation_panel_item item;
#define CENTER(R) (R).x + (R).w / 2, (R).y + (R).h / 2
    item = sc_automation_panel_hit_test(&l, CENTER(l.record), 0, 0);
    assert(item.type == SC_AUTOMATION_PANEL_ITEM_RECORD);
    item = sc_automation_panel_hit_test(&l, CENTER(l.play), 0, 0);
    assert(item.type == SC_AUTOMATION_PANEL_ITEM_PLAY);
    item = sc_automation_panel_hit_test(&l, CENTER(l.pause), 0, 0);
    assert(item.type == SC_AUTOMATION_PANEL_ITEM_PAUSE);
    item = sc_automation_panel_hit_test(&l, CENTER(l.stop), 0, 0);
    assert(item.type == SC_AUTOMATION_PANEL_ITEM_STOP);
#undef CENTER

    // Between the buttons
    float gap_x = l.record.x + l.record.w + 1;
    item = sc_automation_panel_hit_test(&l, gap_x, l.record.y + 5, 0, 0);
    assert(item.type == SC_AUTOMATION_PANEL_ITEM_NONE);

    // Title
    item = sc_automation_panel_hit_test(&l, rect.x + 20, l.title_y + 2, 0, 0);
    assert(item.type == SC_AUTOMATION_PANEL_ITEM_NONE);

    // Recordings: row 1 with the list scrolled by 2 is entry 3
    float x = l.recordings.x + 10;
    float y = l.recordings.y + l.line * 1.5f;
    item = sc_automation_panel_hit_test(&l, x, y, 2, 10);
    assert(item.type == SC_AUTOMATION_PANEL_ITEM_RECORDINGS);
    assert(item.index == 3);

    // Row without entry
    item = sc_automation_panel_hit_test(&l, x, y, 0, 1);
    assert(item.type == SC_AUTOMATION_PANEL_ITEM_RECORDINGS);
    assert(item.index == SIZE_MAX);

    item = sc_automation_panel_hit_test(&l, x, l.results.y + 1, 0, 0);
    assert(item.type == SC_AUTOMATION_PANEL_ITEM_RESULTS);

    // Outside the panel
    item = sc_automation_panel_hit_test(&l, 10, 10, 0, 0);
    assert(item.type == SC_AUTOMATION_PANEL_ITEM_NONE);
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
    test_json_parse_values();
    test_json_parse_errors();
    test_script_roundtrip();
    test_script_parse_errors();
    test_scale_and_interpolate();
    test_min_verify_delay();
    test_image_compare();
    test_image_compare_scaled();
    test_report_json();
    test_offset_point();
    test_panel_layout();
    test_panel_hit_test();
    return 0;
}
