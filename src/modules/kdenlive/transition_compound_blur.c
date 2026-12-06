/*
 * transition_compound_blur.c -- blur pixels using a luminance map from another track
 *
 * Copyright (C) 2025 D-Ogi
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include <framework/mlt.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

/** Clamp an integer to [0, max]. */
static inline int clampi(int v, int max)
{
    if (v < 0) return 0;
    if (v > max) return max;
    return v;
}

/**
 * Build a Summed Area Table for an RGBA image.
 * sat must point to w*h*4 uint64_t elements, zero-initialized is not required.
 * Layout: sat[(y*w + x)*4 + c] for channel c in {R,G,B,A}.
 */
static void build_sat(const uint8_t *src, int w, int h, uint64_t *sat)
{
    for (int y = 0; y < h; y++) {
        uint64_t row_sum[4] = {0, 0, 0, 0};
        for (int x = 0; x < w; x++) {
            int idx = (y * w + x) * 4;
            for (int c = 0; c < 4; c++) {
                row_sum[c] += src[idx + c];
                sat[idx + c] = row_sum[c];
                if (y > 0)
                    sat[idx + c] += sat[((y - 1) * w + x) * 4 + c];
            }
        }
    }
}

/**
 * Query the SAT for the sum of channel c in the rectangle [x1,y1]-[x2,y2] (inclusive).
 * Caller must ensure coordinates are clamped to [0, w-1] / [0, h-1].
 */
static inline uint64_t sat_query(const uint64_t *sat, int w, int x1, int y1, int x2, int y2, int c)
{
    uint64_t sum = sat[(y2 * w + x2) * 4 + c];
    if (x1 > 0)
        sum -= sat[(y2 * w + (x1 - 1)) * 4 + c];
    if (y1 > 0)
        sum -= sat[((y1 - 1) * w + x2) * 4 + c];
    if (x1 > 0 && y1 > 0)
        sum += sat[((y1 - 1) * w + (x1 - 1)) * 4 + c];
    return sum;
}

/** Get the image. */
static int transition_get_image(mlt_frame a_frame,
                                uint8_t **image,
                                mlt_image_format *format,
                                int *width,
                                int *height,
                                int writable)
{
    /* Pop b_frame and transition from the stack */
    mlt_frame b_frame = mlt_frame_pop_frame(a_frame);
    mlt_transition transition = mlt_frame_pop_service(a_frame);
    mlt_properties properties = MLT_TRANSITION_PROPERTIES(transition);

    /* Get animated properties */
    mlt_position position = mlt_transition_get_position(transition, a_frame);
    mlt_position length = mlt_transition_get_length(transition);

    double max_blur = mlt_properties_anim_get_double(properties, "maximum_blur", position, length);
    int invert_blur = mlt_properties_get_int(properties, "invert_blur");
    int stretch_map = mlt_properties_get_int(properties, "stretch_map");

    /* Request RGBA from both frames */
    *format = mlt_image_rgba;
    int error = mlt_frame_get_image(a_frame, image, format, width, height, 1);
    if (error)
        return error;

    int w = *width;
    int h = *height;
    int map_w = w, map_h = h;
    uint8_t *image_b = NULL;

    error = mlt_frame_get_image(b_frame, &image_b, format, &map_w, &map_h, 0);
    if (error)
        return error;

    /* Early-out: zero blur = passthrough */
    if (max_blur <= 0.0)
        return 0;

    /* Cap max_blur to a sane value */
    if (max_blur > 500.0)
        max_blur = 500.0;

    /* Source image pointer */
    const uint8_t *source = *image;

    /* Allocate SAT: 4 channels * w * h * sizeof(uint64_t) */
    int pixel_count = w * h;
    uint64_t *sat = mlt_pool_alloc(pixel_count * 4 * sizeof(uint64_t));
    if (!sat)
        return 1;

    /* Build Summed Area Table from source */
    build_sat(source, w, h, sat);

    /* Allocate output buffer */
    int size = pixel_count * 4;
    uint8_t *output = mlt_pool_alloc(size);
    if (!output) {
        mlt_pool_release(sat);
        return 1;
    }

    /* Process every pixel */
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            /* Map coordinates: scale if stretch_map and dimensions differ */
            int mx, my;
            if (stretch_map) {
                mx = (map_w == w) ? x : (int)(x * (float)map_w / w);
                my = (map_h == h) ? y : (int)(y * (float)map_h / h);
            } else {
                mx = x % map_w;
                my = y % map_h;
            }
            mx = clampi(mx, map_w - 1);
            my = clampi(my, map_h - 1);

            const uint8_t *map_pixel = image_b + (my * map_w + mx) * 4;

            /* Compute luminance [0,1] from map pixel */
            float luma = (0.2126f * map_pixel[0] + 0.7152f * map_pixel[1]
                          + 0.0722f * map_pixel[2]) / 255.0f;

            if (invert_blur)
                luma = 1.0f - luma;

            /* Compute blur radius for this pixel */
            float radius_f = luma * (float)max_blur;
            int radius = (int)(radius_f + 0.5f);

            if (radius <= 0) {
                /* No blur: copy source pixel directly */
                int idx = (y * w + x) * 4;
                output[idx + 0] = source[idx + 0];
                output[idx + 1] = source[idx + 1];
                output[idx + 2] = source[idx + 2];
                output[idx + 3] = source[idx + 3];
                continue;
            }

            /* Clamp box coordinates */
            int x1 = clampi(x - radius, w - 1);
            int y1 = clampi(y - radius, h - 1);
            int x2 = clampi(x + radius, w - 1);
            int y2 = clampi(y + radius, h - 1);

            uint64_t area = (uint64_t)(x2 - x1 + 1) * (uint64_t)(y2 - y1 + 1);

            uint8_t *out_pixel = output + (y * w + x) * 4;
            for (int c = 0; c < 4; c++) {
                uint64_t sum = sat_query(sat, w, x1, y1, x2, y2, c);
                out_pixel[c] = (uint8_t)(sum / area);
            }
        }
    }

    /* Replace the frame image with our output */
    mlt_frame_set_image(a_frame, output, size, mlt_pool_release);
    *image = output;

    mlt_pool_release(sat);

    return 0;
}

/** Compound blur transition processing. */
static mlt_frame transition_process(mlt_transition transition,
                                    mlt_frame a_frame,
                                    mlt_frame b_frame)
{
    mlt_frame_push_service(a_frame, transition);
    mlt_frame_push_frame(a_frame, b_frame);
    mlt_frame_push_get_image(a_frame, transition_get_image);
    return a_frame;
}

/** Constructor for the transition. */
mlt_transition transition_compound_blur_init(mlt_profile profile,
                                             mlt_service_type type,
                                             const char *id,
                                             char *arg)
{
    mlt_transition transition = mlt_transition_new();
    if (transition != NULL) {
        transition->process = transition_process;

        /* Video-only transition */
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "_transition_type", 1);

        /* Set defaults */
        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "maximum_blur", 20.0);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "invert_blur", 0);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "stretch_map", 1);

        return transition;
    }
    return NULL;
}
