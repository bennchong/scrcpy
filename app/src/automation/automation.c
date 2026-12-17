#include "automation.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "automation/file.h"
#include "util/file.h"
#include "util/log.h"

/** Downcast frame_sink to sc_automation */
#define DOWNCAST(SINK) container_of(SINK, struct sc_automation, frame_sink)

#define SC_AUTOMATION_REPORT_SUBDIR "report"
#define SC_AUTOMATION_RECORDING_PREFIX "rec-"

static bool
sc_automation_frame_sink_open(struct sc_frame_sink *sink,
                              const AVCodecContext *ctx,
                              const struct sc_stream_session *session) {
    (void) sink;
    (void) ctx;
    (void) session;
    return true;
}

static void
sc_automation_frame_sink_close(struct sc_frame_sink *sink) {
    (void) sink;
}

static enum sc_sink_result
sc_automation_frame_sink_push(struct sc_frame_sink *sink,
                              const AVFrame *frame) {
    struct sc_automation *a = DOWNCAST(sink);

    enum sc_sink_result result = SC_SINK_OK;

    sc_mutex_lock(&a->sink_mutex);
    av_frame_unref(a->last_frame);
    int r = av_frame_ref(a->last_frame, frame);
    a->has_last_frame = !r;
    if (a->sink) {
        result = a->sink->ops->push(a->sink, frame);
    }
    sc_mutex_unlock(&a->sink_mutex);

    if (r) {
        LOG_OOM();
        return SC_SINK_KO;
    }

    return result;
}

// Forward the frames to the given sink, starting with the latest frame
static void
sc_automation_attach(struct sc_automation *a, struct sc_frame_sink *sink) {
    sc_mutex_lock(&a->sink_mutex);
    assert(!a->sink);
    a->sink = sink;
    if (a->has_last_frame) {
        enum sc_sink_result r = sink->ops->push(sink, a->last_frame);
        (void) r; // a failure is logged by the sink
    }
    sc_mutex_unlock(&a->sink_mutex);
}

static void
sc_automation_detach(struct sc_automation *a) {
    sc_mutex_lock(&a->sink_mutex);
    a->sink = NULL;
    sc_mutex_unlock(&a->sink_mutex);
}

// Must be called with a->mutex locked
static void
sc_automation_notify_locked(struct sc_automation *a) {
    if (!a->shared.update_pending) {
        a->shared.update_pending = sc_push_event(SC_EVENT_AUTOMATION_UPDATED);
    }
}

static void
sc_automation_notify(struct sc_automation *a) {
    sc_mutex_lock(&a->mutex);
    sc_automation_notify_locked(a);
    sc_mutex_unlock(&a->mutex);
}

static void
sc_automation_push_row(struct sc_automation *a,
                       const struct sc_automation_row *row) {
    sc_mutex_lock(&a->mutex);
    if (!sc_vector_push(&a->shared.rows, *row)) {
        LOG_OOM();
    }
    sc_automation_notify_locked(a);
    sc_mutex_unlock(&a->mutex);
}

static void
sc_automation_clear_rows(struct sc_automation *a) {
    sc_mutex_lock(&a->mutex);
    sc_vector_clear(&a->shared.rows);
    a->shared.replay_position = 0;
    a->shared.replay_result = SC_AUTOMATION_REPLAY_INTERRUPTED;
    sc_mutex_unlock(&a->mutex);
    a->panel.results_scroll = 0;
}

static void
sc_automation_set_message(struct sc_automation *a, const char *message) {
    snprintf(a->message, sizeof(a->message), "%s", message);
}

static bool
sc_automation_set_session_dir(struct sc_automation *a, const char *dir) {
    char *copy = strdup(dir);
    if (!copy) {
        LOG_OOM();
        return false;
    }
    free(a->session_dir);
    a->session_dir = copy;
    return true;
}

/* Recorder callbacks (recorder thread) */

