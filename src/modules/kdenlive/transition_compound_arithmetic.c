/*
 * transition_compound_arithmetic.c -- per-pixel blend operations between two tracks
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

/* Operator enum — matches AE ADBE Compound Arithmetic */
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

/* Channel selection */
#define CHANNELS_RGBA     1
#define CHANNELS_RGB_ONLY 2
#define CHANNELS_ALPHA_ONLY 3

/* Overflow */
#define OVERFLOW_CLIP 1
#define OVERFLOW_WRAP 2

static inline int clampi(int v, int max)
{
    if (v < 0) return 0;
    if (v > max) return max;
    return v;
}

/** Blend one channel value. a, b in [0,255]. Returns result in [0,255] range
 *  (may exceed for clip/wrap handling). */
static inline int blend_channel(int a, int b, int op)
{
    float af, bf, r;

    switch (op) {
    case OP_COPY:
        return b;
    case OP_ADD:
        return a + b;
    case OP_SUBTRACT:
        return a - b;
    case OP_MULTIPLY:
        return (a * b) / 255;
    case OP_DIFFERENCE:
        return abs(a - b);
    case OP_LIGHTEN:
        return a > b ? a : b;
    case OP_DARKEN:
        return a < b ? a : b;
    case OP_SCREEN:
        return 255 - ((255 - a) * (255 - b)) / 255;
    case OP_OVERLAY:
        af = a / 255.0f;
        bf = b / 255.0f;
        r = (af < 0.5f) ? 2.0f * af * bf : 1.0f - 2.0f * (1.0f - af) * (1.0f - bf);
        return (int)(r * 255.0f + 0.5f);
    case OP_HARD_LIGHT:
        af = a / 255.0f;
        bf = b / 255.0f;
        r = (bf < 0.5f) ? 2.0f * af * bf : 1.0f - 2.0f * (1.0f - af) * (1.0f - bf);
        return (int)(r * 255.0f + 0.5f);
    case OP_SOFT_LIGHT:
        af = a / 255.0f;
        bf = b / 255.0f;
        /* Photoshop/W3C formula */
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

    int op = mlt_properties_get_int(properties, "operator");
    int channels = mlt_properties_get_int(properties, "operate_on_channels");
    int overflow = mlt_properties_get_int(properties, "overflow_behavior");
    int stretch = mlt_properties_get_int(properties, "stretch_second_source");
    int swap = mlt_properties_get_int(properties, "swap_inputs");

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

        /* Map coordinates */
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

        /* Determine actual A and B (possibly swapped) */
        const uint8_t *src1 = swap ? pix_b : pix_a;
        const uint8_t *src2 = swap ? pix_a : pix_b;
        uint8_t a_vals[4] = {src1[0], src1[1], src1[2], src1[3]};
        uint8_t b_vals[4] = {src2[0], src2[1], src2[2], src2[3]};

        /* Process channels based on selection */
        int do_rgb = (channels == CHANNELS_RGBA || channels == CHANNELS_RGB_ONLY);
        int do_alpha = (channels == CHANNELS_RGBA || channels == CHANNELS_ALPHA_ONLY);

        for (int c = 0; c < 4; c++) {
            int is_alpha = (c == 3);
            if ((is_alpha && !do_alpha) || (!is_alpha && !do_rgb)) {
                /* Don't process this channel — keep original A value */
                if (swap)
                    pix_a[c] = pix_a[c]; /* unchanged */
                continue;
            }

            int result = blend_channel(a_vals[c], b_vals[c], op);

            /* Overflow handling */
            if (overflow == OVERFLOW_WRAP)
                result = result & 0xFF;
            else
                result = result < 0 ? 0 : (result > 255 ? 255 : result);

            pix_a[c] = (uint8_t)result;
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

mlt_transition transition_compound_arithmetic_init(mlt_profile profile,
                                                   mlt_service_type type,
                                                   const char *id,
                                                   char *arg)
{
    mlt_transition transition = mlt_transition_new();
    if (transition != NULL) {
        transition->process = transition_process;
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "_transition_type", 1);

        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "operator", OP_ADD);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "operate_on_channels", CHANNELS_RGBA);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "overflow_behavior", OVERFLOW_CLIP);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "stretch_second_source", 1);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "swap_inputs", 0);

        return transition;
    }
    return NULL;
}
