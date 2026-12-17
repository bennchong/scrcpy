#include "panel.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "util/log.h"

#define SC_PANEL_FONT_SIZE SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE

struct sc_panel_color {
    uint8_t r, g, b;
};

// Dark theme
static const struct sc_panel_color COLOR_BG = {0x1c, 0x1d, 0x22};
static const struct sc_panel_color COLOR_SEPARATOR = {0x3a, 0x3d, 0x46};
static const struct sc_panel_color COLOR_TEXT = {0xdc, 0xde, 0xe4};
static const struct sc_panel_color COLOR_DIM = {0x86, 0x8b, 0x96};
static const struct sc_panel_color COLOR_DISABLED = {0x55, 0x58, 0x60};
static const struct sc_panel_color COLOR_TITLE = {0x8a, 0xb4, 0xf8};
static const struct sc_panel_color COLOR_BUTTON = {0x2c, 0x2f, 0x37};
static const struct sc_panel_color COLOR_BUTTON_HOVER = {0x3b, 0x3f, 0x4a};
static const struct sc_panel_color COLOR_BUTTON_DISABLED = {0x23, 0x25, 0x2a};
static const struct sc_panel_color COLOR_SELECTION = {0x2b, 0x45, 0x6e};
static const struct sc_panel_color COLOR_ITEM_HOVER = {0x2a, 0x2d, 0x35};
static const struct sc_panel_color COLOR_RED = {0xe5, 0x48, 0x4d};
static const struct sc_panel_color COLOR_GREEN = {0x46, 0xb9, 0x5f};
static const struct sc_panel_color COLOR_BLUE = {0x5e, 0x9c, 0xf5};
static const struct sc_panel_color COLOR_ORANGE = {0xf0, 0x9a, 0x3e};

/* Drawing helpers */

static void
set_color(SDL_Renderer *r, struct sc_panel_color c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 0xFF);
}

static void
fill_rect(SDL_Renderer *r, const SDL_FRect *rect, struct sc_panel_color c) {
    set_color(r, c);
    SDL_RenderFillRect(r, rect);
}

// Draw at most max_chars characters of text
static void
draw_text(SDL_Renderer *r, const struct sc_automation_panel_layout *layout,
          float x, float y, const char *text, size_t max_chars,
          struct sc_panel_color c) {
    char buf[128];
    size_t len = strlen(text);
    if (len > max_chars) {
        len = max_chars;
    }
    if (len >= sizeof(buf)) {
        len = sizeof(buf) - 1;
    }
    memcpy(buf, text, len);
    buf[len] = '\0';

    float s = layout->scale;
    set_color(r, c);
    SDL_SetRenderScale(r, s, s);
    // Align to the font grid to keep the glyphs sharp
    SDL_RenderDebugText(r, floorf(x / s), floorf(y / s), buf);
    SDL_SetRenderScale(r, 1, 1);
}

// Draw a line of text in a row of height layout->line
static void
draw_line(SDL_Renderer *r, const struct sc_automation_panel_layout *layout,
          float x, float y, const char *text, size_t max_chars,
          struct sc_panel_color c) {
    float dy = (layout->line - layout->ch) / 2;
    draw_text(r, layout, x, y + dy, text, max_chars, c);
}

static SDL_FColor
fcolor(struct sc_panel_color c) {
    return (SDL_FColor) {c.r / 255.f, c.g / 255.f, c.b / 255.f, 1};
}

static void
fill_triangle(SDL_Renderer *r, float x1, float y1, float x2, float y2,
              float x3, float y3, struct sc_panel_color c) {
    SDL_FColor color = fcolor(c);
    SDL_Vertex v[3] = {
        {{x1, y1}, color, {0, 0}},
        {{x2, y2}, color, {0, 0}},
        {{x3, y3}, color, {0, 0}},
    };
    SDL_RenderGeometry(r, NULL, v, 3, NULL, 0);
}

