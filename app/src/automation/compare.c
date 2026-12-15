#include "compare.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

void
sc_image_compare_grid(const struct sc_image *expected, uint32_t block_size,
                      uint32_t *blocks_x, uint32_t *blocks_y) {
    assert(block_size);
    *blocks_x = (expected->width + block_size - 1) / block_size;
    *blocks_y = (expected->height + block_size - 1) / block_size;
}

static bool
aspect_ratio_matches(const struct sc_image *a, const struct sc_image *b) {
    // Compare a.w/a.h with b.w/b.h without division
    uint64_t lhs = (uint64_t) a->width * b->height;
    uint64_t rhs = (uint64_t) b->width * a->height;
    uint64_t diff = lhs > rhs ? lhs - rhs : rhs - lhs;
    return diff <= SC_IMAGE_COMPARE_MAX_ASPECT_RATIO_DIFF * rhs;
}

// Compute the mean color of the rectangle [x0, x1) x [y0, y1)
static void
region_mean(const struct sc_image *img, uint32_t x0, uint32_t y0, uint32_t x1,
            uint32_t y1, uint32_t mean[static 3]) {
    assert(x0 < x1 && x1 <= img->width);
    assert(y0 < y1 && y1 <= img->height);

    uint64_t sum[3] = {0, 0, 0};
    for (uint32_t y = y0; y < y1; ++y) {
        const uint8_t *row = img->data + (size_t) y * img->pitch + x0 * 3;
        for (uint32_t x = x0; x < x1; ++x) {
            sum[0] += row[0];
            sum[1] += row[1];
            sum[2] += row[2];
            row += 3;
        }
    }

    uint64_t n = (uint64_t) (x1 - x0) * (y1 - y0);
    for (int i = 0; i < 3; ++i) {
        mean[i] = (sum[i] + n / 2) / n;
    }
}

// Map the range [v0, v1) of size `from` to the size `to`, with a non-empty
// result
static void
map_range(uint32_t v0, uint32_t v1, uint32_t from, uint32_t to, uint32_t *r0,
          uint32_t *r1) {
    *r0 = (uint64_t) v0 * to / from;
    *r1 = ((uint64_t) v1 * to + from - 1) / from;
    if (*r1 > to) {
        *r1 = to;
    }
    if (*r0 >= *r1) {
        *r0 = *r1 - 1;
    }
}

void
sc_image_compare(const struct sc_image *expected, const struct sc_image *actual,
                 const struct sc_image_compare_params *params,
                 struct sc_image_compare_result *result, uint8_t *mask) {
    assert(expected->width && expected->height);
    assert(actual->width && actual->height);

    uint32_t bs = params->block_size;
    uint32_t bx, by;
    sc_image_compare_grid(expected, bs, &bx, &by);

    result->blocks_x = bx;
    result->blocks_y = by;

    if (!aspect_ratio_matches(expected, actual)) {
        result->comparable = false;
        result->mismatched_blocks = bx * by;
        result->similarity = 0;
        if (mask) {
            memset(mask, 1, (size_t) bx * by);
        }
        return;
    }

    result->comparable = true;

    uint32_t mismatched = 0;
    for (uint32_t j = 0; j < by; ++j) {
        uint32_t ey0 = j * bs;
        uint32_t ey1 = ey0 + bs < expected->height ? ey0 + bs
                                                   : expected->height;
        uint32_t ay0, ay1;
        map_range(ey0, ey1, expected->height, actual->height, &ay0, &ay1);

        for (uint32_t i = 0; i < bx; ++i) {
            uint32_t ex0 = i * bs;
            uint32_t ex1 = ex0 + bs < expected->width ? ex0 + bs
                                                      : expected->width;
            uint32_t ax0, ax1;
            map_range(ex0, ex1, expected->width, actual->width, &ax0, &ax1);

            uint32_t em[3];
            uint32_t am[3];
            region_mean(expected, ex0, ey0, ex1, ey1, em);
            region_mean(actual, ax0, ay0, ax1, ay1, am);

            bool match = true;
            for (int c = 0; c < 3; ++c) {
                uint32_t d = em[c] > am[c] ? em[c] - am[c] : am[c] - em[c];
                if (d > params->tolerance) {
                    match = false;
                    break;
                }
            }

            if (!match) {
                ++mismatched;
            }
            if (mask) {
                mask[(size_t) j * bx + i] = !match;
            }
        }
    }

    uint32_t total = bx * by;
    result->mismatched_blocks = mismatched;
    result->similarity = (float) (total - mismatched) / total;
}

void
sc_image_render_diff(const struct sc_image *actual, uint32_t expected_width,
                     uint32_t expected_height, uint32_t block_size,
                     const uint8_t *mask, uint32_t blocks_x, uint32_t blocks_y,
                     uint8_t *out, uint32_t out_pitch) {
    assert(expected_width && expected_height && block_size);

    for (uint32_t y = 0; y < actual->height; ++y) {
        const uint8_t *src = actual->data + (size_t) y * actual->pitch;
        uint8_t *dst = out + (size_t) y * out_pitch;

        // Position in the expected image grid
        uint32_t ey = (uint64_t) y * expected_height / actual->height;
        uint32_t j = ey / block_size;
        if (j >= blocks_y) {
            j = blocks_y - 1;
        }

        for (uint32_t x = 0; x < actual->width; ++x) {
            uint32_t ex = (uint64_t) x * expected_width / actual->width;
            uint32_t i = ex / block_size;
            if (i >= blocks_x) {
                i = blocks_x - 1;
            }

            // Grayscale, dimmed
            uint32_t gray = (src[0] * 77 + src[1] * 150 + src[2] * 29) >> 8;
            gray /= 3;
            if (mask[(size_t) j * blocks_x + i]) {
                dst[0] = 128 + gray;
                dst[1] = gray;
                dst[2] = gray;
            } else {
                dst[0] = gray;
                dst[1] = gray;
                dst[2] = gray;
            }

            src += 3;
            dst += 3;
        }
    }
}