static void
sc_automation_on_recorded_action(struct sc_action_recorder *ar,
                                 const struct sc_automation_action *action,
                                 void *userdata) {
    (void) ar;
    struct sc_automation *a = userdata;

    struct sc_automation_row row = {
        .action_index = action->index,
        .type = action->type,
        .kind = SC_AUTOMATION_ROW_RECORDED,
        .status = SC_AUTOMATION_CHECK_PASSED,
        .similarity = -1,
    };
    sc_automation_push_row(a, &row);
}

static void
sc_automation_on_recorder_ended(struct sc_action_recorder *ar,
                                void *userdata) {
    (void) ar;
    (void) userdata;
    sc_push_event(SC_EVENT_AUTOMATION_RECORDER_ENDED);
}

static const struct sc_action_recorder_callbacks recorder_cbs = {
    .on_action = sc_automation_on_recorded_action,
    .on_ended = sc_automation_on_recorder_ended,
};

/* Player callbacks (player thread) */

static void
sc_automation_on_replay_action(struct sc_action_player *ap, size_t i,
                               void *userdata) {
    (void) ap;
    struct sc_automation *a = userdata;

    sc_mutex_lock(&a->mutex);
    a->shared.replay_position = i;
    sc_automation_notify_locked(a);
    sc_mutex_unlock(&a->mutex);
}

static void
sc_automation_on_replay_check(struct sc_action_player *ap,
                              const struct sc_automation_check *check,
                              void *userdata) {
    (void) ap;
    struct sc_automation *a = userdata;

    if (check->status == SC_AUTOMATION_CHECK_INTERRUPTED) {
        // Not a result
        return;
    }

    struct sc_automation_row row = {
        .action_index = check->action_index,
        .type = check->action_type,
        .kind = check->kind == SC_AUTOMATION_CHECK_PRECONDITION
              ? SC_AUTOMATION_ROW_PRECONDITION
              : SC_AUTOMATION_ROW_EXPECTED,
        .status = check->status,
        .similarity = check->similarity,
    };
    sc_automation_push_row(a, &row);
}

static void
sc_automation_on_replay_ended(struct sc_action_player *ap,
                              enum sc_automation_replay_result result,
                              void *userdata) {
    (void) ap;
    struct sc_automation *a = userdata;

    sc_mutex_lock(&a->mutex);
    a->shared.replay_result = result;
    sc_mutex_unlock(&a->mutex);

    sc_push_event(SC_EVENT_AUTOMATION_PLAYER_ENDED);
}

static const struct sc_action_player_callbacks player_cbs = {
    .on_action = sc_automation_on_replay_action,
    .on_check = sc_automation_on_replay_check,
    .on_ended = sc_automation_on_replay_ended,
};

/* Recorder lifecycle (main thread) */

static bool
sc_automation_create_recorder(struct sc_automation *a, const char *dir) {
    assert(!a->recorder && !a->player);

    struct sc_action_recorder *ar = malloc(sizeof(*ar));
    if (!ar) {
        LOG_OOM();
        return false;
    }

    struct sc_action_recorder_params params = {
        .dir = dir,
        .settle_delay = a->settle_delay,
        .cbs = &recorder_cbs,
        .cbs_userdata = a,
    };
    if (!sc_action_recorder_init(ar, &params)) {
        free(ar);
        return false;
    }

    a->recorder = ar;
    return true;
}

static void
sc_automation_release_recorder(struct sc_automation *a, bool running) {
    assert(a->recorder);
    if (running) {
        sc_action_recorder_join(a->recorder);
        sc_automation_detach(a);
    }
    sc_action_recorder_destroy(a->recorder);
    free(a->recorder);
    a->recorder = NULL;
}

static bool
sc_automation_start_recorder(struct sc_automation *a) {
    assert(a->recorder);
    assert(a->state == SC_AUTOMATION_STATE_IDLE);

    sc_automation_clear_rows(a);

    if (!sc_action_recorder_start(a->recorder)) {
        sc_automation_release_recorder(a, false);
        return false;
    }

    sc_automation_attach(a, &a->recorder->frame_sink);
    a->state = SC_AUTOMATION_STATE_RECORDING;
    a->outcome = SC_AUTOMATION_OUTCOME_NONE;
    a->message[0] = '\0';
    return true;
}

