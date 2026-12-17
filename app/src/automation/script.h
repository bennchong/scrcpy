#ifndef SC_AUTOMATION_SCRIPT_H
#define SC_AUTOMATION_SCRIPT_H

#include "common.h"

#include <stdbool.h>
#include <stddef.h>

#include "automation/action.h"
#include "coords.h"
#include "util/strbuf.h"
#include "util/tick.h"

/**
 * Loading of a recorded script, replay helpers and replay report.
 *
 * Pure logic, without SDL or FFmpeg dependency (unit-tested).
 */

#define SC_AUTOMATION_REPORT_VERSION 1
#define SC_AUTOMATION_REPORT_FILENAME "report.json"

struct sc_automation_script {
    sc_tick settle_delay;
    struct sc_automation_action *actions; // owned
    size_t count;
};

/**
 * Parse the content of a script.json file
 *
 * On success, the script must be destroyed by sc_automation_script_destroy().
 * On error, the reason is logged.
 */
bool
sc_automation_script_parse(const char *json, size_t len,
                           struct sc_automation_script *script);

void
sc_automation_script_destroy(struct sc_automation_script *script);

/**
 * Indicate if a screenshot file name is safe to use within the recording
 * directory (no path separator, not hidden, not empty)
 */
bool
sc_automation_is_safe_filename(const char *name);

/**
 * Scale a point from a frame size to another
 *
 * The result is clamped to the target frame.
 */
struct sc_point
sc_automation_scale_point(struct sc_point point, struct sc_size from,
                          struct sc_size to);

/**
 * Return the point at time t of a linear gesture from start to end lasting
 * duration
 */
/**
 * Offset a point by (dx, dy), keeping it inside a screen of the given size
 */
struct sc_point
sc_automation_offset_point(struct sc_point point, struct sc_size size,
                           int32_t dx, int32_t dy);

struct sc_point
sc_automation_interpolate(struct sc_point start, struct sc_point end,
                          sc_tick t, sc_tick duration);

/**
 * Return the minimal delay to wait after the end of the gesture of action i
 * before checking its expected result
 *
 * During recording, the expected result was captured after the settle delay,
 * or earlier when the next action started before. Waiting the same delay
 * during replay avoids matching the expected screen against a stale frame.
 */
sc_tick
sc_automation_script_min_verify_delay(const struct sc_automation_script *script,
                                      size_t i);

enum sc_automation_check_kind {
    SC_AUTOMATION_CHECK_PRECONDITION,
    SC_AUTOMATION_CHECK_EXPECTED,
};

enum sc_automation_check_status {
    SC_AUTOMATION_CHECK_PASSED,
    SC_AUTOMATION_CHECK_FAILED,      // the screen did not match in time
    SC_AUTOMATION_CHECK_ERROR,       // the expected screenshot could not be
                                     // loaded, or no frame was available
    SC_AUTOMATION_CHECK_INTERRUPTED, // replay stopped by the user
};

struct sc_automation_check {
    unsigned action_index;
    enum sc_automation_action_type action_type;
    enum sc_automation_check_kind kind;
    enum sc_automation_check_status status;
    char screenshot[SC_AUTOMATION_FILENAME_MAX];
    // Similarity of the last compared frame, in [0, 1] (negative if none)
    float similarity;
    // Time spent waiting for the expected screen
    sc_tick elapsed;
    // Files written in the report directory on failure (empty if none)
    char actual_screenshot[SC_AUTOMATION_FILENAME_MAX];
    char diff_screenshot[SC_AUTOMATION_FILENAME_MAX];
};

enum sc_automation_replay_result {
    SC_AUTOMATION_REPLAY_PASSED,
    SC_AUTOMATION_REPLAY_FAILED,
    SC_AUTOMATION_REPLAY_INTERRUPTED,
};

struct sc_automation_report {
    enum sc_automation_replay_result result;
    float match_threshold; // in [0, 1]
    size_t actions_total;
    size_t actions_played;
    const struct sc_automation_check *checks;
    size_t check_count;
};

const char *
sc_automation_check_kind_name(enum sc_automation_check_kind kind);

const char *
sc_automation_check_status_name(enum sc_automation_check_status status);

const char *
sc_automation_replay_result_name(enum sc_automation_replay_result result);

bool
sc_automation_report_to_json(const struct sc_automation_report *report,
                             struct sc_strbuf *buf);

#endif
