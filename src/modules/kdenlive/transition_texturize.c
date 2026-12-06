/*
 * transition_texturize.c -- emboss-like overlay using texture from another track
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

/* Texture placement */
#define PLACEMENT_TILE   1
#define PLACEMENT_CENTER 2

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline int clampi(int v, int max)
{
    if (v < 0) return 0;
    if (v > max) return max;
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

    double light_dir = mlt_properties_anim_get_double(properties, "light_direction", position, length);
    double contrast = mlt_properties_anim_get_double(properties, "texture_contrast", position, length);
    int placement = mlt_properties_get_int(properties, "texture_placement");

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

    /* Light direction decomposed */
    float light_rad = (float)(light_dir * M_PI / 180.0);
    float lx = cosf(light_rad);
    float ly = sinf(light_rad);
    float con = (float)contrast;

    /* Per-pixel emboss from texture, modulate source */
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            /* Map coordinates based on placement */
            int mx, my;
            if (placement == PLACEMENT_TILE) {
                mx = x % map_w;
                my = y % map_h;
                if (mx < 0) mx += map_w;
                if (my < 0) my += map_h;
            } else {
                /* Center */
                mx = x - (w - map_w) / 2;
                my = y - (h - map_h) / 2;
                if (mx < 0 || mx >= map_w || my < 0 || my >= map_h) {
                    /* Outside texture: no modulation */
                    continue;
                }
            }

            /* Get luminance at surrounding pixels for gradient */
            int mx0 = (mx > 0) ? mx - 1 : mx;
            int mx1 = (mx < map_w - 1) ? mx + 1 : mx;
            int my0 = (my > 0) ? my - 1 : my;
            int my1 = (my < map_h - 1) ? my + 1 : my;

            const uint8_t *pl = image_b + (my * map_w + mx0) * 4;
            const uint8_t *pr = image_b + (my * map_w + mx1) * 4;
            const uint8_t *pt = image_b + (my0 * map_w + mx) * 4;
            const uint8_t *pb = image_b + (my1 * map_w + mx) * 4;

            float luma_l = (0.2126f * pl[0] + 0.7152f * pl[1] + 0.0722f * pl[2]) / 255.0f;
            float luma_r = (0.2126f * pr[0] + 0.7152f * pr[1] + 0.0722f * pr[2]) / 255.0f;
            float luma_t = (0.2126f * pt[0] + 0.7152f * pt[1] + 0.0722f * pt[2]) / 255.0f;
            float luma_b = (0.2126f * pb[0] + 0.7152f * pb[1] + 0.0722f * pb[2]) / 255.0f;

            float gx = (luma_r - luma_l) * 0.5f;
            float gy = (luma_b - luma_t) * 0.5f;

            /* Emboss: dot product with light direction, scaled by contrast */
            float emboss = (gx * lx + gy * ly) * con;

            /* Modulate source RGB */
            uint8_t *pix = source + (y * w + x) * 4;
            for (int c = 0; c < 3; c++) {
                int v = pix[c] + (int)(emboss * 255.0f);
                pix[c] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
            }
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

mlt_transition transition_texturize_init(mlt_profile profile,
                                         mlt_service_type type,
                                         const char *id,
                                         char *arg)
{
    mlt_transition transition = mlt_transition_new();
    if (transition != NULL) {
        transition->process = transition_process;
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "_transition_type", 1);

        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "light_direction", 315.0);
        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "texture_contrast", 1.0);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "texture_placement", PLACEMENT_TILE);

        return transition;
    }
    return NULL;
}