static void
fill_circle(SDL_Renderer *r, float cx, float cy, float radius,
            struct sc_panel_color c) {
#define SEGMENTS 24
    SDL_FColor color = fcolor(c);
    SDL_Vertex v[SEGMENTS + 1];
    int indices[SEGMENTS * 3];
    v[0] = (SDL_Vertex) {{cx, cy}, color, {0, 0}};
    for (int i = 0; i < SEGMENTS; ++i) {
        float angle = (float) i * 2 * 3.14159265f / SEGMENTS;
        v[i + 1] = (SDL_Vertex) {
            {cx + radius * cosf(angle), cy + radius * sinf(angle)},
            color, {0, 0},
        };
        indices[i * 3] = 0;
        indices[i * 3 + 1] = i + 1;
        indices[i * 3 + 2] = (i + 1) % SEGMENTS + 1;
    }
    SDL_RenderGeometry(r, NULL, v, SEGMENTS + 1, indices, SEGMENTS * 3);
#undef SEGMENTS
}

enum sc_panel_icon {
    ICON_RECORD,
    ICON_PLAY,
    ICON_PAUSE,
    ICON_STOP,
};

static void
draw_icon(SDL_Renderer *r, enum sc_panel_icon icon, float x, float y,
          float size, struct sc_panel_color c) {
    switch (icon) {
        case ICON_RECORD:
            fill_circle(r, x + size / 2, y + size / 2, size / 2, c);
            break;
        case ICON_PLAY:
            fill_triangle(r, x + size * 0.1f, y, x + size * 0.1f, y + size,
                          x + size, y + size / 2, c);
            break;
        case ICON_PAUSE: {
            float bar = size / 3;
            SDL_FRect r1 = {x + size * 0.05f, y, bar, size};
            SDL_FRect r2 = {x + size * 0.95f - bar, y, bar, size};
            fill_rect(r, &r1, c);
            fill_rect(r, &r2, c);
            break;
        }
        case ICON_STOP: {
            SDL_FRect sq = {x + size * 0.1f, y + size * 0.1f, size * 0.8f,
                            size * 0.8f};
            fill_rect(r, &sq, c);
            break;
        }
    }
}

static void
draw_border(SDL_Renderer *r, const SDL_FRect *rect, float width,
            struct sc_panel_color c) {
    SDL_FRect top = {rect->x, rect->y, rect->w, width};
    SDL_FRect bottom = {rect->x, rect->y + rect->h - width, rect->w, width};
    SDL_FRect left = {rect->x, rect->y, width, rect->h};
    SDL_FRect right = {rect->x + rect->w - width, rect->y, width, rect->h};
    fill_rect(r, &top, c);
    fill_rect(r, &bottom, c);
    fill_rect(r, &left, c);
    fill_rect(r, &right, c);
}

static void
draw_button(SDL_Renderer *r, const struct sc_automation_panel_layout *layout,
            const SDL_FRect *rect, enum sc_panel_icon icon, const char *label,
            struct sc_panel_color icon_color, bool enabled, bool hovered,
            bool active) {
    if (rect->w <= 0) {
        return;
    }

    struct sc_panel_color bg = !enabled ? COLOR_BUTTON_DISABLED
                             : hovered ? COLOR_BUTTON_HOVER
                             : COLOR_BUTTON;
    fill_rect(r, rect, bg);
    if (active) {
        draw_border(r, rect, layout->scale, icon_color);
    }

    float ch = layout->ch;
    float icon_x = rect->x + ch * 0.75f;
    float icon_y = rect->y + (rect->h - ch) / 2;
    draw_icon(r, icon, icon_x, icon_y, ch, enabled ? icon_color
                                                   : COLOR_DISABLED);

    float text_x = icon_x + ch * 1.75f;
    size_t max_chars = (size_t) ((rect->x + rect->w - text_x) / ch);
    draw_text(r, layout, text_x, icon_y, label, max_chars,
              enabled ? COLOR_TEXT : COLOR_DISABLED);
}

// Draw a section title with a right-aligned counter
static void
draw_section_title(SDL_Renderer *r,
                   const struct sc_automation_panel_layout *layout, float y,
                   const char *title, size_t count) {
    float x = layout->rect.x + layout->pad;
    draw_line(r, layout, x, y, title, layout->columns, COLOR_DIM);

    char counter[24];
    int len = snprintf(counter, sizeof(counter), "%zu", count);
    size_t title_len = strlen(title);
    if (len > 0 && title_len + 1 + (size_t) len <= layout->columns) {
        float cx = x + (layout->columns - len) * layout->ch;
        draw_line(r, layout, cx, y, counter, len, COLOR_DIM);
    }

    // Underline
    float uy = y + layout->line - layout->scale;
    SDL_FRect underline = {x, uy, layout->columns * layout->ch,
                           layout->scale > 1 ? layout->scale / 2 : 1};
    fill_rect(r, &underline, COLOR_SEPARATOR);
}