/* Player lifecycle (main thread) */

static bool
sc_automation_create_player(struct sc_automation *a, const char *dir,
                            const char *report_dir) {
    assert(!a->recorder && !a->player);

    struct sc_action_player *ap = malloc(sizeof(*ap));
    if (!ap) {
        LOG_OOM();
        return false;
    }

    struct sc_action_player_params params = {
        .dir = dir,
        .report_dir = report_dir,
        .match_threshold = a->match_threshold,
        .verify_timeout = a->verify_timeout,
        .jitter = a->jitter,
        .cbs = &player_cbs,
        .cbs_userdata = a,
    };
    if (!sc_action_player_init(ap, &params)) {
        free(ap);
        return false;
    }

    a->player = ap;
    return true;
}

static void
sc_automation_release_player(struct sc_automation *a, bool running) {
    assert(a->player);
    if (running) {
        sc_action_player_join(a->player);
        sc_automation_detach(a);
    }
    sc_action_player_destroy(a->player);
    free(a->player);
    a->player = NULL;
}

static bool
sc_automation_start_player(struct sc_automation *a) {
    assert(a->player);
    assert(a->controller);
    assert(a->state == SC_AUTOMATION_STATE_IDLE);

    sc_automation_clear_rows(a);
    a->replay_total = a->player->script.count;

    if (!sc_action_player_start(a->player, a->controller)) {
        sc_automation_release_player(a, false);
        return false;
    }

    sc_automation_attach(a, &a->player->frame_sink);
    a->state = SC_AUTOMATION_STATE_REPLAYING;
    a->outcome = SC_AUTOMATION_OUTCOME_NONE;
    a->message[0] = '\0';
    return true;
}

/* Paths */

// Remove trailing separators and leading "./", in place
static void
sc_automation_normalize_path(char *path) {
    while (path[0] == '.' && (path[1] == '/' || path[1] == '\\')) {
        size_t len = strlen(path);
        memmove(path, path + 2, len - 1);
    }

    size_t len = strlen(path);
    while (len > 1 && (path[len - 1] == '/' || path[len - 1] == '\\')) {
        path[--len] = '\0';
    }
}

static char *
sc_automation_join(const char *dir, const char *name) {
    if (!strcmp(dir, ".")) {
        char *s = strdup(name);
        if (!s) {
            LOG_OOM();
        }
        return s;
    }
    char *path = sc_file_build_path(dir, name);
    if (!path) {
        LOG_OOM();
    }
    return path;
}

static const char *
sc_automation_basename(const char *path) {
    const char *name = path;
    for (const char *p = path; *p; ++p) {
        if ((*p == '/' || *p == '\\') && p[1]) {
            name = p + 1;
        }
    }
    return name;
}

static bool
sc_automation_path_exists(const char *path) {
    return SDL_GetPathInfo(path, NULL);
}

static bool
sc_automation_is_recording_dir(const char *path) {
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info) || info.type != SDL_PATHTYPE_DIRECTORY) {
        return false;
    }
    return sc_automation_file_exists(path, SC_AUTOMATION_SCRIPT_FILENAME);
}

/* Entries */

static void
sc_automation_clear_entries(struct sc_automation *a) {
    for (size_t i = 0; i < a->entries.size; ++i) {
        free(a->entries.data[i].path);
    }
    sc_vector_clear(&a->entries);
}

static bool
sc_automation_has_entry(struct sc_automation *a, const char *path) {
    for (size_t i = 0; i < a->entries.size; ++i) {
        if (!strcmp(a->entries.data[i].path, path)) {
            return true;
        }
    }
    return false;
}

// Take ownership of path
static void
sc_automation_add_entry(struct sc_automation *a, char *path) {
    sc_automation_normalize_path(path);
    if (sc_automation_has_entry(a, path)) {
        free(path);
        return;
    }

    struct sc_automation_entry entry = {
        .path = path,
        .name = sc_automation_basename(path),
    };
    if (!sc_vector_push(&a->entries, entry)) {
        LOG_OOM();
        free(path);
    }
}

