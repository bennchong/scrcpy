#include "action_player.h"

#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "automation/file.h"
#include "control_msg.h"
#include "util/file.h"
#include "util/log.h"
#include "util/strbuf.h"

/** Downcast frame_sink to sc_action_player */
#define DOWNCAST(SINK) container_of(SINK, struct sc_action_player, frame_sink)

// Interval between two MOVE events of a replayed swipe
#define SC_AUTOMATION_SWIPE_STEP SC_TICK_FROM_MS(16)

static bool
sc_action_player_frame_sink_open(struct sc_frame_sink *sink,
                                 const AVCodecContext *ctx,
                                 const struct sc_stream_session *session) {
    (void) sink;
    (void) ctx;
    (void) session;
    return true;
}

static void
sc_action_player_frame_sink_close(struct sc_frame_sink *sink) {
    (void) sink;
}

static enum sc_sink_result
sc_action_player_frame_sink_push(struct sc_frame_sink *sink,
                                 const AVFrame *frame) {
    struct sc_action_player *ap = DOWNCAST(sink);

    sc_mutex_lock(&ap->mutex);
    av_frame_unref(ap->frame);
    int r = av_frame_ref(ap->frame, frame);
    if (!r) {
        ++ap->frame_serial;
        sc_cond_signal(&ap->cond);
    }
    sc_mutex_unlock(&ap->mutex);

    if (r) {
        LOG_OOM();
        return SC_SINK_KO;
    }

    return SC_SINK_OK;
}

// Wait until the deadline; return false if stopped
static bool
sc_action_player_wait_until(struct sc_action_player *ap, sc_tick deadline) {
    sc_mutex_lock(&ap->mutex);
    while (!ap->stopped && sc_tick_now() < deadline) {
        sc_cond_timedwait(&ap->cond, &ap->mutex, deadline);
    }
    bool ok = !ap->stopped;
    sc_mutex_unlock(&ap->mutex);
    return ok;
}

static bool
sc_action_player_wait_first_frame(struct sc_action_player *ap) {
    sc_mutex_lock(&ap->mutex);
    while (!ap->stopped && !ap->frame_serial) {
        sc_cond_wait(&ap->cond, &ap->mutex);
    }
    bool ok = !ap->stopped;
    sc_mutex_unlock(&ap->mutex);
    return ok;
}

static struct sc_size
sc_action_player_get_frame_size(struct sc_action_player *ap) {
    sc_mutex_lock(&ap->mutex);
    assert(ap->frame_serial);
    struct sc_size size = {ap->frame->width, ap->frame->height};
    sc_mutex_unlock(&ap->mutex);
    return size;
}

static bool
sc_action_player_send_touch(struct sc_action_player *ap,
                            enum android_motionevent_action action,
                            struct sc_point point, struct sc_size size) {
    struct sc_control_msg msg = {
        .type = SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT,
        .inject_touch_event = {
            .action = action,
            .pointer_id = SC_POINTER_ID_GENERIC_FINGER,
            .position = {
                .screen_size = size,
                .point = point,
            },
            .pressure = action == AMOTION_EVENT_ACTION_UP ? 0.f : 1.f,
            .action_button = 0,
            .buttons = 0,
        },
    };

    if (!sc_controller_push_msg(ap->controller, &msg)) {
        LOGW("Automation: could not inject touch event");
        return false;
    }

    return true;
}

// Return false on error or if stopped
// Random offset in [-jitter, jitter] on each axis
static void
sc_action_player_random_offset(struct sc_action_player *ap, int32_t *dx,
                               int32_t *dy) {
    uint32_t range = 2 * (uint32_t) ap->jitter + 1;
    *dx = (int32_t) (sc_rand_u32(&ap->rand) % range) - ap->jitter;
    *dy = (int32_t) (sc_rand_u32(&ap->rand) % range) - ap->jitter;
}

