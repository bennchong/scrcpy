#ifndef SC_AUTOMATION_ACTION_PLAYER_H
#define SC_AUTOMATION_ACTION_PLAYER_H

#include "common.h"

#include <stdbool.h>
#include <stdint.h>
#include <libavutil/frame.h>

#include "automation/compare.h"
#include "automation/screenshot.h"
#include "automation/script.h"
#include "controller.h"
#include "trait/frame_sink.h"
#include "util/thread.h"
#include "util/rand.h"
#include "util/tick.h"
#include "util/vector.h"

/**
 * Automation action player
 *
 * Replays a script recorded by sc_action_recorder, and verifies that the
 * device screen matches the recorded screenshots:
 *  - before an action having a precondition screenshot, the screen must
 *    match it;
 *  - after each action, the screen must match its expected result screenshot.
 *
 * A check passes as soon as a frame matches (after a minimal delay, see
 * sc_automation_script_min_verify_delay()), and fails if no frame matches
 * within the verification timeout. The replay stops on the first failure.
 *
 * The progress is reported through callbacks, called from the player thread.
 *
 * Threading:
 *  - the frame sink is fed by the video decoder thread;
 *  - the gestures are injected and the frames compared from a dedicated
 *    thread.
 */

struct sc_automation_check_vec SC_VECTOR(struct sc_automation_check);

struct sc_action_player;

struct sc_action_player_callbacks {
    // Called before replaying the action at position i in the script
    // (optional)
    void (*on_action)(struct sc_action_player *ap, size_t i, void *userdata);

    // Called after each check (optional)
    void (*on_check)(struct sc_action_player *ap,
                     const struct sc_automation_check *check, void *userdata);

    // Called once at the end of the replay (passed, failed or interrupted),
    // after the report is written (mandatory)
    void (*on_ended)(struct sc_action_player *ap,
                     enum sc_automation_replay_result result, void *userdata);
};

struct sc_action_player {
    struct sc_frame_sink frame_sink; // frame sink trait

    struct sc_controller *controller;

    const struct sc_action_player_callbacks *cbs;
    void *cbs_userdata;

    char *dir;
    char *report_dir; // may be NULL
    float match_threshold; // in [0, 1]
    sc_tick verify_timeout;
    uint16_t jitter; // max random offset of the gestures, in pixels
    struct sc_rand rand; // only accessed from the player thread
    struct sc_image_compare_params compare_params;
    enum sc_screenshot_format report_format;

    struct sc_automation_script script;

    sc_thread thread;
    sc_mutex mutex;
    sc_cond cond;

    // Protected by the mutex
    bool stopped;
    AVFrame *frame; // latest frame
    uint64_t frame_serial; // incremented on each frame, 0 means no frame

    // Only accessed from the player thread
    struct sc_automation_check_vec checks;

    // Written by the player thread, readable once it is joined
    enum sc_automation_replay_result result;
};

struct sc_action_player_params {
    const char *dir;
    const char *report_dir; // may be NULL
    float match_threshold; // in [0, 1]
    sc_tick verify_timeout;
    // If not 0, offset each gesture by a random amount in [-jitter, jitter]
    // pixels (of the current video frame) on each axis
    uint16_t jitter;

    const struct sc_action_player_callbacks *cbs;
    void *cbs_userdata;
};

/**
 * Initialize the player, load and validate the script
 *
 * This does not require a connection to the device, so that an invalid script
 * is reported before starting the server.
 */
bool
sc_action_player_init(struct sc_action_player *ap,
                      const struct sc_action_player_params *params);

/**
 * Start replaying, injecting the gestures via the controller
 */
bool
sc_action_player_start(struct sc_action_player *ap,
                       struct sc_controller *controller);

void
sc_action_player_stop(struct sc_action_player *ap);

void
sc_action_player_join(struct sc_action_player *ap);

/**
 * Return the result of the replay
 *
 * Must be called only once the player is joined. A replay that did not
 * complete (stopped before the end) is SC_AUTOMATION_REPLAY_INTERRUPTED.
 */
enum sc_automation_replay_result
sc_action_player_get_result(const struct sc_action_player *ap);

/**
 * Destroy the player
 *
 * Must be called only once the frame producer (the video decoder) is joined.
 */
void
sc_action_player_destroy(struct sc_action_player *ap);

#endif