static SDL_EnumerationResult SDLCALL
sc_automation_enumerate_cb(void *userdata, const char *dirname,
                           const char *fname) {
    (void) dirname;
    struct sc_automation *a = userdata;

    char *path = sc_automation_join(a->workspace, fname);
    if (!path) {
        return SDL_ENUM_FAILURE;
    }

    if (sc_automation_is_recording_dir(path)) {
        sc_automation_add_entry(a, path);
    } else {
        free(path);
    }

    return SDL_ENUM_CONTINUE;
}

static int
sc_automation_compare_entries(const void *lhs, const void *rhs) {
    const struct sc_automation_entry *e1 = lhs;
    const struct sc_automation_entry *e2 = rhs;
    // Most recent first (recordings are named by date)
    return strcmp(e2->name, e1->name);
}

static void
sc_automation_add_known_entry(struct sc_automation *a, const char *dir) {
    if (dir && sc_automation_is_recording_dir(dir)) {
        char *path = strdup(dir);
        if (!path) {
            LOG_OOM();
            return;
        }
        sc_automation_add_entry(a, path);
    }
}

void
sc_automation_refresh_entries(struct sc_automation *a) {
    sc_automation_clear_entries(a);

    if (sc_automation_path_exists(a->workspace)) {
        if (!SDL_EnumerateDirectory(a->workspace, sc_automation_enumerate_cb,
                                    a)) {
            LOGW("Automation: could not list %s: %s", a->workspace,
                 SDL_GetError());
        }
    }

    if (a->entries.size) {
        qsort(a->entries.data, a->entries.size, sizeof(*a->entries.data),
              sc_automation_compare_entries);
    }

    // Recordings outside the workspace (from the command line)
    sc_automation_add_known_entry(a, a->session_dir);
    sc_automation_add_known_entry(a, a->selected);

    if (a->panel.recordings_scroll >= a->entries.size) {
        a->panel.recordings_scroll = 0;
    }
}

static void
sc_automation_select_path(struct sc_automation *a, const char *path) {
    char *copy = strdup(path);
    if (!copy) {
        LOG_OOM();
        return;
    }
    sc_automation_normalize_path(copy);
    free(a->selected);
    a->selected = copy;
}

void
sc_automation_select(struct sc_automation *a, size_t index) {
    if (index < a->entries.size) {
        sc_automation_select_path(a, a->entries.data[index].path);
    }
}

/* Reports */

static SDL_EnumerationResult SDLCALL
sc_automation_clean_report_cb(void *userdata, const char *dirname,
                              const char *fname) {
    (void) dirname;
    const char *dir = userdata;

    bool is_report_file = !strcmp(fname, SC_AUTOMATION_REPORT_FILENAME)
                       || strstr(fname, "_actual.")
                       || strstr(fname, "_diff.");
    if (is_report_file) {
        char *path = sc_file_build_path(dir, fname);
        if (path) {
            if (!SDL_RemovePath(path)) {
                LOGW("Automation: could not remove %s: %s", path,
                     SDL_GetError());
            }
            free(path);
        }
    }

    return SDL_ENUM_CONTINUE;
}

// Return the report directory to use for a replay of the given recording
// (allocated, or NULL if none), and remove the files of a previous report
static bool
sc_automation_prepare_report_dir(struct sc_automation *a, const char *dir,
                                 char **report_dir) {
    if (a->report_dir) {
        *report_dir = strdup(a->report_dir);
        if (!*report_dir) {
            LOG_OOM();
            return false;
        }
        return true;
    }

    if (a->headless) {
        // No report unless requested
        *report_dir = NULL;
        return true;
    }

    char *path = sc_file_build_path(dir, SC_AUTOMATION_REPORT_SUBDIR);
    if (!path) {
        LOG_OOM();
        return false;
    }

    if (sc_automation_path_exists(path)) {
        // This directory is managed by scrcpy: remove the stale files
        SDL_EnumerateDirectory(path, sc_automation_clean_report_cb, path);
    }

    *report_dir = path;
    return true;
}

