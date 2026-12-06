/*
 * transition_displacement_map.c -- displace pixels using a map from another track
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

/* Channel indices */
#define CHANNEL_RED   0
#define CHANNEL_GREEN 1
#define CHANNEL_BLUE  2
#define CHANNEL_ALPHA 3
#define CHANNEL_LUMA  4

/** Extract a normalized [0,1] value from an RGBA pixel for the given channel. */
static inline float get_channel_value(const uint8_t *pixel, int channel)
{
    switch (channel) {
    case CHANNEL_RED:
        return pixel[0] / 255.0f;
    case CHANNEL_GREEN:
        return pixel[1] / 255.0f;
    case CHANNEL_BLUE:
        return pixel[2] / 255.0f;
    case CHANNEL_ALPHA:
        return pixel[3] / 255.0f;
    case CHANNEL_LUMA:
        return (0.2126f * pixel[0] + 0.7152f * pixel[1] + 0.0722f * pixel[2]) / 255.0f;
    default:
        return 0.5f;
    }
}

/** Clamp an integer to [0, max]. */
static inline int clampi(int v, int max)
{
    if (v < 0) return 0;
    if (v > max) return max;
    return v;
}

/** Wrap an integer to [0, max] (periodic). */
static inline int wrapi(int v, int size)
{
    v = v % size;
    if (v < 0) v += size;
    return v;
}

/** Bilinear sample from an RGBA image with clamping. */
static inline void bilinear_sample_clamp(const uint8_t *src, int w, int h,
                                         float fx, float fy, uint8_t *out)
{
    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    float dx = fx - x0;
    float dy = fy - y0;

    int x1 = clampi(x0, w - 1);
    x0 = clampi(x0, w - 1);
    x1 = clampi(x0 + 1, w - 1);
    y0 = clampi(y0, h - 1);
    int y1 = clampi(y0 + 1, h - 1);

    const uint8_t *p00 = src + (y0 * w + x0) * 4;
    const uint8_t *p10 = src + (y0 * w + x1) * 4;
    const uint8_t *p01 = src + (y1 * w + x0) * 4;
    const uint8_t *p11 = src + (y1 * w + x1) * 4;

    float w00 = (1.0f - dx) * (1.0f - dy);
    float w10 = dx * (1.0f - dy);
    float w01 = (1.0f - dx) * dy;
    float w11 = dx * dy;

    for (int c = 0; c < 4; c++) {
        float v = w00 * p00[c] + w10 * p10[c] + w01 * p01[c] + w11 * p11[c];
        int iv = (int)(v + 0.5f);
        out[c] = (uint8_t)(iv < 0 ? 0 : (iv > 255 ? 255 : iv));
    }
}

/** Bilinear sample from an RGBA image with wrapping. */
static inline void bilinear_sample_wrap(const uint8_t *src, int w, int h,
                                        float fx, float fy, uint8_t *out)
{
    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    float dx = fx - x0;
    float dy = fy - y0;

    int x0w = wrapi(x0, w);
    int x1w = wrapi(x0 + 1, w);
    int y0w = wrapi(y0, h);
    int y1w = wrapi(y0 + 1, h);

    const uint8_t *p00 = src + (y0w * w + x0w) * 4;
    const uint8_t *p10 = src + (y0w * w + x1w) * 4;
    const uint8_t *p01 = src + (y1w * w + x0w) * 4;
    const uint8_t *p11 = src + (y1w * w + x1w) * 4;

    float w00 = (1.0f - dx) * (1.0f - dy);
    float w10 = dx * (1.0f - dy);
    float w01 = (1.0f - dx) * dy;
    float w11 = dx * dy;

    for (int c = 0; c < 4; c++) {
        float v = w00 * p00[c] + w10 * p10[c] + w01 * p01[c] + w11 * p11[c];
        int iv = (int)(v + 0.5f);
        out[c] = (uint8_t)(iv < 0 ? 0 : (iv > 255 ? 255 : iv));
    }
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

    double max_h = mlt_properties_anim_get_double(properties, "max_horizontal", position, length);
    double max_v = mlt_properties_anim_get_double(properties, "max_vertical", position, length);
    int h_channel = mlt_properties_get_int(properties, "horizontal_channel");
    int v_channel = mlt_properties_get_int(properties, "vertical_channel");
    int wrap = mlt_properties_get_int(properties, "wrap_pixels");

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

    /* Early-out: zero displacement = passthrough */
    if (max_h == 0.0 && max_v == 0.0)
        return 0;

    /* Allocate output buffer */
    int size = w * h * 4;
    uint8_t *output = mlt_pool_alloc(size);
    if (!output)
        return 1;

    /* Source image pointer (we'll read from the original, write to output) */
    const uint8_t *source = *image;

    /* Process every pixel */
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            /* Map coordinates: scale if map has different dimensions */
            int mx = (map_w == w) ? x : (int)(x * (float)map_w / w);
            int my = (map_h == h) ? y : (int)(y * (float)map_h / h);
            mx = clampi(mx, map_w - 1);
            my = clampi(my, map_h - 1);

            const uint8_t *map_pixel = image_b + (my * map_w + mx) * 4;

            /* Normalize channel to [-1, 1] (128 = no displacement) */
            float norm_h = get_channel_value(map_pixel, h_channel) * 2.0f - 1.0f;
            float norm_v = get_channel_value(map_pixel, v_channel) * 2.0f - 1.0f;

            /* Displaced source coordinates */
            float src_x = x + norm_h * (float)max_h;
            float src_y = y + norm_v * (float)max_v;

            /* Sample with bilinear interpolation */
            uint8_t *out_pixel = output + (y * w + x) * 4;
            if (wrap)
                bilinear_sample_wrap(source, w, h, src_x, src_y, out_pixel);
            else
                bilinear_sample_clamp(source, w, h, src_x, src_y, out_pixel);
        }
    }

    /* Replace the frame image with our output */
    mlt_frame_set_image(a_frame, output, size, mlt_pool_release);
    *image = output;

    return 0;
}

/** Displacement map transition processing. */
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
mlt_transition transition_displacement_map_init(mlt_profile profile,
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
        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "max_horizontal", 0.0);
        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "max_vertical", 0.0);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "horizontal_channel", 0);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "vertical_channel", 1);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "wrap_pixels", 0);

        return transition;
    }
    return NULL;
}