static bool
sc_action_player_play_gesture(struct sc_action_player *ap,
                              const struct sc_automation_action *action) {
    // The server ignores events whose frame size does not match the current
    // video size, so the positions are scaled to the current frame size
    struct sc_size size = sc_action_player_get_frame_size(ap);
    struct sc_size rec = action->screen_size;
    if ((uint64_t) size.width * rec.height
            != (uint64_t) rec.width * size.height) {
        LOGW("Automation: action %u was recorded on a %ux%u screen, the "
             "current screen is %ux%u", action->index, rec.width, rec.height,
             size.width, size.height);
    }

    struct sc_point start = sc_automation_scale_point(action->start, rec, size);
    struct sc_point end = sc_automation_scale_point(action->end, rec, size);

    if (ap->jitter) {
        // Do not replay the exact same positions on each run. A tap or a long
        // press keeps the same offset for press and release, so that it is
        // not turned into a (tiny) swipe.
        int32_t dx, dy;
        sc_action_player_random_offset(ap, &dx, &dy);
        start = sc_automation_offset_point(start, size, dx, dy);
        if (action->type == SC_AUTOMATION_ACTION_SWIPE) {
            sc_action_player_random_offset(ap, &dx, &dy);
        }
        end = sc_automation_offset_point(end, size, dx, dy);
        LOGD("Automation: action %u jittered to (%" PRIi32 ",%" PRIi32 ") -> "
             "(%" PRIi32 ",%" PRIi32 ")", action->index, start.x, start.y,
             end.x, end.y);
    }

    sc_tick t0 = sc_tick_now();
    if (!sc_action_player_send_touch(ap, AMOTION_EVENT_ACTION_DOWN, start,
                                     size)) {
        return false;
    }

    bool ok = true;
    if (action->type == SC_AUTOMATION_ACTION_SWIPE) {
        for (sc_tick t = SC_AUTOMATION_SWIPE_STEP; t < action->duration;
                t += SC_AUTOMATION_SWIPE_STEP) {
            ok = sc_action_player_wait_until(ap, t0 + t);
            if (!ok) {
                break;
            }
            struct sc_point p =
                sc_automation_interpolate(start, end, t, action->duration);
            ok = sc_action_player_send_touch(ap, AMOTION_EVENT_ACTION_MOVE, p,
                                             size);
            if (!ok) {
                break;
            }
        }
    }

    if (ok) {
        ok = sc_action_player_wait_until(ap, t0 + action->duration);
    }

    if (ok && action->type == SC_AUTOMATION_ACTION_SWIPE) {
        ok = sc_action_player_send_touch(ap, AMOTION_EVENT_ACTION_MOVE, end,
                                         size);
    }

    // Always release the finger, even if interrupted
    bool up = sc_action_player_send_touch(ap, AMOTION_EVENT_ACTION_UP, end,
                                          size);
    return ok && up;
}

// Build "<name without extension>_<suffix>.<ext>"
static bool
build_report_name(char *dst, size_t len, const char *screenshot,
                  const char *suffix, const char *ext) {
    const char *dot = strrchr(screenshot, '.');
    size_t base_len = dot ? (size_t) (dot - screenshot) : strlen(screenshot);
    int r = snprintf(dst, len, "%.*s_%s.%s", (int) base_len, screenshot,
                     suffix, ext);
    return r >= 0 && (size_t) r < len;
}

static void
sc_action_player_save_failure(struct sc_action_player *ap,
                              struct sc_automation_check *check,
                              SDL_Surface *actual, const struct sc_image *exp,
                              const uint8_t *mask, uint32_t bx, uint32_t by) {
    assert(ap->report_dir);

    const char *ext = sc_screenshot_format_extension(ap->report_format);

    char name[SC_AUTOMATION_FILENAME_MAX];
    if (!build_report_name(name, sizeof(name), check->screenshot, "actual",
                           ext)) {
        LOGW("Automation: report file name too long");
        return;
    }

    char *path = sc_file_build_path(ap->report_dir, name);
    if (!path) {
        LOG_OOM();
        return;
    }
    bool ok = sc_screenshot_save_surface(actual, ap->report_format, path);
    free(path);
    if (ok) {
        memcpy(check->actual_screenshot, name, sizeof(name));
    }

    if (!build_report_name(name, sizeof(name), check->screenshot, "diff",
                           ext)) {
        LOGW("Automation: report file name too long");
        return;
    }

    SDL_Surface *diff =
        SDL_CreateSurface(actual->w, actual->h, SDL_PIXELFORMAT_RGB24);
    if (!diff) {
        LOGE("Could not create surface: %s", SDL_GetError());
        return;
    }

    struct sc_image act = {
        .data = actual->pixels,
        .width = actual->w,
        .height = actual->h,
        .pitch = actual->pitch,
    };
    sc_image_render_diff(&act, exp->width, exp->height,
                         ap->compare_params.block_size, mask, bx, by,
                         diff->pixels, diff->pitch);

    path = sc_file_build_path(ap->report_dir, name);
    if (path) {
        ok = sc_screenshot_save_surface(diff, ap->report_format, path);
        free(path);
        if (ok) {
            memcpy(check->diff_screenshot, name, sizeof(name));
        }
    } else {
        LOG_OOM();
    }

    SDL_DestroySurface(diff);
}