/* Public API */

bool
sc_automation_init(struct sc_automation *a,
                   const struct sc_automation_params *params) {
    assert(!(params->record_dir && params->play_dir));
    assert(!params->headless || params->play_dir);
    assert(params->match_threshold >= 0 && params->match_threshold <= 1);

    memset(a, 0, sizeof(*a));

    a->settle_delay = params->settle_delay;
    a->match_threshold = params->match_threshold;
    a->verify_timeout = params->verify_timeout;
    a->jitter = params->jitter;
    a->headless = params->headless;
    a->can_record = params->can_record;
    a->replay_requested = !!params->play_dir;
    a->state = SC_AUTOMATION_STATE_IDLE;
    a->outcome = SC_AUTOMATION_OUTCOME_NONE;
    a->panel.hover.type = SC_AUTOMATION_PANEL_ITEM_NONE;
    a->panel.x = -1;
    a->panel.y = -1;
    sc_vector_init(&a->shared.rows);
    sc_vector_init(&a->entries);

    const char *workspace = params->workspace ? params->workspace : ".";
    a->workspace = strdup(workspace);
    if (!a->workspace) {
        LOG_OOM();
        return false;
    }
    sc_automation_normalize_path(a->workspace);

    if (params->report_dir) {
        a->report_dir = strdup(params->report_dir);
        if (!a->report_dir) {
            LOG_OOM();
            goto error_free_workspace;
        }
    }

    if (!sc_mutex_init(&a->sink_mutex)) {
        goto error_free_report_dir;
    }

    if (!sc_mutex_init(&a->mutex)) {
        goto error_destroy_sink_mutex;
    }

    a->last_frame = av_frame_alloc();
    if (!a->last_frame) {
        LOG_OOM();
        goto error_destroy_mutex;
    }

    if (params->record_dir) {
        if (!sc_automation_set_session_dir(a, params->record_dir)) {
            goto error_free_frame;
        }
        if (!sc_automation_create_recorder(a, params->record_dir)) {
            goto error_free_frame;
        }
    } else if (params->play_dir) {
        if (!sc_automation_set_session_dir(a, params->play_dir)) {
            goto error_free_frame;
        }
        sc_automation_select_path(a, params->play_dir);

        char *report_dir;
        if (!sc_automation_prepare_report_dir(a, params->play_dir,
                                              &report_dir)) {
            goto error_free_frame;
        }
        bool ok = sc_automation_create_player(a, params->play_dir, report_dir);
        free(report_dir);
        if (!ok) {
            goto error_free_frame;
        }
    }

    if (!a->headless) {
        sc_automation_refresh_entries(a);
        if (!a->selected && a->entries.size) {
            sc_automation_select(a, 0);
        }
    }

    static const struct sc_frame_sink_ops ops = {
        .open = sc_automation_frame_sink_open,
        .close = sc_automation_frame_sink_close,
        .push = sc_automation_frame_sink_push,
    };

    a->frame_sink.ops = &ops;

    return true;

error_free_frame:
    sc_automation_clear_entries(a);
    sc_vector_destroy(&a->entries);
    free(a->selected);
    free(a->session_dir);
    av_frame_free(&a->last_frame);
error_destroy_mutex:
    sc_mutex_destroy(&a->mutex);
error_destroy_sink_mutex:
    sc_mutex_destroy(&a->sink_mutex);
error_free_report_dir:
    free(a->report_dir);
error_free_workspace:
    free(a->workspace);
    sc_vector_destroy(&a->shared.rows);

    return false;
}

bool
sc_automation_start(struct sc_automation *a, struct sc_controller *controller) {
    assert(controller);
    a->controller = controller;
    a->started = true;

    if (a->recorder) {
        return sc_automation_start_recorder(a);
    }

    if (a->player) {
        return sc_automation_start_player(a);
    }

    return true;
}