static const char *
short_type_name(enum sc_automation_action_type type) {
    switch (type) {
        case SC_AUTOMATION_ACTION_TAP:
            return "tap";
        case SC_AUTOMATION_ACTION_LONG_PRESS:
            return "long";
        case SC_AUTOMATION_ACTION_SWIPE:
            return "swipe";
    }
    assert(!"Unexpected action type");
    return "?";
}

static void
format_row(char *buf, size_t len, const struct sc_automation_row *row,
           struct sc_panel_color *color) {
    if (row->kind == SC_AUTOMATION_ROW_RECORDED) {
        snprintf(buf, len, "%3u %s", row->action_index,
                 sc_automation_action_type_name(row->type));
        *color = COLOR_TEXT;
        return;
    }

    const char *what = row->kind == SC_AUTOMATION_ROW_PRECONDITION
                     ? "pre" : short_type_name(row->type);
    const char *status;
    switch (row->status) {
        case SC_AUTOMATION_CHECK_PASSED:
            status = "ok";
            *color = COLOR_GREEN;
            break;
        case SC_AUTOMATION_CHECK_FAILED:
            status = "FAIL";
            *color = COLOR_RED;
            break;
        case SC_AUTOMATION_CHECK_ERROR:
            status = "ERR";
            *color = COLOR_ORANGE;
            break;
        default:
            status = "--";
            *color = COLOR_DIM;
            break;
    }

    char sim[16];
    if (row->similarity >= 0) {
        snprintf(sim, sizeof(sim), "%5.1f%%", row->similarity * 100);
    } else {
        snprintf(sim, sizeof(sim), "     -");
    }

    snprintf(buf, len, "%3u %-5s %-4s %6s", row->action_index, what, status,
             sim);
}

struct sc_panel_status {
    const char *label;
    struct sc_panel_color color;
    char detail[64];
    struct sc_panel_color detail_color;
};

// Must be called with a->mutex locked
static void
compute_status_locked(struct sc_automation *a, struct sc_panel_status *st) {
    size_t rows = a->shared.rows.size;
    st->detail[0] = '\0';
    st->detail_color = COLOR_DIM;

    switch (a->state) {
        case SC_AUTOMATION_STATE_RECORDING: {
            bool paused = sc_action_recorder_is_paused(a->recorder);
            st->label = paused ? "PAUSED" : "RECORDING";
            st->color = paused ? COLOR_ORANGE : COLOR_RED;
            snprintf(st->detail, sizeof(st->detail), "%zu action%s", rows,
                     rows == 1 ? "" : "s");
            break;
        }
        case SC_AUTOMATION_STATE_STOPPING_RECORDING:
            st->label = "SAVING...";
            st->color = COLOR_ORANGE;
            snprintf(st->detail, sizeof(st->detail), "%zu action%s", rows,
                     rows == 1 ? "" : "s");
            break;
        case SC_AUTOMATION_STATE_REPLAYING:
            st->label = "REPLAYING";
            st->color = COLOR_BLUE;
            snprintf(st->detail, sizeof(st->detail), "action %zu/%zu",
                     a->replay_total ? a->shared.replay_position + 1 : 0,
                     a->replay_total);
            break;
        case SC_AUTOMATION_STATE_STOPPING_REPLAY:
            st->label = "STOPPING...";
            st->color = COLOR_ORANGE;
            break;
        case SC_AUTOMATION_STATE_IDLE:
            switch (a->outcome) {
                case SC_AUTOMATION_OUTCOME_RECORDED:
                    st->label = "RECORDED";
                    st->color = COLOR_GREEN;
                    snprintf(st->detail, sizeof(st->detail),
                             "%zu action%s saved", rows, rows == 1 ? "" : "s");
                    break;
                case SC_AUTOMATION_OUTCOME_REPLAYED: {
                    size_t total = a->replay_total;
                    size_t played = a->shared.replay_position + 1;
                    switch (a->last_replay_result) {
                        case SC_AUTOMATION_REPLAY_PASSED:
                            st->label = "PASSED";
                            st->color = COLOR_GREEN;
                            snprintf(st->detail, sizeof(st->detail),
                                     "%zu/%zu actions", total, total);
                            break;
                        case SC_AUTOMATION_REPLAY_FAILED:
                            st->label = "FAILED";
                            st->color = COLOR_RED;
                            snprintf(st->detail, sizeof(st->detail),
                                     "at action %zu/%zu", played, total);
                            st->detail_color = COLOR_RED;
                            break;
                        default:
                            st->label = "STOPPED";
                            st->color = COLOR_ORANGE;
                            snprintf(st->detail, sizeof(st->detail),
                                     "at action %zu/%zu", played, total);
                            break;
                    }
                    break;
                }
                default:
                    st->label = "READY";
                    st->color = COLOR_DIM;
                    snprintf(st->detail, sizeof(st->detail), "%s",
                             a->started ? "Record or replay"
                                        : "Waiting for device");
                    break;
            }
            break;
    }

    if (a->message[0]) {
        snprintf(st->detail, sizeof(st->detail), "%s", a->message);
        st->detail_color = COLOR_ORANGE;
    }
}