// Wait for the device screen to match a screenshot
static void
sc_action_player_check(struct sc_action_player *ap,
                       struct sc_automation_check *check, sc_tick min_delay) {
    check->status = SC_AUTOMATION_CHECK_ERROR;
    check->similarity = -1;
    check->elapsed = 0;
    check->actual_screenshot[0] = '\0';
    check->diff_screenshot[0] = '\0';

    char *path = sc_file_build_path(ap->dir, check->screenshot);
    if (!path) {
        LOG_OOM();
        return;
    }
    SDL_Surface *expected = sc_screenshot_load(path);
    free(path);
    if (!expected) {
        return;
    }

    struct sc_image exp = {
        .data = expected->pixels,
        .width = expected->w,
        .height = expected->h,
        .pitch = expected->pitch,
    };

    uint32_t bx, by;
    sc_image_compare_grid(&exp, ap->compare_params.block_size, &bx, &by);
    uint8_t *mask = malloc((size_t) bx * by);
    if (!mask) {
        LOG_OOM();
        SDL_DestroySurface(expected);
        return;
    }

    SDL_Surface *actual = NULL;

    sc_tick start = sc_tick_now();
    sc_tick timeout = MAX(ap->verify_timeout, min_delay);
    sc_tick deadline = start + timeout;

    if (!sc_action_player_wait_until(ap, start + min_delay)) {
        check->status = SC_AUTOMATION_CHECK_INTERRUPTED;
        goto end;
    }

    uint64_t last_serial = 0;
    bool warned_not_comparable = false;
    for (;;) {
        sc_mutex_lock(&ap->mutex);
        while (!ap->stopped && ap->frame_serial == last_serial
                && sc_tick_now() < deadline) {
            sc_cond_timedwait(&ap->cond, &ap->mutex, deadline);
        }

        if (ap->stopped) {
            sc_mutex_unlock(&ap->mutex);
            check->status = SC_AUTOMATION_CHECK_INTERRUPTED;
            break;
        }

        if (ap->frame_serial == last_serial) {
            // Timeout, no new frame
            sc_mutex_unlock(&ap->mutex);
            check->status = actual ? SC_AUTOMATION_CHECK_FAILED
                                   : SC_AUTOMATION_CHECK_ERROR;
            break;
        }

        AVFrame *frame = av_frame_clone(ap->frame);
        last_serial = ap->frame_serial;
        sc_mutex_unlock(&ap->mutex);

        if (!frame) {
            LOG_OOM();
            break;
        }

        SDL_Surface *surface = sc_screenshot_frame_to_rgb(frame);
        av_frame_free(&frame);
        if (!surface) {
            break;
        }

        if (actual) {
            SDL_DestroySurface(actual);
        }
        actual = surface;

        struct sc_image act = {
            .data = actual->pixels,
            .width = actual->w,
            .height = actual->h,
            .pitch = actual->pitch,
        };

        struct sc_image_compare_result result;
        sc_image_compare(&exp, &act, &ap->compare_params, &result, mask);

        check->similarity = result.similarity;
        if (!result.comparable && !warned_not_comparable) {
            warned_not_comparable = true;
            LOGW("Automation: %s (%ux%u) cannot be compared with the current "
                 "screen (%ux%u): different aspect ratios", check->screenshot,
                 exp.width, exp.height, act.width, act.height);
        }

        if (result.similarity >= ap->match_threshold) {
            check->status = SC_AUTOMATION_CHECK_PASSED;
            break;
        }

        if (sc_tick_now() >= deadline) {
            check->status = SC_AUTOMATION_CHECK_FAILED;
            break;
        }
    }

    if (check->status == SC_AUTOMATION_CHECK_FAILED && ap->report_dir) {
        assert(actual);
        sc_action_player_save_failure(ap, check, actual, &exp, mask, bx, by);
    }

end:
    check->elapsed = sc_tick_now() - start;
    if (check->status == SC_AUTOMATION_CHECK_FAILED) {
        // Report the timeout rather than the measured time (which may exceed
        // it slightly)
        check->elapsed = timeout;
    }
    if (actual) {
        SDL_DestroySurface(actual);
    }
    free(mask);
    SDL_DestroySurface(expected);
}

