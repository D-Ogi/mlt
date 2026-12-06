/*
 * transition_calculations.c -- per-channel blend from two layers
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

/* Channel selection for input/second layer */
#define CH_RGBA  1
#define CH_RED   2
#define CH_GREEN 3
#define CH_BLUE  4
#define CH_ALPHA 5
#define CH_GRAY  6

/* Blend modes — same as compound_arithmetic */
#define OP_COPY       1
#define OP_ADD        2
#define OP_SUBTRACT   3
#define OP_MULTIPLY   4
#define OP_DIFFERENCE 5
#define OP_LIGHTEN    6
#define OP_DARKEN     7
#define OP_SCREEN     8
#define OP_OVERLAY    9
#define OP_HARD_LIGHT 10
#define OP_SOFT_LIGHT 11
#define OP_EXCLUSION  12

static inline int clampi(int v, int max)
{
    if (v < 0) return 0;
    if (v > max) return max;
    return v;
}

/** Extract a single channel value from an RGBA pixel. */
static inline uint8_t extract_channel(const uint8_t *pixel, int channel)
{
    switch (channel) {
    case CH_RED:   return pixel[0];
    case CH_GREEN: return pixel[1];
    case CH_BLUE:  return pixel[2];
    case CH_ALPHA: return pixel[3];
    case CH_GRAY:
        return (uint8_t)(0.2126f * pixel[0] + 0.7152f * pixel[1] + 0.0722f * pixel[2] + 0.5f);
    default: /* CH_RGBA — not used for single extraction */
        return pixel[0];
    }
}

static inline int blend_channel(int a, int b, int op)
{
    float af, bf, r;

    switch (op) {
    case OP_COPY:       return b;
    case OP_ADD:        return a + b;
    case OP_SUBTRACT:   return a - b;
    case OP_MULTIPLY:   return (a * b) / 255;
    case OP_DIFFERENCE: return abs(a - b);
    case OP_LIGHTEN:    return a > b ? a : b;
    case OP_DARKEN:     return a < b ? a : b;
    case OP_SCREEN:     return 255 - ((255 - a) * (255 - b)) / 255;
    case OP_OVERLAY:
        af = a / 255.0f; bf = b / 255.0f;
        r = (af < 0.5f) ? 2.0f * af * bf : 1.0f - 2.0f * (1.0f - af) * (1.0f - bf);
        return (int)(r * 255.0f + 0.5f);
    case OP_HARD_LIGHT:
        af = a / 255.0f; bf = b / 255.0f;
        r = (bf < 0.5f) ? 2.0f * af * bf : 1.0f - 2.0f * (1.0f - af) * (1.0f - bf);
        return (int)(r * 255.0f + 0.5f);
    case OP_SOFT_LIGHT:
        af = a / 255.0f; bf = b / 255.0f;
        if (bf <= 0.5f)
            r = af - (1.0f - 2.0f * bf) * af * (1.0f - af);
        else
            r = af + (2.0f * bf - 1.0f) * (sqrtf(af) - af);
        return (int)(r * 255.0f + 0.5f);
    case OP_EXCLUSION:
        return a + b - (2 * a * b) / 255;
    default:
        return a;
    }
}

static int transition_get_image(mlt_frame a_frame,
                                uint8_t **image,
                                mlt_image_format *format,
                                int *width,
                                int *height,
                                int writable)
{
    mlt_frame b_frame = mlt_frame_pop_frame(a_frame);
    mlt_transition transition = mlt_frame_pop_service(a_frame);
    mlt_properties properties = MLT_TRANSITION_PROPERTIES(transition);

    int input_channel = mlt_properties_get_int(properties, "input_channel");
    int second_channel = mlt_properties_get_int(properties, "second_layer_channel");
    int blending_mode = mlt_properties_get_int(properties, "blending_mode");
    int stretch = mlt_properties_get_int(properties, "stretch_second");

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

    uint8_t *source = *image;
    int pixel_count = w * h;

    for (int i = 0; i < pixel_count; i++) {
        int x = i % w;
        int y = i / w;

        int mx, my;
        if (stretch) {
            mx = (map_w == w) ? x : (int)(x * (float)map_w / w);
            my = (map_h == h) ? y : (int)(y * (float)map_h / h);
        } else {
            mx = x % map_w;
            my = y % map_h;
        }
        mx = clampi(mx, map_w - 1);
        my = clampi(my, map_h - 1);

        uint8_t *pix_a = source + i * 4;
        const uint8_t *pix_b = image_b + (my * map_w + mx) * 4;

        if (input_channel == CH_RGBA && second_channel == CH_RGBA) {
            /* Full RGBA blend */
            for (int c = 0; c < 4; c++) {
                int result = blend_channel(pix_a[c], pix_b[c], blending_mode);
                pix_a[c] = (uint8_t)(result < 0 ? 0 : (result > 255 ? 255 : result));
            }
        } else {
            /* Single-channel extraction and blend */
            uint8_t val_a = (input_channel == CH_RGBA) ? pix_a[0] : extract_channel(pix_a, input_channel);
            uint8_t val_b = (second_channel == CH_RGBA) ? pix_b[0] : extract_channel(pix_b, second_channel);

            int result = blend_channel(val_a, val_b, blending_mode);
            uint8_t out = (uint8_t)(result < 0 ? 0 : (result > 255 ? 255 : result));

            /* Output to all RGB channels (grayscale) and keep alpha */
            pix_a[0] = out;
            pix_a[1] = out;
            pix_a[2] = out;
            /* alpha stays unchanged when doing single-channel calc */
        }
    }

    return 0;
}

static mlt_frame transition_process(mlt_transition transition,
                                    mlt_frame a_frame,
                                    mlt_frame b_frame)
{
    mlt_frame_push_service(a_frame, transition);
    mlt_frame_push_frame(a_frame, b_frame);
    mlt_frame_push_get_image(a_frame, transition_get_image);
    return a_frame;
}

mlt_transition transition_calculations_init(mlt_profile profile,
                                            mlt_service_type type,
                                            const char *id,
                                            char *arg)
{
    mlt_transition transition = mlt_transition_new();
    if (transition != NULL) {
        transition->process = transition_process;
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "_transition_type", 1);

        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "input_channel", CH_RGBA);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "second_layer_channel", CH_RGBA);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "blending_mode", OP_ADD);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "stretch_second", 1);

        return transition;
    }
    return NULL;
}