static bool
is_hovered(struct sc_automation *a, enum sc_automation_panel_item_type type) {
    return a->panel.hover.type == type;
}

void
sc_automation_panel_render(struct sc_automation *a, SDL_Renderer *renderer,
                           const SDL_FRect *rect, float density) {
    struct sc_automation_panel_layout layout;
    sc_automation_panel_compute_layout(&layout, rect, density);

    SDL_Renderer *r = renderer;
    float bottom = rect->y + rect->h - layout.pad;

    fill_rect(r, rect, COLOR_BG);
    SDL_FRect separator = {rect->x, rect->y, layout.scale > 1 ? 2 : 1,
                           rect->h};
    fill_rect(r, &separator, COLOR_SEPARATOR);

    float x = rect->x + layout.pad;

    // Title
    draw_line(r, &layout, x, layout.title_y, "AUTOMATION", layout.columns,
              COLOR_TITLE);

    // Buttons
    bool idle = a->state == SC_AUTOMATION_STATE_IDLE && a->started;
    bool recording = a->state == SC_AUTOMATION_STATE_RECORDING;
    bool replaying = a->state == SC_AUTOMATION_STATE_REPLAYING;
    bool paused = recording && sc_action_recorder_is_paused(a->recorder);

    bool record_enabled = idle && a->can_record;
    bool play_enabled = idle && a->selected;
    bool pause_enabled = recording;
    bool stop_enabled = recording || replaying;

    draw_button(r, &layout, &layout.record, ICON_RECORD, "Record", COLOR_RED,
                record_enabled,
                record_enabled
                    && is_hovered(a, SC_AUTOMATION_PANEL_ITEM_RECORD),
                a->state == SC_AUTOMATION_STATE_RECORDING
                    || a->state == SC_AUTOMATION_STATE_STOPPING_RECORDING);
    draw_button(r, &layout, &layout.play, ICON_PLAY, "Play", COLOR_GREEN,
                play_enabled,
                play_enabled && is_hovered(a, SC_AUTOMATION_PANEL_ITEM_PLAY),
                sc_automation_is_replaying(a));
    draw_button(r, &layout, &layout.pause, paused ? ICON_RECORD : ICON_PAUSE,
                paused ? "Resume" : "Pause", COLOR_TEXT, pause_enabled,
                pause_enabled
                    && is_hovered(a, SC_AUTOMATION_PANEL_ITEM_PAUSE),
                false);
    draw_button(r, &layout, &layout.stop, ICON_STOP, "Stop", COLOR_TEXT,
                stop_enabled,
                stop_enabled && is_hovered(a, SC_AUTOMATION_PANEL_ITEM_STOP),
                false);

    // Snapshot of the shared state
    struct sc_panel_status status;
    size_t row_count;
    struct sc_automation_row visible[256];
    size_t visible_count = 0;

    size_t max_visible = layout.results_rows;
    if (max_visible > ARRAY_LEN(visible)) {
        max_visible = ARRAY_LEN(visible);
    }

    sc_mutex_lock(&a->mutex);
    compute_status_locked(a, &status);
    row_count = a->shared.rows.size;
    if (max_visible) {
        // Show the last rows (minus the scrolled ones)
        size_t max_scroll = row_count > max_visible
                          ? row_count - max_visible : 0;
        if (a->panel.results_scroll > max_scroll) {
            a->panel.results_scroll = max_scroll;
        }
        size_t end = row_count - a->panel.results_scroll;
        size_t start = end > max_visible ? end - max_visible : 0;
        visible_count = end - start;
        if (visible_count) {
            memcpy(visible, &a->shared.rows.data[start],
                   visible_count * sizeof(*visible));
        }
    }
    sc_mutex_unlock(&a->mutex);

    // Status
    float y = layout.status_y;
    if (y + layout.line <= bottom) {
        float dot = layout.ch * 0.75f;
        float dy = (layout.line - dot) / 2;
        fill_circle(r, x + dot / 2, y + dy + dot / 2, dot / 2, status.color);
        draw_line(r, &layout, x + layout.ch * 1.25f, y, status.label,
                  layout.columns - 1, status.color);
    }
    y += layout.line;
    if (y + layout.line <= bottom && status.detail[0]) {
        draw_line(r, &layout, x, y, status.detail, layout.columns,
                  status.detail_color);
    }
    y += layout.line;
    if (y + layout.line <= bottom && a->session_dir) {
        const char *name = a->session_dir;
        // Show the end of the path if it is too long
        size_t len = strlen(name);
        if (len > layout.columns) {
            name += len - layout.columns;
        }
        draw_line(r, &layout, x, y, name, layout.columns, COLOR_DIM);
    }

    // Recordings
    if (layout.recordings_title_y + layout.line <= bottom) {
        draw_section_title(r, &layout, layout.recordings_title_y, "RECORDINGS",
                           a->entries.size);
    }
    if (layout.recordings_rows && !a->entries.size) {
        draw_line(r, &layout, x, layout.recordings.y, "(none)",
                  layout.columns, COLOR_DISABLED);
    }
    for (size_t i = 0; i < layout.recordings_rows; ++i) {
        size_t index = a->panel.recordings_scroll + i;
        if (index >= a->entries.size) {
            break;
        }
        const struct sc_automation_entry *entry = &a->entries.data[index];
        float ry = layout.recordings.y + i * layout.line;
        SDL_FRect item = {layout.recordings.x - layout.ch / 2, ry,
                          layout.recordings.w + layout.ch, layout.line};

        bool selected = a->selected && !strcmp(a->selected, entry->path);
        bool hovered = is_hovered(a, SC_AUTOMATION_PANEL_ITEM_RECORDINGS)
                    && a->panel.hover.index == index;
        if (selected) {
            fill_rect(r, &item, COLOR_SELECTION);
        } else if (hovered) {
            fill_rect(r, &item, COLOR_ITEM_HOVER);
        }
        draw_line(r, &layout, x, ry, entry->name, layout.columns,
                  selected ? COLOR_TEXT : COLOR_DIM);
    }
    if (a->panel.recordings_scroll + layout.recordings_rows < a->entries.size
            && layout.recordings_rows) {
        // More entries below: draw a small arrow
        float s = layout.ch / 2;
        float ax = layout.recordings.x + layout.recordings.w - s;
        float ay = layout.recordings.y + layout.recordings.h - s;
        fill_triangle(r, ax - s / 2, ay - s / 2, ax + s / 2, ay - s / 2, ax,
                      ay + s / 4, COLOR_DIM);
    }

    // Results
    bool checks = a->outcome == SC_AUTOMATION_OUTCOME_REPLAYED
               || sc_automation_is_replaying(a);
    if (layout.results_title_y + layout.line <= bottom) {
        draw_section_title(r, &layout, layout.results_title_y,
                           checks ? "CHECKS" : "ACTIONS", row_count);
    }
    if (layout.results_rows && !row_count) {
        draw_line(r, &layout, x, layout.results.y,
                  a->can_record ? "Click on the device" : "(none)",
                  layout.columns, COLOR_DISABLED);
    }
    for (size_t i = 0; i < visible_count; ++i) {
        char text[64];
        struct sc_panel_color color;
        format_row(text, sizeof(text), &visible[i], &color);
        float ry = layout.results.y + i * layout.line;
        draw_line(r, &layout, x, ry, text, layout.columns, color);
    }
}

