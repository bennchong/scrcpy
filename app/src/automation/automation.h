#ifndef SC_AUTOMATION_AUTOMATION_H
#define SC_AUTOMATION_AUTOMATION_H

#include "common.h"

#include <stdbool.h>
#include <stddef.h>
#include <libavutil/frame.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_render.h>

#include "automation/action.h"
#include "automation/action_player.h"
#include "automation/action_recorder.h"
#include "automation/panel_layout.h"
#include "automation/script.h"
#include "controller.h"
#include "coords.h"
#include "events.h"
#include "trait/frame_sink.h"
#include "util/thread.h"
#include "util/tick.h"
#include "util/vector.h"

/**
 * Automation controller
 *
 * Owns the action recorder and the action player, and lets the user start and
 * stop recordings and replays at any time (from the automation panel drawn
 * next to the device screen), or once at startup (--automation-record and
 * --automation-play).
 *
 * It is the only automation frame sink registered to the video decoder. It
 * keeps a reference to the latest frame, and forwards the frames to the
 * current recorder or player. A recorder or player started later immediately
 * receives the latest frame, so that it does not depend on the device sending
 * a new frame.
 *
 * Threading:
 *  - the frame sink is fed by the video decoder thread;
 *  - the recorder and player threads report their progress through callbacks,
 *    which update the shared state and post SC_EVENT_AUTOMATION_* events;
 *  - all the other functions must be called from the main thread.
 */

enum sc_automation_state {
    SC_AUTOMATION_STATE_IDLE,
    SC_AUTOMATION_STATE_RECORDING,
    // Stop requested, the recorder writes the last files
    SC_AUTOMATION_STATE_STOPPING_RECORDING,
    SC_AUTOMATION_STATE_REPLAYING,
    // Stop requested, the player is interrupted
    SC_AUTOMATION_STATE_STOPPING_REPLAY,
};

enum sc_automation_row_kind {
    SC_AUTOMATION_ROW_RECORDED,
    SC_AUTOMATION_ROW_PRECONDITION,
    SC_AUTOMATION_ROW_EXPECTED,
};

// A line of the results list of the panel
struct sc_automation_row {
    unsigned action_index;
    enum sc_automation_action_type type;
    enum sc_automation_row_kind kind;
    // For checks only
    enum sc_automation_check_status status;
    float similarity; // negative if none
};

// A recording that can be replayed
struct sc_automation_entry {
    char *path;
    const char *name; // points into path
};

struct sc_automation_row_vec SC_VECTOR(struct sc_automation_row);
struct sc_automation_entry_vec SC_VECTOR(struct sc_automation_entry);

// What the last finished session was
enum sc_automation_outcome {
    SC_AUTOMATION_OUTCOME_NONE,
    SC_AUTOMATION_OUTCOME_RECORDED,
    SC_AUTOMATION_OUTCOME_REPLAYED,
};

struct sc_automation {
    struct sc_frame_sink frame_sink; // frame sink trait

    // Configuration
    char *workspace; // where new recordings are created and listed
    char *report_dir; // may be NULL
    sc_tick settle_delay;
    float match_threshold;
    sc_tick verify_timeout;
    uint16_t jitter;
    bool headless; // no panel, exit at the end of the replay
    bool can_record; // recording requires an absolute (SDK) mouse
    bool replay_requested; // a replay was requested on start

    struct sc_controller *controller; // set on start

    // Frame forwarding (decoder thread)
    sc_mutex sink_mutex;
    AVFrame *last_frame; // protected by sink_mutex
    bool has_last_frame; // protected by sink_mutex
    struct sc_frame_sink *sink; // current sink, protected by sink_mutex

    // State updated by the recorder and player threads
    sc_mutex mutex;
    struct {
        struct sc_automation_row_vec rows;
        size_t replay_position; // 0-based position of the replayed action
        enum sc_automation_replay_result replay_result;
        bool update_pending; // an SC_EVENT_AUTOMATION_UPDATED is in flight
    } shared;

    // Main thread only
    enum sc_automation_state state;
    struct sc_action_recorder *recorder;
    struct sc_action_player *player;
    bool started; // sc_automation_start() was called
    char *session_dir; // directory of the current or last session
    size_t replay_total; // number of actions of the current replay
    enum sc_automation_outcome outcome;
    enum sc_automation_replay_result last_replay_result;
    bool replayed; // at least one replay has ended
    char message[64]; // error message to show in the panel (empty if none)

