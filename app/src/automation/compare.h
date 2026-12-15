#ifndef SC_AUTOMATION_COMPARE_H
#define SC_AUTOMATION_COMPARE_H

#include "common.h"

#include <stdbool.h>
#include <stdint.h>

/**
 * Screenshot comparison, robust to video compression artifacts.
 *
 * The expected image is split into square blocks. For each block, the mean
 * color is computed in the expected image and in the corresponding region of
 * the actual image (the actual image may have a different resolution, as long
 * as the aspect ratio is the same). A block matches if the mean of every
 * channel differs by at most `tolerance`.
 *
 * The similarity is the ratio of matching blocks.
 *
 * Pure logic, without SDL or FFmpeg dependency (unit-tested).
 */

#define SC_IMAGE_COMPARE_DEFAULT_BLOCK_SIZE 16
#define SC_IMAGE_COMPARE_DEFAULT_TOLERANCE 24

// Maximum relative difference of aspect ratios to consider images comparable
#define SC_IMAGE_COMPARE_MAX_ASPECT_RATIO_DIFF 0.02f

// An RGB24 image (3 bytes per pixel)
struct sc_image {
    const uint8_t *data;
    uint32_t width;
    uint32_t height;
    uint32_t pitch; // in bytes
};

struct sc_image_compare_params {
    uint32_t block_size; // in expected image pixels
    uint8_t tolerance; // per channel, on block means
};

struct sc_image_compare_result {
    bool comparable; // false if the aspect ratios are too different
    uint32_t blocks_x;
    uint32_t blocks_y;
    uint32_t mismatched_blocks;
    float similarity; // in [0, 1]
};

/**
 * Return the number of blocks of the comparison grid
 */
void
sc_image_compare_grid(const struct sc_image *expected, uint32_t block_size,
                      uint32_t *blocks_x, uint32_t *blocks_y);

/**
 * Compare an actual image with an expected image
 *
 * If mask is not NULL, it must point to blocks_x * blocks_y bytes (see
 * sc_image_compare_grid()); each byte is set to 1 if the block mismatches, 0
 * otherwise.
 */
void
sc_image_compare(const struct sc_image *expected, const struct sc_image *actual,
                 const struct sc_image_compare_params *params,
                 struct sc_image_compare_result *result, uint8_t *mask);

/**
 * Render a diff image (RGB24, same size as the actual image): the actual
 * image, dimmed, with the mismatching blocks highlighted in red
 *
 * The mask and the grid are the ones from sc_image_compare(), computed with
 * the same expected image size.
 */
void
sc_image_render_diff(const struct sc_image *actual, uint32_t expected_width,
                     uint32_t expected_height, uint32_t block_size,
                     const uint8_t *mask, uint32_t blocks_x, uint32_t blocks_y,
                     uint8_t *out, uint32_t out_pitch);

#endif