static void
log_check(const struct sc_action_player *ap,
          const struct sc_automation_check *check) {
    const char *what = check->kind == SC_AUTOMATION_CHECK_PRECONDITION
                     ? "precondition" : "expected result";
    const char *type = sc_automation_action_type_name(check->action_type);
    int64_t ms = SC_TICK_TO_MS(check->elapsed);
    float sim = check->similarity * 100;
    float thr = ap->match_threshold * 100;

    switch (check->status) {
        case SC_AUTOMATION_CHECK_PASSED:
            LOGI("Automation: action %u (%s): %s matched (%.2f%%) after "
                 "%" PRIi64 " ms", check->action_index, type, what, sim, ms);
            break;
        case SC_AUTOMATION_CHECK_FAILED:
            LOGE("Automation: action %u (%s): %s %s NOT matched within "
                 "%" PRIi64 " ms (similarity %.2f%% < %.2f%%)",
                 check->action_index, type, what, check->screenshot, ms, sim,
                 thr);
            break;
        case SC_AUTOMATION_CHECK_ERROR:
            LOGE("Automation: action %u (%s): could not verify %s %s",
                 check->action_index, type, what, check->screenshot);
            break;
        case SC_AUTOMATION_CHECK_INTERRUPTED:
            break;
    }
}

static enum sc_automation_check_status
sc_action_player_run_check(struct sc_action_player *ap,
                           const struct sc_automation_action *action,
                           enum sc_automation_check_kind kind,
                           sc_tick min_delay) {
    struct sc_automation_check check = {
        .action_index = action->index,
        .action_type = action->type,
        .kind = kind,
    };

    const char *screenshot = kind == SC_AUTOMATION_CHECK_PRECONDITION
                           ? action->precondition_screenshot
                           : action->expected_screenshot;
    static_assert(sizeof(check.screenshot)
                    == sizeof(action->expected_screenshot),
                  "Unexpected size");
    memcpy(check.screenshot, screenshot, sizeof(check.screenshot));

    sc_action_player_check(ap, &check, min_delay);
    log_check(ap, &check);

    if (ap->cbs->on_check) {
        ap->cbs->on_check(ap, &check, ap->cbs_userdata);
    }

    if (!sc_vector_push(&ap->checks, check)) {
        LOG_OOM();
    }

    return check.status;
}

static enum sc_automation_replay_result
result_from_check_status(enum sc_automation_check_status status) {
    assert(status != SC_AUTOMATION_CHECK_PASSED);
    return status == SC_AUTOMATION_CHECK_INTERRUPTED
         ? SC_AUTOMATION_REPLAY_INTERRUPTED
         : SC_AUTOMATION_REPLAY_FAILED;
}

static void
sc_action_player_write_report(struct sc_action_player *ap,
                              enum sc_automation_replay_result result,
                              size_t played) {
    struct sc_automation_report report = {
        .result = result,
        .match_threshold = ap->match_threshold,
        .actions_total = ap->script.count,
        .actions_played = played,
        .checks = ap->checks.data,
        .check_count = ap->checks.size,
    };

    struct sc_strbuf buf;
    if (!sc_strbuf_init(&buf, 4096)) {
        LOG_OOM();
        return;
    }

    if (!sc_automation_report_to_json(&report, &buf)) {
        LOG_OOM();
        free(buf.s);
        return;
    }

    if (sc_automation_write_file(ap->report_dir, SC_AUTOMATION_REPORT_FILENAME,
                                 buf.s, buf.len)) {
        LOGI("Automation: report written to %s", ap->report_dir);
    }
    free(buf.s);
}

static bool
sc_action_player_is_stopped(struct sc_action_player *ap) {
    sc_mutex_lock(&ap->mutex);
    bool stopped = ap->stopped;
    sc_mutex_unlock(&ap->mutex);
    return stopped;
}

