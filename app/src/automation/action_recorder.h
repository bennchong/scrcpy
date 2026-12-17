#ifndef SC_AUTOMATION_ACTION_RECORDER_H
#define SC_AUTOMATION_ACTION_RECORDER_H

#include "common.h"

#include <stdbool.h>
#include <libavutil/frame.h>

#include "automation/action.h"
#include "automation/screenshot.h"
#include "coords.h"
#include "trait/frame_sink.h"
#include "util/thread.h"
#include "util/tick.h"
#include "util/vecdeque.h"
#include "util/vector.h"

/**
 * Automation action recorder
 *
 * Records the clicks (taps, long presses and swipes) performed by the user in
 * the scrcpy window, and for each action, a screenshot of the expected result
 * page.
 *
 * The expected result is captured once the UI has had time to settle (after
 * a configurable delay), or immediately before the next action if it occurs
 * earlier (the screen at that moment is, by definition, the result of the
 * previous action).
 *
 * The recording is written to a directory:
 *  - script.json: the list of actions (rewritten after each action)
 *  - NNN_<type>.png: the expected result page of action NNN
 *  - NNN_before.png: the screen before action NNN (only for the first action
 *    after the recording is started or resumed)
 *
 * Threading:
 *  - the frame sink is fed by the video decoder thread;
 *  - sc_action_recorder_on_press(), _on_release() and _toggle_pause() are
 *    called from the main thread (input manager);
 *  - a dedicated thread handles the settle timer, converts the frames to
 *    images and writes the files, so that the UI is never blocked.
 */

struct sc_action_recorder_job {
    // The frame to save (owned, may be NULL if no frame was available)
    AVFrame *frame;
    char filename[SC_AUTOMATION_FILENAME_MAX];
    // If set, append this action to the script once the image is written
    bool has_action;
    struct sc_automation_action action;
};

struct sc_action_recorder_job_queue SC_VECDEQUE(struct sc_action_recorder_job);
struct sc_automation_action_vec SC_VECTOR(struct sc_automation_action);

struct sc_action_recorder;

struct sc_action_recorder_callbacks {
    // Called (from the recorder thread) once an action and its expected result
    // screenshot are written (optional)
    void (*on_action)(struct sc_action_recorder *ar,
                      const struct sc_automation_action *action,
                      void *userdata);

    // Called (from the recorder thread) once the recorder is stopped and all
    // the files are written (mandatory)
    void (*on_ended)(struct sc_action_recorder *ar, void *userdata);
};

struct sc_action_recorder {
    struct sc_frame_sink frame_sink; // frame sink trait

    const struct sc_action_recorder_callbacks *cbs;
    void *cbs_userdata;

    char *dir;
    sc_tick settle_delay;
    enum sc_screenshot_format format;

    sc_thread thread;
    sc_mutex mutex;
    sc_cond cond;

    // All fields below are protected by the mutex, unless stated otherwise

    bool stopped;

    // Latest frame received from the decoder
    AVFrame *frame;
    bool has_frame;

    // Last released action, waiting for its expected result screenshot
    bool pending;
    sc_tick pending_deadline;
    struct sc_automation_action pending_action;

    struct sc_action_recorder_job_queue queue;

    // Only accessed from the recorder thread
    struct sc_automation_action_vec actions;

    // Only accessed from the main thread
    struct {
        bool paused;
        bool need_precondition;
        bool started;
        sc_tick start_time; // time of the first action
        unsigned next_index;

        // Current gesture
        bool pressed;
        sc_tick press_time;
        struct sc_size screen_size;
        struct sc_point start;
        char precondition_screenshot[SC_AUTOMATION_FILENAME_MAX];
    } ui;
};

struct sc_action_recorder_params {
    const char *dir;
    sc_tick settle_delay;

    const struct sc_action_recorder_callbacks *cbs;
    void *cbs_userdata;
};

/**
 * Return true if the recorder is paused (main thread)
 */
static inline bool
sc_action_recorder_is_paused(const struct sc_action_recorder *ar) {
    return ar->ui.paused;
}

bool
sc_action_recorder_init(struct sc_action_recorder *ar,
                        const struct sc_action_recorder_params *params);

bool
sc_action_recorder_start(struct sc_action_recorder *ar);

/**
 * Request the recorder to stop
 *
 * If an action is waiting for its expected result screenshot, the recorder
 * thread still waits for the settle delay before capturing it.
 */
void
sc_action_recorder_stop(struct sc_action_recorder *ar);

/**
 * Wait for the recorder thread to write all the pending files
 */
void
sc_action_recorder_join(struct sc_action_recorder *ar);

/**
 * Destroy the recorder
 *
 * Must be called only once the frame producer (the video decoder) is joined.
 */
void
sc_action_recorder_destroy(struct sc_action_recorder *ar);

/**
 * Notify that the user pressed the primary button (main thread)
 */
void
sc_action_recorder_on_press(struct sc_action_recorder *ar,
                            const struct sc_position *position);

/**
 * Notify that the user released the primary button (main thread)
 */
void
sc_action_recorder_on_release(struct sc_action_recorder *ar,
                              const struct sc_position *position);

/**
 * Pause or resume the recording (main thread)
 */
void
sc_action_recorder_toggle_pause(struct sc_action_recorder *ar);

#endif
