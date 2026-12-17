#include "script.h"

#include <assert.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "automation/json.h"
#include "util/log.h"

static bool
get_int(const struct sc_json_value *obj, const char *key, int64_t min,
        int64_t max, int64_t *out) {
    const struct sc_json_value *v = sc_json_object_get(obj, key);
    if (!v || v->type != SC_JSON_NUMBER) {
        LOGE("Automation script: missing or invalid \"%s\"", key);
        return false;
    }

    double d = v->number;
    // Check the range before the cast (out-of-range conversion is undefined)
    if (d < (double) min || d > (double) max || d != (double) (int64_t) d) {
        LOGE("Automation script: \"%s\" out of range", key);
        return false;
    }

    *out = (int64_t) d;
    return true;
}

static bool
get_point(const struct sc_json_value *obj, const char *key,
          struct sc_point *out) {
    const struct sc_json_value *v = sc_json_object_get(obj, key);
    if (!v || v->type != SC_JSON_OBJECT) {
        LOGE("Automation script: missing or invalid \"%s\"", key);
        return false;
    }

    int64_t x, y;
    if (!get_int(v, "x", INT32_MIN, INT32_MAX, &x)
            || !get_int(v, "y", INT32_MIN, INT32_MAX, &y)) {
        return false;
    }

    out->x = x;
    out->y = y;
    return true;
}

// Read an optional screenshot name (absent or null means none)
static bool
get_screenshot(const struct sc_json_value *obj, const char *key,
               char dst[static SC_AUTOMATION_FILENAME_MAX]) {
    dst[0] = '\0';

    const struct sc_json_value *v = sc_json_object_get(obj, key);
    if (!v || v->type == SC_JSON_NULL) {
        return true;
    }

    if (v->type != SC_JSON_STRING) {
        LOGE("Automation script: \"%s\" must be a string", key);
        return false;
    }

    if (strlen(v->string) >= SC_AUTOMATION_FILENAME_MAX
            || !sc_automation_is_safe_filename(v->string)) {
        LOGE("Automation script: invalid file name for \"%s\": %s", key,
             v->string);
        return false;
    }

    strcpy(dst, v->string);
    return true;
}

static bool
parse_action_type(const char *name, enum sc_automation_action_type *type) {
    static const enum sc_automation_action_type types[] = {
        SC_AUTOMATION_ACTION_TAP,
        SC_AUTOMATION_ACTION_LONG_PRESS,
        SC_AUTOMATION_ACTION_SWIPE,
    };

    for (size_t i = 0; i < ARRAY_LEN(types); ++i) {
        if (!strcmp(name, sc_automation_action_type_name(types[i]))) {
            *type = types[i];
            return true;
        }
    }

    return false;
}

static bool
parse_action(const struct sc_json_value *obj,
             struct sc_automation_action *action) {
    if (obj->type != SC_JSON_OBJECT) {
        LOGE("Automation script: an action must be an object");
        return false;
    }

    const struct sc_json_value *type = sc_json_object_get(obj, "type");
    if (!type || type->type != SC_JSON_STRING
            || !parse_action_type(type->string, &action->type)) {
        LOGE("Automation script: missing or unknown action \"type\"");
        return false;
    }

    int64_t index, time_ms, duration_ms;
    if (!get_int(obj, "index", 1, UINT32_MAX, &index)
            || !get_int(obj, "time_ms", 0, INT32_MAX, &time_ms)
            || !get_int(obj, "duration_ms", 0, INT32_MAX, &duration_ms)) {
        return false;
    }

    const struct sc_json_value *size = sc_json_object_get(obj, "screen_size");
    int64_t width, height;
    if (!size || !get_int(size, "width", 1, UINT16_MAX, &width)
              || !get_int(size, "height", 1, UINT16_MAX, &height)) {
        LOGE("Automation script: missing or invalid \"screen_size\"");
        return false;
    }

    action->index = index;
    action->time = SC_TICK_FROM_MS(time_ms);
    action->duration = SC_TICK_FROM_MS(duration_ms);
    action->screen_size.width = width;
    action->screen_size.height = height;

    return get_point(obj, "start", &action->start)
        && get_point(obj, "end", &action->end)
        && get_screenshot(obj, "precondition_screenshot",
                          action->precondition_screenshot)
        && get_screenshot(obj, "expected_screenshot",
                          action->expected_screenshot);
}