static int
run_action_player(void *data) {
    struct sc_action_player *ap = data;

    enum sc_automation_replay_result result = SC_AUTOMATION_REPLAY_PASSED;
    size_t played = 0;

    if (!sc_action_player_wait_first_frame(ap)) {
        result = SC_AUTOMATION_REPLAY_INTERRUPTED;
        goto end;
    }

    LOGI("Automation: replaying %" PRIu64 " action(s) from %s",
         (uint64_t) ap->script.count, ap->dir);

    for (size_t i = 0; i < ap->script.count; ++i) {
        const struct sc_automation_action *action = &ap->script.actions[i];

        if (ap->cbs->on_action) {
            ap->cbs->on_action(ap, i, ap->cbs_userdata);
        }

        if (action->precondition_screenshot[0]) {
            enum sc_automation_check_status status =
                sc_action_player_run_check(ap, action,
                                           SC_AUTOMATION_CHECK_PRECONDITION,
                                           0);
            if (status != SC_AUTOMATION_CHECK_PASSED) {
                result = result_from_check_status(status);
                break;
            }
        }

        LOGI("Automation: action %u/%" PRIu64 ": %s", action->index,
             (uint64_t) ap->script.count,
             sc_automation_action_type_name(action->type));

        if (!sc_action_player_play_gesture(ap, action)) {
            result = sc_action_player_is_stopped(ap)
                   ? SC_AUTOMATION_REPLAY_INTERRUPTED
                   : SC_AUTOMATION_REPLAY_FAILED;
            break;
        }
        ++played;

        sc_tick min_delay = sc_automation_script_min_verify_delay(&ap->script,
                                                                  i);
        if (action->expected_screenshot[0]) {
            enum sc_automation_check_status status =
                sc_action_player_run_check(ap, action,
                                           SC_AUTOMATION_CHECK_EXPECTED,
                                           min_delay);
            if (status != SC_AUTOMATION_CHECK_PASSED) {
                result = result_from_check_status(status);
                break;
            }
        } else if (!sc_action_player_wait_until(ap,
                                                sc_tick_now() + min_delay)) {
            result = SC_AUTOMATION_REPLAY_INTERRUPTED;
            break;
        }
    }

end:
    ap->result = result;

    if (ap->report_dir) {
        sc_action_player_write_report(ap, result, played);
    }

    switch (result) {
        case SC_AUTOMATION_REPLAY_PASSED:
            LOGI("Automation: replay PASSED (%" PRIu64 " action(s))",
                 (uint64_t) played);
            break;
        case SC_AUTOMATION_REPLAY_FAILED:
            LOGE("Automation: replay FAILED (%" PRIu64 "/%" PRIu64
                 " action(s) played)", (uint64_t) played,
                 (uint64_t) ap->script.count);
            break;
        case SC_AUTOMATION_REPLAY_INTERRUPTED:
            LOGW("Automation: replay interrupted (%" PRIu64 "/%" PRIu64
                 " action(s) played)", (uint64_t) played,
                 (uint64_t) ap->script.count);
            break;
    }

    ap->cbs->on_ended(ap, result, ap->cbs_userdata);

    return 0;
}

static bool
sc_action_player_load_script(struct sc_action_player *ap) {
    char *path = sc_file_build_path(ap->dir, SC_AUTOMATION_SCRIPT_FILENAME);
    if (!path) {
        LOG_OOM();
        return false;
    }

    size_t size;
    char *json = SDL_LoadFile(path, &size);
    if (!json) {
        LOGE("Automation: could not read %s: %s", path, SDL_GetError());
        free(path);
        return false;
    }

    bool ok = sc_automation_script_parse(json, size, &ap->script);
    SDL_free(json);
    if (!ok) {
        LOGE("Automation: invalid script %s", path);
        free(path);
        return false;
    }
    free(path);

    // Fail early if a screenshot is missing
    for (size_t i = 0; i < ap->script.count; ++i) {
        const struct sc_automation_action *action = &ap->script.actions[i];
        const char *names[] = {
            action->precondition_screenshot,
            action->expected_screenshot,
        };
        for (size_t j = 0; j < ARRAY_LEN(names); ++j) {
            if (names[j][0] && !sc_automation_file_exists(ap->dir, names[j])) {
                LOGE("Automation: missing screenshot %s in %s", names[j],
                     ap->dir);
                sc_automation_script_destroy(&ap->script);
                return false;
            }
        }
    }

    if (!ap->script.count) {
        LOGW("Automation: the script contains no actions");
    }

    return true;
}