static bool
update_hover(struct sc_automation *a,
             const struct sc_automation_panel_layout *layout, float x,
             float y) {
    struct sc_automation_panel_item item = {
        .type = SC_AUTOMATION_PANEL_ITEM_NONE,
        .index = SIZE_MAX,
    };
    if (x >= 0 && y >= 0) {
        item = sc_automation_panel_hit_test(layout, x, y,
                                            a->panel.recordings_scroll,
                                            a->entries.size);
    }

    bool changed = item.type != a->panel.hover.type
                || item.index != a->panel.hover.index;
    a->panel.hover = item;
    a->panel.x = x;
    a->panel.y = y;
    return changed;
}

bool
sc_automation_panel_on_click(struct sc_automation *a, const SDL_FRect *rect,
                             float density, float x, float y, int clicks) {
    struct sc_automation_panel_layout layout;
    sc_automation_panel_compute_layout(&layout, rect, density);

    struct sc_automation_panel_item item =
        sc_automation_panel_hit_test(&layout, x, y,
                                     a->panel.recordings_scroll,
                                     a->entries.size);
    switch (item.type) {
        case SC_AUTOMATION_PANEL_ITEM_RECORD:
            sc_automation_record(a);
            break;
        case SC_AUTOMATION_PANEL_ITEM_PLAY:
            sc_automation_play(a);
            break;
        case SC_AUTOMATION_PANEL_ITEM_PAUSE:
            sc_automation_toggle_pause(a);
            break;
        case SC_AUTOMATION_PANEL_ITEM_STOP:
            sc_automation_stop_session(a);
            break;
        case SC_AUTOMATION_PANEL_ITEM_RECORDINGS:
            if (item.index != SIZE_MAX) {
                sc_automation_select(a, item.index);
                if (clicks >= 2) {
                    sc_automation_play(a);
                }
            }
            break;
        default:
            return false;
    }

    // The enabled buttons may have changed
    update_hover(a, &layout, x, y);
    return true;
}

