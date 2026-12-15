#include "action_recorder.h"

#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "util/file.h"
#include "util/log.h"
#include "util/strbuf.h"

/** Downcast frame_sink to sc_action_recorder */
#define DOWNCAST(SINK) container_of(SINK, struct sc_action_recorder, frame_sink)

#define SC_AUTOMATION_SCRIPT_TMP_FILENAME SC_AUTOMATION_SCRIPT_FILENAME ".tmp"

static bool
sc_action_recorder_frame_sink_open(struct sc_frame_sink *sink,
                                   const AVCodecContext *ctx,
                                   const struct sc_stream_session *session) {
    (void) sink;
    (void) ctx;
    (void) session;
    return true;
}

static void
sc_action_recorder_frame_sink_close(struct sc_frame_sink *sink) {
    (void) sink;
}

static enum sc_sink_result
sc_action_recorder_frame_sink_push(struct sc_frame_sink *sink,
                                   const AVFrame *frame) {
    struct sc_action_recorder *ar = DOWNCAST(sink);

    // Just keep a reference to the latest frame, the conversion is performed
    // only when a screenshot is needed
    sc_mutex_lock(&ar->mutex);
    av_frame_unref(ar->frame);
    int r = av_frame_ref(ar->frame, frame);
    ar->has_frame = r == 0;
    sc_mutex_unlock(&ar->mutex);

    if (r) {
        LOG_OOM();
        return SC_SINK_KO;
    }

    return SC_SINK_OK;
}

// Must be called with the mutex locked
static AVFrame *
sc_action_recorder_clone_frame_locked(struct sc_action_recorder *ar) {
    if (!ar->has_frame) {
        return NULL;
    }

    AVFrame *frame = av_frame_clone(ar->frame);
    if (!frame) {
        LOG_OOM();
    }
    return frame;
}

// Must be called with the mutex locked
static void
sc_action_recorder_push_job_locked(struct sc_action_recorder *ar,
                                   struct sc_action_recorder_job *job) {
    bool ok = sc_vecdeque_push(&ar->queue, *job);
    if (!ok) {
        LOG_OOM();
        if (job->frame) {
            av_frame_free(&job->frame);
        }
        return;
    }

    sc_cond_signal(&ar->cond);
}

// Capture the expected result of the pending action from the latest frame
// Must be called with the mutex locked
static void
sc_action_recorder_resolve_pending_locked(struct sc_action_recorder *ar) {
    assert(ar->pending);

    struct sc_action_recorder_job job = {
        .frame = sc_action_recorder_clone_frame_locked(ar),
        .has_action = true,
        .action = ar->pending_action,
    };
    static_assert(sizeof(job.filename)
                    == sizeof(ar->pending_action.expected_screenshot),
                  "Unexpected filename size");
    memcpy(job.filename, ar->pending_action.expected_screenshot,
           sizeof(job.filename));

    ar->pending = false;
    sc_action_recorder_push_job_locked(ar, &job);
}

static bool
sc_action_recorder_write_script(struct sc_action_recorder *ar) {
    struct sc_strbuf buf;
    if (!sc_strbuf_init(&buf, 4096)) {
        LOG_OOM();
        return false;
    }

    bool ok = sc_automation_script_to_json(ar->actions.data, ar->actions.size,
                                           ar->settle_delay, &buf);
    if (!ok) {
        LOG_OOM();
        free(buf.s);
        return false;
    }

    char *tmp_path =
        sc_file_build_path(ar->dir, SC_AUTOMATION_SCRIPT_TMP_FILENAME);
    char *path = sc_file_build_path(ar->dir, SC_AUTOMATION_SCRIPT_FILENAME);
    if (!tmp_path || !path) {
        LOG_OOM();
        goto error;
    }

    SDL_IOStream *io = SDL_IOFromFile(tmp_path, "wb");
    if (!io) {
        LOGE("Automation: could not open %s: %s", tmp_path, SDL_GetError());
        goto error;
    }

    size_t w = SDL_WriteIO(io, buf.s, buf.len);
    ok = SDL_CloseIO(io) && w == buf.len;
    if (!ok) {
        LOGE("Automation: could not write %s: %s", tmp_path, SDL_GetError());
        goto error;
    }

    // Replace the previous script (so that it is never partially written)
    if (!SDL_RenamePath(tmp_path, path)) {
        LOGE("Automation: could not rename %s: %s", tmp_path, SDL_GetError());
        goto error;
    }

    free(tmp_path);
    free(path);
    free(buf.s);
    return true;

error:
    free(tmp_path);
    free(path);
    free(buf.s);
    return false;
}