bool
sc_action_player_init(struct sc_action_player *ap,
                      const struct sc_action_player_params *params) {
    assert(params->dir);
    assert(params->cbs && params->cbs->on_ended);
    assert(params->match_threshold >= 0 && params->match_threshold <= 1);

    ap->controller = NULL; // set on start
    ap->cbs = params->cbs;
    ap->cbs_userdata = params->cbs_userdata;
    ap->match_threshold = params->match_threshold;
    ap->verify_timeout = params->verify_timeout;
    ap->jitter = params->jitter;
    sc_rand_init(&ap->rand);
    ap->compare_params.block_size = SC_IMAGE_COMPARE_DEFAULT_BLOCK_SIZE;
    ap->compare_params.tolerance = SC_IMAGE_COMPARE_DEFAULT_TOLERANCE;
    ap->report_format = sc_screenshot_get_best_format();

    ap->dir = strdup(params->dir);
    if (!ap->dir) {
        LOG_OOM();
        return false;
    }

    ap->report_dir = NULL;
    if (params->report_dir) {
        if (!SDL_CreateDirectory(params->report_dir)) {
            LOGE("Automation: could not create directory %s: %s",
                 params->report_dir, SDL_GetError());
            goto error_free_dir;
        }

        ap->report_dir = strdup(params->report_dir);
        if (!ap->report_dir) {
            LOG_OOM();
            goto error_free_dir;
        }
    }

    if (!sc_action_player_load_script(ap)) {
        goto error_free_report_dir;
    }

    if (!sc_mutex_init(&ap->mutex)) {
        goto error_destroy_script;
    }

    if (!sc_cond_init(&ap->cond)) {
        goto error_mutex_destroy;
    }

    ap->frame = av_frame_alloc();
    if (!ap->frame) {
        LOG_OOM();
        goto error_cond_destroy;
    }

    ap->stopped = false;
    ap->frame_serial = 0;
    ap->result = SC_AUTOMATION_REPLAY_INTERRUPTED;
    sc_vector_init(&ap->checks);

    static const struct sc_frame_sink_ops ops = {
        .open = sc_action_player_frame_sink_open,
        .close = sc_action_player_frame_sink_close,
        .push = sc_action_player_frame_sink_push,
    };

    ap->frame_sink.ops = &ops;

    LOGI("Automation: loaded %" PRIu64 " action(s) from %s (match threshold: "
         "%.2f%%, verify timeout: %" PRIi64 " ms, jitter: %" PRIu16 " px)",
         (uint64_t) ap->script.count, ap->dir, ap->match_threshold * 100,
         (int64_t) SC_TICK_TO_MS(ap->verify_timeout), ap->jitter);

    return true;

error_cond_destroy:
    sc_cond_destroy(&ap->cond);
error_mutex_destroy:
    sc_mutex_destroy(&ap->mutex);
error_destroy_script:
    sc_automation_script_destroy(&ap->script);
error_free_report_dir:
    free(ap->report_dir);
error_free_dir:
    free(ap->dir);

    return false;
}

bool
sc_action_player_start(struct sc_action_player *ap,
                       struct sc_controller *controller) {
    assert(controller);
    ap->controller = controller;

    bool ok = sc_thread_create(&ap->thread, run_action_player,
                               "scrcpy-autoplay", ap);
    if (!ok) {
        LOGE("Could not start automation player thread");
        return false;
    }

    return true;
}

void
sc_action_player_stop(struct sc_action_player *ap) {
    sc_mutex_lock(&ap->mutex);
    ap->stopped = true;
    sc_cond_signal(&ap->cond);
    sc_mutex_unlock(&ap->mutex);
}

void
sc_action_player_join(struct sc_action_player *ap) {
    sc_thread_join(&ap->thread, NULL);
}

void
sc_action_player_destroy(struct sc_action_player *ap) {
    sc_vector_destroy(&ap->checks);
    av_frame_free(&ap->frame);
    sc_cond_destroy(&ap->cond);
    sc_mutex_destroy(&ap->mutex);
    sc_automation_script_destroy(&ap->script);
    free(ap->report_dir);
    free(ap->dir);
}

enum sc_automation_replay_result
sc_action_player_get_result(const struct sc_action_player *ap) {
    return ap->result;
}
