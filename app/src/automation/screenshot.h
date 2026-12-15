#ifndef SC_AUTOMATION_SCREENSHOT_H
#define SC_AUTOMATION_SCREENSHOT_H

#include "common.h"

#include <stdbool.h>
#include <libavutil/frame.h>
#include <SDL3/SDL_surface.h>

enum sc_screenshot_format {
    SC_SCREENSHOT_FORMAT_PNG,
    SC_SCREENSHOT_FORMAT_BMP,
};

/**
 * Return the best image format available at runtime
 *
 * PNG requires the FFmpeg PNG encoder, which may be disabled in minimal FFmpeg
 * builds; in that case, fall back to BMP (always supported, via SDL).
 */
enum sc_screenshot_format
sc_screenshot_get_best_format(void);

const char *
sc_screenshot_format_extension(enum sc_screenshot_format format);

/**
 * Save a decoded video frame to an image file
 *
 * Supported frame formats: YUV420P, YUVJ420P and NV12 (hardware frames are
 * downloaded first).
 *
 * This function may be called from any thread.
 */
bool
sc_screenshot_save(const AVFrame *frame, enum sc_screenshot_format format,
                   const char *path);

/**
 * Convert a decoded video frame to an RGB24 surface
 *
 * Same supported formats as sc_screenshot_save(). The result must be
 * destroyed by SDL_DestroySurface(). Return NULL on error.
 */
SDL_Surface *
sc_screenshot_frame_to_rgb(const AVFrame *frame);

/**
 * Save an RGB24 surface to an image file
 */
bool
sc_screenshot_save_surface(SDL_Surface *surface,
                           enum sc_screenshot_format format, const char *path);

/**
 * Load an image file (PNG or BMP) as an RGB24 surface
 *
 * The result must be destroyed by SDL_DestroySurface(). Return NULL on error.
 */
SDL_Surface *
sc_screenshot_load(const char *path);

#endif