    struct sc_automation_entry_vec entries;
    char *selected; // path of the selected entry (may be NULL)

    // Panel interaction state
    struct {
        struct sc_automation_panel_item hover;
        size_t recordings_scroll; // first visible entry
        size_t results_scroll; // rows hidden at the bottom
        float x, y; // last known pointer position (physical pixels)
    } panel;
};

struct sc_automation_params {
    // Directory where the panel creates and lists recordings
    const char *workspace;
    // If set, start recording to this directory on start
    const char *record_dir;
    // If set, replay this recording on start
    const char *play_dir;
    // If set, write the replay reports there; otherwise, in the panel, write
    // them to <recording>/report
    const char *report_dir;
    sc_tick settle_delay;
    float match_threshold; // in [0, 1]
    sc_tick verify_timeout;
    // Max random offset of the replayed gestures, in pixels (0 to disable)
    uint16_t jitter;
    // No window: replay play_dir and exit
    bool headless;
    bool can_record;
};

/**
 * Initialize the automation controller
 *
 * If a recording or replay is requested on start, its directory is validated
 * (or its script is loaded) here, so that errors are reported before the
 * connection to the device.
 */
bool
sc_automation_init(struct sc_automation *a,
                   const struct sc_automation_params *params);

/**
 * Start the recording or replay requested on start (if any)
 */
bool
sc_automation_start(struct sc_automation *a, struct sc_controller *controller);

/**
 * Stop the current recording or replay, and wait for it to finish
 *
 * Called on exit, while the video stream is still running (the recorder may
 * wait for the last expected result).
 */
void
sc_automation_stop(struct sc_automation *a);

/**
 * Destroy the automation controller
 *
 * Must be called only once the frame producer (the video decoder) is joined.
 */
void
sc_automation_destroy(struct sc_automation *a);

/**
 * Start a new recording in the workspace
 */
bool
sc_automation_record(struct sc_automation *a);

/**
 * Replay the selected recording
 */
bool
sc_automation_play(struct sc_automation *a);

/**
 * Stop the current recording or replay (asynchronously)
 */
void
sc_automation_stop_session(struct sc_automation *a);

/**
 * Pause or resume the current recording
 */
void
sc_automation_toggle_pause(struct sc_automation *a);

/**
 * Select the recording entry at the given index
 */
void
sc_automation_select(struct sc_automation *a, size_t index);

/**
 * Reload the list of recordings from the workspace
 */
void
sc_automation_refresh_entries(struct sc_automation *a);

static inline bool
sc_automation_is_recording(const struct sc_automation *a) {
    return a->state == SC_AUTOMATION_STATE_RECORDING;
}

static inline bool
sc_automation_is_replaying(const struct sc_automation *a) {
    return a->state == SC_AUTOMATION_STATE_REPLAYING
        || a->state == SC_AUTOMATION_STATE_STOPPING_REPLAY;
}

/**
 * Notify that the user pressed the primary button on the device screen
 */
void
sc_automation_on_press(struct sc_automation *a,
                       const struct sc_position *position);

/**
 * Notify that the user released the primary button
 */
void
sc_automation_on_release(struct sc_automation *a,
                         const struct sc_position *position);

enum sc_automation_event_result {
    SC_AUTOMATION_EVENT_CONTINUE,
    // Headless replay complete
    SC_AUTOMATION_EVENT_EXIT_SUCCESS,
    SC_AUTOMATION_EVENT_EXIT_FAILURE,
};

/**
 * Handle an SC_EVENT_AUTOMATION_* event
 */
enum sc_automation_event_result
sc_automation_handle_event(struct sc_automation *a, const SDL_Event *event);

/**
 * Return true if the exit code must report a failure
 *
 * This is the case if a replay was requested on start (--automation-play) and
 * the last replay did not pass (or did not complete).
 */
bool
sc_automation_must_report_failure(const struct sc_automation *a);

static inline bool
sc_automation_is_event(uint32_t type) {
    return type == SC_EVENT_AUTOMATION_UPDATED
        || type == SC_EVENT_AUTOMATION_RECORDER_ENDED
        || type == SC_EVENT_AUTOMATION_PLAYER_ENDED;
}

#endif