static bool
sc_action_recorder_save_frame(struct sc_action_recorder *ar,
                              const AVFrame *frame, const char *filename) {
    char *path = sc_file_build_path(ar->dir, filename);
    if (!path) {
        LOG_OOM();
        return false;
    }

    bool ok = sc_screenshot_save(frame, ar->format, path);
    if (ok) {
        LOGD("Automation: screenshot saved to %s", path);
    }
    free(path);
    return ok;
}

static void
sc_action_recorder_process_job(struct sc_action_recorder *ar,
                               struct sc_action_recorder_job *job,
                               char *failed_precondition) {
    bool ok = false;
    if (job->frame) {
        ok = sc_action_recorder_save_frame(ar, job->frame, job->filename);
        av_frame_free(&job->frame);
    } else {
        LOGW("Automation: no video frame available for %s", job->filename);
    }

    if (!job->has_action) {
        // Precondition screenshot
        if (!ok) {
            // Remember it, so that it is not referenced by the action
            memcpy(failed_precondition, job->filename,
                   SC_AUTOMATION_FILENAME_MAX);
        }
        return;
    }

    struct sc_automation_action *action = &job->action;
    if (!ok) {
        action->expected_screenshot[0] = '\0';
    }
    if (failed_precondition[0]
            && !strcmp(action->precondition_screenshot, failed_precondition)) {
        action->precondition_screenshot[0] = '\0';
        failed_precondition[0] = '\0';
    }

    if (!sc_vector_push(&ar->actions, *action)) {
        LOG_OOM();
        return;
    }

    sc_action_recorder_write_script(ar);
}

static int
run_action_recorder(void *data) {
    struct sc_action_recorder *ar = data;

    char failed_precondition[SC_AUTOMATION_FILENAME_MAX] = "";

    sc_mutex_lock(&ar->mutex);

    for (;;) {
        if (!sc_vecdeque_is_empty(&ar->queue)) {
            struct sc_action_recorder_job job = sc_vecdeque_pop(&ar->queue);
            sc_mutex_unlock(&ar->mutex);

            sc_action_recorder_process_job(ar, &job, failed_precondition);

            sc_mutex_lock(&ar->mutex);
            continue;
        }

        if (ar->pending) {
            // Even if stopped, wait for the UI to settle, so that the last
            // expected result is meaningful
            if (sc_tick_now() >= ar->pending_deadline) {
                sc_action_recorder_resolve_pending_locked(ar);
            } else {
                sc_cond_timedwait(&ar->cond, &ar->mutex, ar->pending_deadline);
            }
            continue;
        }

        if (ar->stopped) {
            break;
        }

        sc_cond_wait(&ar->cond, &ar->mutex);
    }

    sc_mutex_unlock(&ar->mutex);

    // Always write the script, even if there are no actions
    if (sc_action_recorder_write_script(ar)) {
        LOGI("Automation: %" PRIu64 " action(s) recorded to %s",
             (uint64_t) ar->actions.size, ar->dir);
    }

    return 0;
}

static bool
sc_action_recorder_prepare_dir(const char *dir) {
    if (!SDL_CreateDirectory(dir)) {
        LOGE("Automation: could not create directory %s: %s", dir,
             SDL_GetError());
        return false;
    }

    char *script = sc_file_build_path(dir, SC_AUTOMATION_SCRIPT_FILENAME);
    if (!script) {
        LOG_OOM();
        return false;
    }

    SDL_PathInfo info;
    bool exists = SDL_GetPathInfo(script, &info);
    if (exists) {
        LOGE("Automation: %s already exists, refusing to overwrite an "
             "existing recording", script);
    }
    free(script);

    return !exists;
}