bool
sc_automation_script_parse(const char *json, size_t len,
                           struct sc_automation_script *script) {
    struct sc_json_value *root = sc_json_parse(json, len);
    if (!root) {
        return false;
    }

    struct sc_automation_action *actions = NULL;

    int64_t version, settle_delay_ms;
    if (!get_int(root, "version", 0, INT32_MAX, &version)) {
        goto error;
    }
    if (version != SC_AUTOMATION_SCRIPT_VERSION) {
        LOGE("Automation script: unsupported version %" PRIi64
             " (expected %d)", version, SC_AUTOMATION_SCRIPT_VERSION);
        goto error;
    }

    if (!get_int(root, "settle_delay_ms", 0, INT32_MAX, &settle_delay_ms)) {
        goto error;
    }

    const struct sc_json_value *array = sc_json_object_get(root, "actions");
    if (!array || array->type != SC_JSON_ARRAY) {
        LOGE("Automation script: missing or invalid \"actions\"");
        goto error;
    }

    size_t count = array->array.count;
    if (count) {
        actions = calloc(count, sizeof(*actions));
        if (!actions) {
            LOG_OOM();
            goto error;
        }
    }

    for (size_t i = 0; i < count; ++i) {
        if (!parse_action(array->array.items[i], &actions[i])) {
            LOGE("Automation script: invalid action #%" PRIu64,
                 (uint64_t) i + 1);
            goto error;
        }
    }

    sc_json_free(root);

    script->settle_delay = SC_TICK_FROM_MS(settle_delay_ms);
    script->actions = actions;
    script->count = count;
    return true;

error:
    free(actions);
    sc_json_free(root);
    return false;
}

void
sc_automation_script_destroy(struct sc_automation_script *script) {
    free(script->actions);
}

bool
sc_automation_is_safe_filename(const char *name) {
    if (!name[0] || name[0] == '.') {
        // Empty, hidden, "." or ".."
        return false;
    }

    for (const char *c = name; *c; ++c) {
        if (*c == '/' || *c == '\\' || *c == ':') {
            return false;
        }
    }

    return true;
}

static int32_t
scale_coord(int32_t v, uint16_t from, uint16_t to) {
    assert(from);
    assert(to);
    // Round to nearest
    int64_t r = ((int64_t) v * to + from / 2) / from;
    return CLAMP(r, 0, (int64_t) to - 1);
}

struct sc_point
sc_automation_scale_point(struct sc_point point, struct sc_size from,
                          struct sc_size to) {
    return (struct sc_point) {
        .x = scale_coord(point.x, from.width, to.width),
        .y = scale_coord(point.y, from.height, to.height),
    };
}

struct sc_point
sc_automation_offset_point(struct sc_point point, struct sc_size size,
                           int32_t dx, int32_t dy) {
    assert(size.width && size.height);
    int64_t x = (int64_t) point.x + dx;
    int64_t y = (int64_t) point.y + dy;
    return (struct sc_point) {
        .x = CLAMP(x, 0, (int64_t) size.width - 1),
        .y = CLAMP(y, 0, (int64_t) size.height - 1),
    };
}

struct sc_point
sc_automation_interpolate(struct sc_point start, struct sc_point end,
                          sc_tick t, sc_tick duration) {
    if (duration <= 0 || t >= duration) {
        return end;
    }
    if (t <= 0) {
        return start;
    }

    return (struct sc_point) {
        .x = start.x + ((int64_t) end.x - start.x) * t / duration,
        .y = start.y + ((int64_t) end.y - start.y) * t / duration,
    };
}

sc_tick
sc_automation_script_min_verify_delay(const struct sc_automation_script *script,
                                      size_t i) {
    assert(i < script->count);
    sc_tick delay = script->settle_delay;

    if (i + 1 < script->count) {
        const struct sc_automation_action *cur = &script->actions[i];
        const struct sc_automation_action *next = &script->actions[i + 1];
        sc_tick gap = next->time - (cur->time + cur->duration);
        if (gap < 0) {
            gap = 0;
        }
        if (gap < delay) {
            delay = gap;
        }
    }

    return delay;
}

const char *
sc_automation_check_kind_name(enum sc_automation_check_kind kind) {
    switch (kind) {
        case SC_AUTOMATION_CHECK_PRECONDITION:
            return "precondition";
        case SC_AUTOMATION_CHECK_EXPECTED:
            return "expected";
    }

    assert(!"unexpected check kind");
    return "unknown";
}

const char *
sc_automation_check_status_name(enum sc_automation_check_status status) {
    switch (status) {
        case SC_AUTOMATION_CHECK_PASSED:
            return "passed";
        case SC_AUTOMATION_CHECK_FAILED:
            return "failed";
        case SC_AUTOMATION_CHECK_ERROR:
            return "error";
        case SC_AUTOMATION_CHECK_INTERRUPTED:
            return "interrupted";
    }

    assert(!"unexpected check status");
    return "unknown";
}

