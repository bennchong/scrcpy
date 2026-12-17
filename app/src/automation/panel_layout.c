#include "panel_layout.h"

#define SC_PANEL_FONT_SIZE 8 // SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE

int
sc_automation_panel_get_scale(float density) {
    int scale = (int) (density * 1.5f + 0.5f);
    return scale < 1 ? 1 : scale;
}

uint32_t
sc_automation_panel_get_width(float density) {
    int scale = sc_automation_panel_get_scale(density);
    return SC_AUTOMATION_PANEL_COLUMNS * SC_PANEL_FONT_SIZE * scale;
}

static size_t
rows_fitting(float top, float bottom, float line, size_t max) {
    if (bottom <= top) {
        return 0;
    }
    size_t rows = (size_t) ((bottom - top) / line);
    return rows < max ? rows : max;
}

void
sc_automation_panel_compute_layout(struct sc_automation_panel_layout *layout,
                                   const SDL_FRect *rect, float density) {
    int scale = sc_automation_panel_get_scale(density);
    float ch = SC_PANEL_FONT_SIZE * scale;
    float line = ch * 1.5f;
    float pad = ch;

    layout->rect = *rect;
    layout->scale = scale;
    layout->ch = ch;
    layout->line = line;
    layout->pad = pad;

    float x = rect->x + pad;
    float w = rect->w - 2 * pad;
    if (w < 0) {
        w = 0;
    }
    layout->columns = (size_t) (w / ch);

    float bottom = rect->y + rect->h - pad;
    float y = rect->y + pad;

    layout->title_y = y;
    y += line + ch / 2;

    float bh = ch * 2.5f;
    float gap = ch / 2;
    float bw = (w - gap) / 2;
    if (bw < 0) {
        bw = 0;
    }
    layout->record = (SDL_FRect) {x, y, bw, bh};
    layout->play = (SDL_FRect) {x + bw + gap, y, bw, bh};
    y += bh + gap;
    layout->pause = (SDL_FRect) {x, y, bw, bh};
    layout->stop = (SDL_FRect) {x + bw + gap, y, bw, bh};
    y += bh + ch;

    layout->status_y = y;
    y += 3 * line + ch / 2;

    layout->recordings_title_y = y;
    y += line;
    layout->recordings_rows =
        rows_fitting(y, bottom, line, SC_AUTOMATION_PANEL_RECORDINGS_ROWS);
    layout->recordings =
        (SDL_FRect) {x, y, w, layout->recordings_rows * line};
    y += layout->recordings_rows * line + ch / 2;

    layout->results_title_y = y;
    y += line;
    layout->results_rows = rows_fitting(y, bottom, line, SIZE_MAX);
    layout->results = (SDL_FRect) {x, y, w, layout->results_rows * line};
}

static bool
contains(const SDL_FRect *r, float x, float y) {
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

struct sc_automation_panel_item
sc_automation_panel_hit_test(const struct sc_automation_panel_layout *layout,
                             float x, float y, size_t first, size_t count) {
    struct sc_automation_panel_item item = {
        .type = SC_AUTOMATION_PANEL_ITEM_NONE,
        .index = SIZE_MAX,
    };

    if (contains(&layout->record, x, y)) {
        item.type = SC_AUTOMATION_PANEL_ITEM_RECORD;
    } else if (contains(&layout->play, x, y)) {
        item.type = SC_AUTOMATION_PANEL_ITEM_PLAY;
    } else if (contains(&layout->pause, x, y)) {
        item.type = SC_AUTOMATION_PANEL_ITEM_PAUSE;
    } else if (contains(&layout->stop, x, y)) {
        item.type = SC_AUTOMATION_PANEL_ITEM_STOP;
    } else if (contains(&layout->recordings, x, y)) {
        item.type = SC_AUTOMATION_PANEL_ITEM_RECORDINGS;
        size_t row = (size_t) ((y - layout->recordings.y) / layout->line);
        if (first + row < count) {
            item.index = first + row;
        }
    } else if (contains(&layout->results, x, y)) {
        item.type = SC_AUTOMATION_PANEL_ITEM_RESULTS;
    }

    return item;
}

