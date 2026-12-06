/*
 * transition_set_matte.c -- use a channel from track B as matte for track A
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

/* "Use For Matte" channel enum — matches AE ADBE Set Matte3 */
#define MATTE_RED        1
#define MATTE_GREEN      2
#define MATTE_BLUE       3
#define MATTE_ALPHA      4
#define MATTE_LUMINANCE  5
#define MATTE_HUE        6
#define MATTE_LIGHTNESS  7
#define MATTE_SATURATION 8
#define MATTE_FULL       9

/** Clamp an integer to [0, max]. */
static inline int clampi(int v, int max)
{
    if (v < 0) return 0;
    if (v > max) return max;
    return v;
}

/** Convert RGB to HSL, return component.
 *  r, g, b in [0,255]. Returns [0,255] for the requested component. */
static inline uint8_t rgb_to_hsl_component(uint8_t r, uint8_t g, uint8_t b, int component)
{
    float rf = r / 255.0f;
    float gf = g / 255.0f;
    float bf = b / 255.0f;

    float cmax = rf > gf ? (rf > bf ? rf : bf) : (gf > bf ? gf : bf);
    float cmin = rf < gf ? (rf < bf ? rf : bf) : (gf < bf ? gf : bf);
    float delta = cmax - cmin;

    float h = 0.0f, s = 0.0f, l = (cmax + cmin) * 0.5f;

    if (delta > 0.0f) {
        s = (l > 0.5f) ? delta / (2.0f - cmax - cmin) : delta / (cmax + cmin);

        if (cmax == rf)
            h = fmodf((gf - bf) / delta, 6.0f);
        else if (cmax == gf)
            h = (bf - rf) / delta + 2.0f;
        else
            h = (rf - gf) / delta + 4.0f;

        h /= 6.0f;
        if (h < 0.0f) h += 1.0f;
    }

    switch (component) {
    case MATTE_HUE:
        return (uint8_t)(h * 255.0f + 0.5f);
    case MATTE_LIGHTNESS:
        return (uint8_t)(l * 255.0f + 0.5f);
    case MATTE_SATURATION:
        return (uint8_t)(s * 255.0f + 0.5f);
    default:
        return 0;
    }
}

/** Extract matte value [0,255] from a pixel for the given channel. */
static inline uint8_t get_matte_value(const uint8_t *pixel, int channel)
{
    switch (channel) {
    case MATTE_RED:
        return pixel[0];
    case MATTE_GREEN:
        return pixel[1];
    case MATTE_BLUE:
        return pixel[2];
    case MATTE_ALPHA:
        return pixel[3];
    case MATTE_LUMINANCE:
        return (uint8_t)(0.2126f * pixel[0] + 0.7152f * pixel[1] + 0.0722f * pixel[2] + 0.5f);
    case MATTE_HUE:
    case MATTE_LIGHTNESS:
    case MATTE_SATURATION:
        return rgb_to_hsl_component(pixel[0], pixel[1], pixel[2], channel);
    case MATTE_FULL:
        return 255;
    default:
        return 255;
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
    mlt_frame b_frame = mlt_frame_pop_frame(a_frame);
    mlt_transition transition = mlt_frame_pop_service(a_frame);
    mlt_properties properties = MLT_TRANSITION_PROPERTIES(transition);

    int use_for_matte = mlt_properties_get_int(properties, "use_for_matte");
    int invert_matte = mlt_properties_get_int(properties, "invert_matte");
    int stretch_matte = mlt_properties_get_int(properties, "stretch_matte");
    int composite_original = mlt_properties_get_int(properties, "composite_with_original");
    int premultiply = mlt_properties_get_int(properties, "premultiply_matte");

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

    uint8_t *source = *image;
    int pixel_count = w * h;

    for (int i = 0; i < pixel_count; i++) {
        int x = i % w;
        int y = i / w;

        /* Map coordinates */
        int mx, my;
        if (stretch_matte) {
            mx = (map_w == w) ? x : (int)(x * (float)map_w / w);
            my = (map_h == h) ? y : (int)(y * (float)map_h / h);
        } else {
            /* Center matte */
            mx = x - (w - map_w) / 2;
            my = y - (h - map_h) / 2;
            if (mx < 0 || mx >= map_w || my < 0 || my >= map_h) {
                /* Outside matte bounds: alpha = 0 */
                source[i * 4 + 3] = 0;
                continue;
            }
        }
        mx = clampi(mx, map_w - 1);
        my = clampi(my, map_h - 1);

        const uint8_t *map_pixel = image_b + (my * map_w + mx) * 4;

        uint8_t matte = get_matte_value(map_pixel, use_for_matte);

        if (invert_matte)
            matte = 255 - matte;

        /* Premultiply: matte *= map_pixel alpha */
        if (premultiply)
            matte = (uint8_t)((matte * map_pixel[3]) / 255);

        /* Composite with original: AND with existing alpha */
        if (composite_original)
            matte = (uint8_t)((matte * source[i * 4 + 3]) / 255);

        source[i * 4 + 3] = matte;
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

mlt_transition transition_set_matte_init(mlt_profile profile,
                                         mlt_service_type type,
                                         const char *id,
                                         char *arg)
{
    mlt_transition transition = mlt_transition_new();
    if (transition != NULL) {
        transition->process = transition_process;
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "_transition_type", 1);

        /* Defaults matching AE */
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "use_for_matte", MATTE_LUMINANCE);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "invert_matte", 0);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "stretch_matte", 1);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "composite_with_original", 0);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "premultiply_matte", 0);

        return transition;
    }
    return NULL;
}
