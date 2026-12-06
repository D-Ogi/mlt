/*
 * transition_cc_image_wipe.c -- gradient-based wipe using map from another track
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

static inline int clampi(int v, int max)
{
    if (v < 0) return 0;
    if (v > max) return max;
    return v;
}

static inline float clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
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

    mlt_position position = mlt_transition_get_position(transition, a_frame);
    mlt_position length = mlt_transition_get_length(transition);

    double completion = mlt_properties_anim_get_double(properties, "completion", position, length);
    double softness = mlt_properties_anim_get_double(properties, "softness", position, length);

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

    /* Normalize: AE completion 0-100 → [0,1], softness 0-100 → [0,0.5] */
    float comp = (float)(completion / 100.0);
    float soft = (float)(softness / 200.0); /* half-range for each side */

    /* Early-out */
    if (comp <= 0.0f)
        return 0; /* fully visible */

    uint8_t *source = *image;
    int pixel_count = w * h;

    for (int i = 0; i < pixel_count; i++) {
        int x = i % w;
        int y = i / w;

        /* Map coordinates (always stretch gradient to fit) */
        int mx = (map_w == w) ? x : (int)(x * (float)map_w / w);
        int my = (map_h == h) ? y : (int)(y * (float)map_h / h);
        mx = clampi(mx, map_w - 1);
        my = clampi(my, map_h - 1);

        /* Gradient luminance from map */
        const uint8_t *mp = image_b + (my * map_w + mx) * 4;
        float luma = (0.2126f * mp[0] + 0.7152f * mp[1] + 0.0722f * mp[2]) / 255.0f;

        /* Compute alpha based on completion and softness.
         * AE CC Image Wipe: at completion=0 fully visible, completion=100 fully transparent.
         * Pixels with gradient value < completion are wiped out (transparent).
         * Softness blends the transition edge. */
        float alpha;
        float edge_low = comp - soft;
        float edge_high = comp + soft;

        if (luma <= edge_low)
            alpha = 0.0f; /* wiped: transparent */
        else if (luma >= edge_high)
            alpha = 1.0f; /* visible */
        else
            alpha = (luma - edge_low) / (edge_high - edge_low); /* smooth transition */

        /* If completion >= 1.0, everything is wiped */
        if (comp >= 1.0f)
            alpha = 0.0f;

        /* Multiply with existing alpha */
        uint8_t new_alpha = (uint8_t)(alpha * source[i * 4 + 3] + 0.5f);
        source[i * 4 + 3] = new_alpha;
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

mlt_transition transition_cc_image_wipe_init(mlt_profile profile,
                                             mlt_service_type type,
                                             const char *id,
                                             char *arg)
{
    mlt_transition transition = mlt_transition_new();
    if (transition != NULL) {
        transition->process = transition_process;
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "_transition_type", 1);

        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "completion", 0.0);
        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "softness", 0.0);

        return transition;
    }
    return NULL;
}