const char *
sc_automation_replay_result_name(enum sc_automation_replay_result result) {
    switch (result) {
        case SC_AUTOMATION_REPLAY_PASSED:
            return "passed";
        case SC_AUTOMATION_REPLAY_FAILED:
            return "failed";
        case SC_AUTOMATION_REPLAY_INTERRUPTED:
            return "interrupted";
    }

    assert(!"unexpected replay result");
    return "unknown";
}

// Format a ratio in [0, 1] as a percentage with 2 decimals, without depending
// on the locale (the decimal separator must be '.' in JSON)
static void
format_percent(char *dst, size_t len, float ratio) {
    int64_t hundredths = (int64_t) (ratio * 10000.f + 0.5f);
    snprintf(dst, len, "%" PRIi64 ".%02" PRIi64, hundredths / 100,
             hundredths % 100);
}

static bool
check_to_json(const struct sc_automation_check *check, struct sc_strbuf *buf) {
    char tmp[256];
    int r = snprintf(tmp, sizeof(tmp),
                     "    {\n"
                     "      \"action\": %u,\n"
                     "      \"type\": \"%s\",\n"
                     "      \"kind\": \"%s\",\n"
                     "      \"status\": \"%s\",\n"
                     "      \"screenshot\": ",
                     check->action_index,
                     sc_automation_action_type_name(check->action_type),
                     sc_automation_check_kind_name(check->kind),
                     sc_automation_check_status_name(check->status));
    assert(r > 0 && (size_t) r < sizeof(tmp));
    (void) r;

    if (!sc_strbuf_append_str(buf, tmp)
            || !sc_json_append_string(buf, check->screenshot)) {
        return false;
    }

    char similarity[32];
    if (check->similarity >= 0) {
        format_percent(similarity, sizeof(similarity), check->similarity);
    } else {
        strcpy(similarity, "null");
    }

    r = snprintf(tmp, sizeof(tmp),
                 ",\n"
                 "      \"similarity\": %s,\n"
                 "      \"elapsed_ms\": %" PRIi64,
                 similarity, (int64_t) SC_TICK_TO_MS(check->elapsed));
    assert(r > 0 && (size_t) r < sizeof(tmp));

    if (!sc_strbuf_append_str(buf, tmp)) {
        return false;
    }

    if (check->actual_screenshot[0]) {
        bool ok = sc_strbuf_append_staticstr(buf,
                                             ",\n      \"actual_screenshot\": ")
               && sc_json_append_string(buf, check->actual_screenshot);
        if (!ok) {
            return false;
        }
    }

    if (check->diff_screenshot[0]) {
        bool ok = sc_strbuf_append_staticstr(buf,
                                             ",\n      \"diff_screenshot\": ")
               && sc_json_append_string(buf, check->diff_screenshot);
        if (!ok) {
            return false;
        }
    }

    return sc_strbuf_append_staticstr(buf, "\n    }");
}

bool
sc_automation_report_to_json(const struct sc_automation_report *report,
                             struct sc_strbuf *buf) {
    char threshold[32];
    format_percent(threshold, sizeof(threshold), report->match_threshold);

    char tmp[256];
    int r = snprintf(tmp, sizeof(tmp),
                     "{\n"
                     "  \"version\": %d,\n"
                     "  \"result\": \"%s\",\n"
                     "  \"match_threshold\": %s,\n"
                     "  \"actions_total\": %" PRIu64 ",\n"
                     "  \"actions_played\": %" PRIu64 ",\n"
                     "  \"checks\": [",
                     SC_AUTOMATION_REPORT_VERSION,
                     sc_automation_replay_result_name(report->result),
                     threshold,
                     (uint64_t) report->actions_total,
                     (uint64_t) report->actions_played);
    assert(r > 0 && (size_t) r < sizeof(tmp));
    (void) r;

    if (!sc_strbuf_append_str(buf, tmp)) {
        return false;
    }

    for (size_t i = 0; i < report->check_count; ++i) {
        bool ok = sc_strbuf_append_str(buf, i ? ",\n" : "\n")
               && check_to_json(&report->checks[i], buf);
        if (!ok) {
            return false;
        }
    }

    const char *end = report->check_count ? "\n  ]\n}\n" : "]\n}\n";
    return sc_strbuf_append_str(buf, end);
}
