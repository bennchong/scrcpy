#ifndef SC_AUTOMATION_ACTION_H
#define SC_AUTOMATION_ACTION_H

#include "common.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "coords.h"
#include "util/strbuf.h"
#include "util/tick.h"

/**
 * An automation action is a user gesture recorded from the scrcpy window,
 * associated with the screenshot of the expected result page.
 *
 * All positions are expressed in device frame coordinates (the size of the
 * video frame is stored in screen_size), so that a recording does not depend
 * on the size of the scrcpy window.
 *
 * This file contains only the pure logic (gesture classification and JSON
 * serialization), so that it can be unit-tested without SDL or FFmpeg.
 */

#define SC_AUTOMATION_SCRIPT_VERSION 1
#define SC_AUTOMATION_SCRIPT_FILENAME "script.json"

// Above this duration, a gesture without movement is a long press
#define SC_AUTOMATION_LONG_PRESS_DURATION SC_TICK_FROM_MS(500)

// Movement threshold to consider a gesture a swipe, as a fraction of the
// smallest frame dimension (and at least SC_AUTOMATION_SWIPE_MIN_PX pixels)
#define SC_AUTOMATION_SWIPE_THRESHOLD_RATIO 0.02f
#define SC_AUTOMATION_SWIPE_MIN_PX 8

#define SC_AUTOMATION_FILENAME_MAX 64

enum sc_automation_action_type {
    SC_AUTOMATION_ACTION_TAP,
    SC_AUTOMATION_ACTION_LONG_PRESS,
    SC_AUTOMATION_ACTION_SWIPE,
};

struct sc_automation_action {
    // 1-based index in the recording
    unsigned index;
    enum sc_automation_action_type type;

    // Time of the press, relative to the start of the recording
    sc_tick time;
    // Duration between press and release
    sc_tick duration;

    // Frame size at the time of the press
    struct sc_size screen_size;
    struct sc_point start;
    struct sc_point end;

    // Screenshot of the screen before the action, only set for the first
    // action after the recording is started or resumed (empty string if none)
    char precondition_screenshot[SC_AUTOMATION_FILENAME_MAX];

    // Screenshot of the expected result page, captured once the UI has had
    // time to settle after the action (empty string if no frame was available)
    char expected_screenshot[SC_AUTOMATION_FILENAME_MAX];
};

const char *
sc_automation_action_type_name(enum sc_automation_action_type type);

/**
 * Classify a gesture from its start/end positions and its duration
 */
enum sc_automation_action_type
sc_automation_classify_gesture(struct sc_size screen_size,
                               struct sc_point start, struct sc_point end,
                               sc_tick duration);

/**
 * Build the file name of a screenshot for an action
 *
 * For example: "003_tap.png" or "003_before.png".
 *
 * Return false if the name does not fit in the buffer.
 */
bool
sc_automation_screenshot_name(char *dst, size_t len, unsigned index,
                              const char *suffix, const char *ext);

/**
 * Append the JSON representation of a single action to buf
 */
bool
sc_automation_action_to_json(const struct sc_automation_action *action,
                             struct sc_strbuf *buf);

/**
 * Serialize a complete recording (script) to JSON
 *
 * The result is written to buf, which must be initialized.
 */
bool
sc_automation_script_to_json(const struct sc_automation_action *actions,
                             size_t count, sc_tick settle_delay,
                             struct sc_strbuf *buf);

#endif