void
sc_automation_stop(struct sc_automation *a) {
    if (a->recorder) {
        bool running = a->state == SC_AUTOMATION_STATE_RECORDING
                    || a->state == SC_AUTOMATION_STATE_STOPPING_RECORDING;
        if (running) {
            sc_action_recorder_stop(a->recorder);
        }
        sc_automation_release_recorder(a, running);
    }

    if (a->player) {
        bool running = a->state == SC_AUTOMATION_STATE_REPLAYING
                    || a->state == SC_AUTOMATION_STATE_STOPPING_REPLAY;
        if (running) {
            sc_action_player_stop(a->player);
        }
        sc_automation_release_player(a, running);
    }

    a->state = SC_AUTOMATION_STATE_IDLE;
}

void
sc_automation_destroy(struct sc_automation *a) {
    assert(!a->recorder && !a->player);

    sc_automation_clear_entries(a);
    sc_vector_destroy(&a->entries);
    sc_vector_destroy(&a->shared.rows);
    av_frame_free(&a->last_frame);
    sc_mutex_destroy(&a->mutex);
    sc_mutex_destroy(&a->sink_mutex);
    free(a->selected);
    free(a->session_dir);
    free(a->report_dir);
    free(a->workspace);
}

// Build a new directory name in the workspace, based on the current date
static char *
sc_automation_new_recording_path(struct sc_automation *a) {
    SDL_Time now;
    SDL_DateTime dt;
    if (!SDL_GetCurrentTime(&now) || !SDL_TimeToDateTime(now, &dt, true)) {
        LOGE("Automation: could not get the current time: %s",
             SDL_GetError());
        return NULL;
    }

    char base[64];
    int r = snprintf(base, sizeof(base),
                     SC_AUTOMATION_RECORDING_PREFIX "%04d%02d%02d-%02d%02d%02d",
                     dt.year, dt.month, dt.day, dt.hour, dt.minute,
                     dt.second);
    assert(r > 0 && (size_t) r < sizeof(base));
    (void) r;

    for (unsigned i = 1; i < 100; ++i) {
        char name[80];
        if (i == 1) {
            snprintf(name, sizeof(name), "%s", base);
        } else {
            snprintf(name, sizeof(name), "%s-%u", base, i);
        }

        char *path = sc_automation_join(a->workspace, name);
        if (!path) {
            return NULL;
        }
        if (!sc_automation_path_exists(path)) {
            return path;
        }
        free(path);
    }

    LOGE("Automation: could not find a free directory name in %s",
         a->workspace);
    return NULL;
}

bool
sc_automation_record(struct sc_automation *a) {
    if (a->state != SC_AUTOMATION_STATE_IDLE || !a->started) {
        return false;
    }

    if (!a->can_record) {
        sc_automation_set_message(a, "Recording needs --mouse=sdk");
        sc_automation_notify(a);
        return false;
    }

    char *path = sc_automation_new_recording_path(a);
    if (!path) {
        sc_automation_set_message(a, "Error: see the log");
        sc_automation_notify(a);
        return false;
    }

    bool ok = sc_automation_set_session_dir(a, path)
           && sc_automation_create_recorder(a, path)
           && sc_automation_start_recorder(a);
    free(path);

    if (!ok) {
        sc_automation_set_message(a, "Could not record: see the log");
    }

    sc_automation_notify(a);
    return ok;
}

bool
sc_automation_play(struct sc_automation *a) {
    if (a->state != SC_AUTOMATION_STATE_IDLE || !a->started || !a->selected) {
        return false;
    }

    // The selected string may be replaced by sc_automation_set_session_dir()
    char *dir = strdup(a->selected);
    if (!dir) {
        LOG_OOM();
        return false;
    }

    char *report_dir = NULL;
    bool ok = sc_automation_set_session_dir(a, dir)
           && sc_automation_prepare_report_dir(a, dir, &report_dir)
           && sc_automation_create_player(a, dir, report_dir)
           && sc_automation_start_player(a);
    free(report_dir);
    free(dir);

    if (!ok) {
        sc_automation_set_message(a, "Could not replay: see the log");
    }

    sc_automation_notify(a);
    return ok;
}