bool
sc_action_recorder_init(struct sc_action_recorder *ar,
                        const struct sc_action_recorder_params *params) {
    assert(params->dir);

    if (!sc_action_recorder_prepare_dir(params->dir)) {
        return false;
    }

    ar->dir = strdup(params->dir);
    if (!ar->dir) {
        LOG_OOM();
        return false;
    }

    bool ok = sc_mutex_init(&ar->mutex);
    if (!ok) {
        goto error_free_dir;
    }

    ok = sc_cond_init(&ar->cond);
    if (!ok) {
        goto error_mutex_destroy;
    }

    ar->frame = av_frame_alloc();
    if (!ar->frame) {
        LOG_OOM();
        goto error_cond_destroy;
    }

    ar->settle_delay = params->settle_delay;
    ar->format = sc_screenshot_get_best_format();
    ar->stopped = false;
    ar->has_frame = false;
    ar->pending = false;
    ar->pending_deadline = 0;
    sc_vecdeque_init(&ar->queue);
    sc_vector_init(&ar->actions);

    ar->ui.paused = false;
    ar->ui.need_precondition = true;
    ar->ui.started = false;
    ar->ui.start_time = 0;
    ar->ui.next_index = 1;
    ar->ui.pressed = false;
    ar->ui.precondition_screenshot[0] = '\0';

    static const struct sc_frame_sink_ops ops = {
        .open = sc_action_recorder_frame_sink_open,
        .close = sc_action_recorder_frame_sink_close,
        .push = sc_action_recorder_frame_sink_push,
    };

    ar->frame_sink.ops = &ops;

    const char *ext = sc_screenshot_format_extension(ar->format);
    LOGI("Automation: recording clicks to %s (screenshots: %s, settle delay: "
         "%" PRIi64 " ms)", ar->dir, ext,
         (int64_t) SC_TICK_TO_MS(ar->settle_delay));

    return true;

error_cond_destroy:
    sc_cond_destroy(&ar->cond);
error_mutex_destroy:
    sc_mutex_destroy(&ar->mutex);
error_free_dir:
    free(ar->dir);

    return false;
}

bool
sc_action_recorder_start(struct sc_action_recorder *ar) {
    bool ok = sc_thread_create(&ar->thread, run_action_recorder,
                               "scrcpy-autorec", ar);
    if (!ok) {
        LOGE("Could not start automation recorder thread");
        return false;
    }

    return true;
}

void
sc_action_recorder_stop(struct sc_action_recorder *ar) {
    sc_mutex_lock(&ar->mutex);
    ar->stopped = true;
    if (ar->pending) {
        LOGI("Automation: waiting for the last expected result...");
    }
    sc_cond_signal(&ar->cond);
    sc_mutex_unlock(&ar->mutex);
}

void
sc_action_recorder_join(struct sc_action_recorder *ar) {
    sc_thread_join(&ar->thread, NULL);
}

void
sc_action_recorder_destroy(struct sc_action_recorder *ar) {
    while (!sc_vecdeque_is_empty(&ar->queue)) {
        struct sc_action_recorder_job *job = sc_vecdeque_popref(&ar->queue);
        if (job->frame) {
            av_frame_free(&job->frame);
        }
    }
    sc_vecdeque_destroy(&ar->queue);
    sc_vector_destroy(&ar->actions);
    av_frame_free(&ar->frame);
    sc_cond_destroy(&ar->cond);
    sc_mutex_destroy(&ar->mutex);
    free(ar->dir);
}

