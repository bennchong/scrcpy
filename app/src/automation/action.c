#include "action.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

const char *
sc_automation_action_type_name(enum sc_automation_action_type type) {
    switch (type) {
        case SC_AUTOMATION_ACTION_TAP:
            return "tap";
        case SC_AUTOMATION_ACTION_LONG_PRESS:
            return "long_press";
        case SC_AUTOMATION_ACTION_SWIPE:
            return "swipe";
    }

    assert(!"unexpected action type");
    return "unknown";
}

enum sc_automation_action_type
sc_automation_classify_gesture(struct sc_size screen_size,
                               struct sc_point start, struct sc_point end,
                               sc_tick duration) {
    uint16_t min_dim = screen_size.width < screen_size.height
                     ? screen_size.width : screen_size.height;
    float threshold = min_dim * SC_AUTOMATION_SWIPE_THRESHOLD_RATIO;
    if (threshold < SC_AUTOMATION_SWIPE_MIN_PX) {
        threshold = SC_AUTOMATION_SWIPE_MIN_PX;
    }

    int64_t dx = (int64_t) end.x - start.x;
    int64_t dy = (int64_t) end.y - start.y;
    // Compare squared distances to avoid a dependency on libm
    float dist2 = (float) (dx * dx + dy * dy);
    if (dist2 > threshold * threshold) {
        return SC_AUTOMATION_ACTION_SWIPE;
    }

    if (duration >= SC_AUTOMATION_LONG_PRESS_DURATION) {
        return SC_AUTOMATION_ACTION_LONG_PRESS;
    }

    return SC_AUTOMATION_ACTION_TAP;
}

bool
sc_automation_screenshot_name(char *dst, size_t len, unsigned index,
                              const char *suffix, const char *ext) {
    int r = snprintf(dst, len, "%03u_%s.%s", index, suffix, ext);
    return r >= 0 && (size_t) r < len;
}

static bool
append_json_string(struct sc_strbuf *buf, const char *s) {
    if (!sc_strbuf_append_char(buf, '"')) {
        return false;
    }

    for (const char *c = s; *c; ++c) {
        bool ok;
        unsigned char uc = (unsigned char) *c;
        if (uc == '"' || uc == '\\') {
            ok = sc_strbuf_append_char(buf, '\\')
              && sc_strbuf_append_char(buf, *c);
        } else if (uc < 0x20) {
            char tmp[7];
            snprintf(tmp, sizeof(tmp), "\\u%04x", uc);
            ok = sc_strbuf_append_str(buf, tmp);
        } else {
            ok = sc_strbuf_append_char(buf, *c);
        }

        if (!ok) {
            return false;
        }
    }

    return sc_strbuf_append_char(buf, '"');
}

static bool
append_json_point(struct sc_strbuf *buf, struct sc_point point) {
    char tmp[64];
    int r = snprintf(tmp, sizeof(tmp), "{\"x\": %" PRIi32 ", \"y\": %" PRIi32
                     "}", point.x, point.y);
    assert(r > 0 && (size_t) r < sizeof(tmp));
    (void) r;
    return sc_strbuf_append_str(buf, tmp);
}

bool
sc_automation_action_to_json(const struct sc_automation_action *action,
                             struct sc_strbuf *buf) {
    const char *type = sc_automation_action_type_name(action->type);

    char tmp[256];
    int r = snprintf(tmp, sizeof(tmp),
                     "    {\n"
                     "      \"index\": %u,\n"
                     "      \"type\": \"%s\",\n"
                     "      \"time_ms\": %" PRIi64 ",\n"
                     "      \"duration_ms\": %" PRIi64 ",\n"
                     "      \"screen_size\": {\"width\": %u, \"height\": %u},\n"
                     "      \"start\": ",
                     action->index, type,
                     (int64_t) SC_TICK_TO_MS(action->time),
                     (int64_t) SC_TICK_TO_MS(action->duration),
                     (unsigned) action->screen_size.width,
                     (unsigned) action->screen_size.height);
    assert(r > 0 && (size_t) r < sizeof(tmp));
    (void) r;

    bool ok = sc_strbuf_append_str(buf, tmp)
           && append_json_point(buf, action->start)
           && sc_strbuf_append_staticstr(buf, ",\n      \"end\": ")
           && append_json_point(buf, action->end);
    if (!ok) {
        return false;
    }

    if (action->precondition_screenshot[0]) {
        ok = sc_strbuf_append_staticstr(buf,
                                        ",\n      \"precondition_screenshot\": ")
          && append_json_string(buf, action->precondition_screenshot);
        if (!ok) {
            return false;
        }
    }

    ok = sc_strbuf_append_staticstr(buf, ",\n      \"expected_screenshot\": ");
    if (!ok) {
        return false;
    }

    if (action->expected_screenshot[0]) {
        ok = append_json_string(buf, action->expected_screenshot);
    } else {
        ok = sc_strbuf_append_staticstr(buf, "null");
    }

    return ok && sc_strbuf_append_staticstr(buf, "\n    }");
}

bool
sc_automation_script_to_json(const struct sc_automation_action *actions,
                             size_t count, sc_tick settle_delay,
                             struct sc_strbuf *buf) {
    char tmp[128];
    int r = snprintf(tmp, sizeof(tmp),
                     "{\n"
                     "  \"version\": %d,\n"
                     "  \"settle_delay_ms\": %" PRIi64 ",\n"
                     "  \"actions\": [",
                     SC_AUTOMATION_SCRIPT_VERSION,
                     (int64_t) SC_TICK_TO_MS(settle_delay));
    assert(r > 0 && (size_t) r < sizeof(tmp));
    (void) r;

    if (!sc_strbuf_append_str(buf, tmp)) {
        return false;
    }

    for (size_t i = 0; i < count; ++i) {
        bool ok = sc_strbuf_append_str(buf, i ? ",\n" : "\n")
               && sc_automation_action_to_json(&actions[i], buf);
        if (!ok) {
            return false;
        }
    }

    const char *end = count ? "\n  ]\n}\n" : "]\n}\n";
    return sc_strbuf_append_str(buf, end);
}