bool
sc_automation_panel_on_motion(struct sc_automation *a, const SDL_FRect *rect,
                              float density, float x, float y) {
    struct sc_automation_panel_layout layout;
    sc_automation_panel_compute_layout(&layout, rect, density);
    return update_hover(a, &layout, x, y);
}

bool
sc_automation_panel_on_wheel(struct sc_automation *a, const SDL_FRect *rect,
                             float density, float x, float y, float dy) {
    if (!dy) {
        return false;
    }

    struct sc_automation_panel_layout layout;
    sc_automation_panel_compute_layout(&layout, rect, density);
    struct sc_automation_panel_item item =
        sc_automation_panel_hit_test(&layout, x, y,
                                     a->panel.recordings_scroll,
                                     a->entries.size);

    bool up = dy > 0;
    if (item.type == SC_AUTOMATION_PANEL_ITEM_RECORDINGS) {
        size_t rows = layout.recordings_rows;
        size_t count = a->entries.size;
        size_t max = count > rows ? count - rows : 0;
        size_t old = a->panel.recordings_scroll;
        if (up && old) {
            --a->panel.recordings_scroll;
        } else if (!up && old < max) {
            ++a->panel.recordings_scroll;
        }
        if (old != a->panel.recordings_scroll) {
            update_hover(a, &layout, x, y);
            return true;
        }
        return false;
    }

    if (item.type == SC_AUTOMATION_PANEL_ITEM_RESULTS) {
        size_t old = a->panel.results_scroll;
        // Scrolling up shows older rows; the upper bound is clamped on render
        if (up) {
            ++a->panel.results_scroll;
        } else if (old) {
            --a->panel.results_scroll;
        }
        return old != a->panel.results_scroll;
    }

    return false;
}