void
sc_action_recorder_on_press(struct sc_action_recorder *ar,
                            const struct sc_position *position) {
    if (ar->ui.paused) {
        return;
    }

    struct sc_size size = position->screen_size;
    struct sc_point point = position->point;
    if (!size.width || !size.height) {
        // No absolute position (should not happen, the recorder is only used
        // with an absolute mouse)
        return;
    }

    if (point.x < 0 || point.y < 0 || point.x >= size.width
            || point.y >= size.height) {
        // Outside the device screen (e.g. on the black borders)
        return;
    }

    sc_tick now = sc_tick_now();
    if (!ar->ui.started) {
        ar->ui.started = true;
        ar->ui.start_time = now;
    }

    unsigned index = ar->ui.next_index;
    const char *ext = sc_screenshot_format_extension(ar->format);

    sc_mutex_lock(&ar->mutex);

    if (ar->pending) {
        // The previous action is not resolved yet: the current screen is its
        // result, by definition
        sc_action_recorder_resolve_pending_locked(ar);
    }

    ar->ui.precondition_screenshot[0] = '\0';
    if (ar->ui.need_precondition) {
        struct sc_action_recorder_job job = {
            .frame = sc_action_recorder_clone_frame_locked(ar),
            .has_action = false,
        };
        bool ok = sc_automation_screenshot_name(job.filename,
                                                sizeof(job.filename), index,
                                                "before", ext);
        assert(ok);
        (void) ok;

        memcpy(ar->ui.precondition_screenshot, job.filename,
               sizeof(job.filename));
        ar->ui.need_precondition = false;
        sc_action_recorder_push_job_locked(ar, &job);
    }

    sc_mutex_unlock(&ar->mutex);

    ar->ui.pressed = true;
    ar->ui.press_time = now;
    ar->ui.screen_size = size;
    ar->ui.start = point;
}

void
sc_action_recorder_on_release(struct sc_action_recorder *ar,
                              const struct sc_position *position) {
    if (!ar->ui.pressed) {
        return;
    }

    ar->ui.pressed = false;

    sc_tick now = sc_tick_now();
    assert(ar->ui.started);

    struct sc_size size = ar->ui.screen_size;
    struct sc_point end = position->point;
    if (position->screen_size.width != size.width
            || position->screen_size.height != size.height) {
        // The frame size changed during the gesture (e.g. rotation), the end
        // position is not comparable: consider the gesture static
        end = ar->ui.start;
    } else {
        // The pointer may have been released outside the device screen
        end.x = CLAMP(end.x, 0, (int32_t) size.width - 1);
        end.y = CLAMP(end.y, 0, (int32_t) size.height - 1);
    }

    struct sc_automation_action action = {
        .index = ar->ui.next_index++,
        .time = ar->ui.press_time - ar->ui.start_time,
        .duration = now - ar->ui.press_time,
        .screen_size = ar->ui.screen_size,
        .start = ar->ui.start,
        .end = end,
    };
    action.type = sc_automation_classify_gesture(action.screen_size,
                                                 action.start, action.end,
                                                 action.duration);

    memcpy(action.precondition_screenshot, ar->ui.precondition_screenshot,
           sizeof(action.precondition_screenshot));

    const char *type = sc_automation_action_type_name(action.type);
    const char *ext = sc_screenshot_format_extension(ar->format);
    bool ok = sc_automation_screenshot_name(action.expected_screenshot,
                                            sizeof(action.expected_screenshot),
                                            action.index, type, ext);
    assert(ok);
    (void) ok;

    LOGI("Automation: action %u: %s (%" PRIi32 ",%" PRIi32 ")"
         " -> (%" PRIi32 ",%" PRIi32 ") in %" PRIi64 " ms",
         action.index, type, action.start.x, action.start.y, action.end.x,
         action.end.y, (int64_t) SC_TICK_TO_MS(action.duration));

    sc_mutex_lock(&ar->mutex);
    if (ar->pending) {
        // Should not happen (resolved on press), but never lose an action
        sc_action_recorder_resolve_pending_locked(ar);
    }
    ar->pending = true;
    ar->pending_action = action;
    ar->pending_deadline = now + ar->settle_delay;
    sc_cond_signal(&ar->cond);
    sc_mutex_unlock(&ar->mutex);
}

void
sc_action_recorder_toggle_pause(struct sc_action_recorder *ar) {
    ar->ui.paused = !ar->ui.paused;
    if (ar->ui.paused) {
        // Any gesture in progress is dropped
        ar->ui.pressed = false;
        LOGI("Automation: recording paused");
    } else {
        // The screen may have changed while paused: capture it before the next
        // action
        ar->ui.need_precondition = true;
        LOGI("Automation: recording resumed");
    }
}