void
sc_automation_stop_session(struct sc_automation *a) {
    switch (a->state) {
        case SC_AUTOMATION_STATE_RECORDING:
            assert(a->recorder);
            sc_action_recorder_stop(a->recorder);
            a->state = SC_AUTOMATION_STATE_STOPPING_RECORDING;
            break;
        case SC_AUTOMATION_STATE_REPLAYING:
            assert(a->player);
            sc_action_player_stop(a->player);
            a->state = SC_AUTOMATION_STATE_STOPPING_REPLAY;
            break;
        default:
            return;
    }

    sc_automation_notify(a);
}

void
sc_automation_toggle_pause(struct sc_automation *a) {
    if (a->state == SC_AUTOMATION_STATE_RECORDING) {
        sc_action_recorder_toggle_pause(a->recorder);
        sc_automation_notify(a);
    }
}

void
sc_automation_on_press(struct sc_automation *a,
                       const struct sc_position *position) {
    if (a->state == SC_AUTOMATION_STATE_RECORDING) {
        sc_action_recorder_on_press(a->recorder, position);
    }
}

void
sc_automation_on_release(struct sc_automation *a,
                         const struct sc_position *position) {
    if (a->state == SC_AUTOMATION_STATE_RECORDING) {
        sc_action_recorder_on_release(a->recorder, position);
    }
}

static void
sc_automation_finish_recording(struct sc_automation *a) {
    assert(a->recorder);
    // The recorder thread has ended (or is about to)
    sc_automation_release_recorder(a, true);
    a->state = SC_AUTOMATION_STATE_IDLE;
    a->outcome = SC_AUTOMATION_OUTCOME_RECORDED;

    if (!a->headless) {
        // Select the new recording, so that it can be replayed immediately
        if (a->session_dir && sc_automation_is_recording_dir(a->session_dir)) {
            sc_automation_select_path(a, a->session_dir);
        }
        sc_automation_refresh_entries(a);
    }
}

static void
sc_automation_finish_replay(struct sc_automation *a) {
    assert(a->player);
    sc_automation_release_player(a, true);
    a->state = SC_AUTOMATION_STATE_IDLE;
    a->outcome = SC_AUTOMATION_OUTCOME_REPLAYED;

    sc_mutex_lock(&a->mutex);
    a->last_replay_result = a->shared.replay_result;
    sc_mutex_unlock(&a->mutex);
    a->replayed = true;
}

enum sc_automation_event_result
sc_automation_handle_event(struct sc_automation *a, const SDL_Event *event) {
    switch (event->type) {
        case SC_EVENT_AUTOMATION_UPDATED:
            sc_mutex_lock(&a->mutex);
            a->shared.update_pending = false;
            sc_mutex_unlock(&a->mutex);
            break;
        case SC_EVENT_AUTOMATION_RECORDER_ENDED:
            if (a->recorder && (a->state == SC_AUTOMATION_STATE_RECORDING
                    || a->state == SC_AUTOMATION_STATE_STOPPING_RECORDING)) {
                sc_automation_finish_recording(a);
            }
            break;
        case SC_EVENT_AUTOMATION_PLAYER_ENDED:
            if (a->player && sc_automation_is_replaying(a)) {
                sc_automation_finish_replay(a);
                if (a->headless) {
                    return a->last_replay_result == SC_AUTOMATION_REPLAY_PASSED
                         ? SC_AUTOMATION_EVENT_EXIT_SUCCESS
                         : SC_AUTOMATION_EVENT_EXIT_FAILURE;
                }
            }
            break;
        default:
            assert(!"Unexpected event");
    }

    return SC_AUTOMATION_EVENT_CONTINUE;
}

bool
sc_automation_must_report_failure(const struct sc_automation *a) {
    if (!a->replay_requested) {
        return false;
    }

    return !a->replayed || a->last_replay_result != SC_AUTOMATION_REPLAY_PASSED;
}
