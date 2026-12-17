#ifndef SC_AUTOMATION_PANEL_H
#define SC_AUTOMATION_PANEL_H

#include "common.h"

#include <stdbool.h>
#include <stddef.h>
#include <SDL3/SDL_render.h>

#include "automation/automation.h"
#include "automation/panel_layout.h"

/**
 * Automation panel
 *
 * A panel drawn on the right of the device screen, in the scrcpy window, to
 * record and replay automation scenarios:
 *
 *     AUTOMATION
 *     [o Record ] [> Play  ]
 *     [|| Pause ] [# Stop  ]
 *     * REPLAYING              <- status
 *     action 2/5               <- details
 *     rec-20261217-101530      <- current recording
 *     RECORDINGS
 *     rec-20261217-101530      <- click to select, double-click to replay
 *     rec-20261216-093012
 *     CHECKS
 *       1 pre   ok    100.0%
 *       1 tap   ok     99.8%
 *       2 swipe FAIL   81.6%
 *
 * All sizes are in physical pixels. The text uses the SDL debug font (8x8
 * pixels), scaled by an integer factor depending on the pixel density.
 *
 * All functions must be called from the main thread.
 */

/**
 * Draw the panel
 */
void
sc_automation_panel_render(struct sc_automation *a, SDL_Renderer *renderer,
                           const SDL_FRect *rect, float density);

/**
 * Handle a mouse button press in the panel
 *
 * Return true if the panel must be redrawn.
 */
bool
sc_automation_panel_on_click(struct sc_automation *a, const SDL_FRect *rect,
                             float density, float x, float y, int clicks);

/**
 * Handle the mouse motion over the panel (x and y are negative if the mouse
 * left the panel)
 *
 * Return true if the panel must be redrawn.
 */
bool
sc_automation_panel_on_motion(struct sc_automation *a, const SDL_FRect *rect,
                              float density, float x, float y);

/**
 * Handle the mouse wheel over the panel (dy > 0 to scroll up)
 *
 * Return true if the panel must be redrawn.
 */
bool
sc_automation_panel_on_wheel(struct sc_automation *a, const SDL_FRect *rect,
                             float density, float x, float y, float dy);

#endif
