#ifndef SC_AUTOMATION_PANEL_LAYOUT_H
#define SC_AUTOMATION_PANEL_LAYOUT_H

#include "common.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <SDL3/SDL_rect.h>

/**
 * Geometry of the automation panel (pure functions, see panel.h)
 *
 * All sizes are in physical pixels.
 */

// Item of the panel under a position
enum sc_automation_panel_item_type {
    SC_AUTOMATION_PANEL_ITEM_NONE,
    SC_AUTOMATION_PANEL_ITEM_RECORD,
    SC_AUTOMATION_PANEL_ITEM_PLAY,
    SC_AUTOMATION_PANEL_ITEM_PAUSE,
    SC_AUTOMATION_PANEL_ITEM_STOP,
    SC_AUTOMATION_PANEL_ITEM_RECORDINGS, // the list area (index if any)
    SC_AUTOMATION_PANEL_ITEM_RESULTS, // the results area
};

struct sc_automation_panel_item {
    enum sc_automation_panel_item_type type;
    // For SC_AUTOMATION_PANEL_ITEM_RECORDINGS: the index of the entry, or
    // SIZE_MAX if the position is not on an entry
    size_t index;
};

// Width of the panel, in characters (including the padding)
#define SC_AUTOMATION_PANEL_COLUMNS 24
// Number of visible rows of the recordings list
#define SC_AUTOMATION_PANEL_RECORDINGS_ROWS 5

struct sc_automation_panel_layout {
    SDL_FRect rect; // the whole panel
    int scale; // text scale factor
    float ch; // character size
    float line; // line height
    float pad;
    size_t columns; // characters per line (without padding)

    float title_y;
    SDL_FRect record;
    SDL_FRect play;
    SDL_FRect pause;
    SDL_FRect stop;
    float status_y; // 3 lines
    float recordings_title_y;
    SDL_FRect recordings; // list area
    size_t recordings_rows;
    float results_title_y;
    SDL_FRect results; // list area
    size_t results_rows;
};

/**
 * Return the text scale factor for a pixel density
 */
int
sc_automation_panel_get_scale(float density);

/**
 * Return the width of the panel (in physical pixels) for a pixel density
 */
uint32_t
sc_automation_panel_get_width(float density);

/**
 * Compute the position of the panel elements
 */
void
sc_automation_panel_compute_layout(struct sc_automation_panel_layout *layout,
                                   const SDL_FRect *rect, float density);

/**
 * Return the panel item at a position
 *
 * For the recordings list, first is the index of the first visible entry and
 * count the number of entries.
 */
struct sc_automation_panel_item
sc_automation_panel_hit_test(const struct sc_automation_panel_layout *layout,
                             float x, float y, size_t first, size_t count);

#endif
