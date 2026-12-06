/*
 * transition_difference_matte.c -- keying by comparing two layers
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

/**
 * Simple 1D box blur on an alpha buffer (single channel, uint8_t).
 * Horizontal pass: reads from src, writes to dst.
 * Vertical pass: reads from src, writes to dst.
 */
static void box_blur_h(const uint8_t *src, uint8_t *dst, int w, int h, int radius)
{
    if (radius <= 0) {
        memcpy(dst, src, w * h);
        return;
    }
    for (int y = 0; y < h; y++) {
        int sum = 0;
        int count = 0;
        /* Initialize window */
        for (int x = 0; x <= radius && x < w; x++) {
            sum += src[y * w + x];
            count++;
        }
        for (int x = 0; x < w; x++) {
            dst[y * w + x] = (uint8_t)(sum / count);
            /* Expand right */
            int right = x + radius + 1;
            if (right < w) {
                sum += src[y * w + right];
                count++;
            }
            /* Shrink left */
            int left = x - radius;
            if (left >= 0) {
                sum -= src[y * w + left];
                count--;
            }
        }
    }
}

static void box_blur_v(const uint8_t *src, uint8_t *dst, int w, int h, int radius)
{
    if (radius <= 0) {
        memcpy(dst, src, w * h);
        return;
    }
    for (int x = 0; x < w; x++) {
        int sum = 0;
        int count = 0;
        for (int y = 0; y <= radius && y < h; y++) {
            sum += src[y * w + x];
            count++;
        }
        for (int y = 0; y < h; y++) {
            dst[y * w + x] = (uint8_t)(sum / count);
            int bottom = y + radius + 1;
            if (bottom < h) {
                sum += src[bottom * w + x];
                count++;
            }
            int top = y - radius;
            if (top >= 0) {
                sum -= src[top * w + x];
                count--;
            }
        }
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

    mlt_position position = mlt_transition_get_position(transition, a_frame);
    mlt_position length = mlt_transition_get_length(transition);

    double tolerance = mlt_properties_anim_get_double(properties, "matching_tolerance", position, length);
    double softness = mlt_properties_anim_get_double(properties, "matching_softness", position, length);
    double blur_before = mlt_properties_anim_get_double(properties, "blur_before_difference", position, length);
    int stretch = mlt_properties_get_int(properties, "stretch_to_fit");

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

    /* Normalize tolerance/softness from AE percentage [0,100] to [0,1] range */
    float tol = (float)(tolerance / 100.0);
    float soft = (float)(softness / 100.0);

    /* Threshold values: below tol_low = opaque, above tol_high = transparent */
    float tol_low = tol;
    float tol_high = tol + soft;
    if (tol_high > 1.0f) tol_high = 1.0f;

    /* Blur radius for pre-blur */
    int blur_radius = (int)(blur_before + 0.5f);

    /* If we need to blur, apply box blur to both A and B into temp buffers.
     * We only blur the RGB channels for difference calculation. */
    uint8_t *blur_a = NULL;
    uint8_t *blur_b = NULL;
    uint8_t *blur_tmp = NULL;

    if (blur_radius > 0) {
        /* Allocate single-channel luminance buffers for blurred comparison */
        blur_a = mlt_pool_alloc(pixel_count);
        blur_b = mlt_pool_alloc(pixel_count);
        blur_tmp = mlt_pool_alloc(pixel_count > (map_w * map_h) ? pixel_count : (map_w * map_h));
        if (!blur_a || !blur_b || !blur_tmp) {
            if (blur_a) mlt_pool_release(blur_a);
            if (blur_b) mlt_pool_release(blur_b);
            if (blur_tmp) mlt_pool_release(blur_tmp);
            return 1;
        }

        /* Extract luminance from A */
        for (int i = 0; i < pixel_count; i++) {
            const uint8_t *p = source + i * 4;
            blur_a[i] = (uint8_t)(0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2] + 0.5f);
        }
        /* Blur A luma */
        box_blur_h(blur_a, blur_tmp, w, h, blur_radius);
        box_blur_v(blur_tmp, blur_a, w, h, blur_radius);

        /* Extract luminance from B (at its own dimensions) */
        int b_count = map_w * map_h;
        uint8_t *luma_b_raw = mlt_pool_alloc(b_count);
        if (!luma_b_raw) {
            mlt_pool_release(blur_a);
            mlt_pool_release(blur_b);
            mlt_pool_release(blur_tmp);
            return 1;
        }
        for (int i = 0; i < b_count; i++) {
            const uint8_t *p = image_b + i * 4;
            luma_b_raw[i] = (uint8_t)(0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2] + 0.5f);
        }
        box_blur_h(luma_b_raw, blur_tmp, map_w, map_h, blur_radius);
        box_blur_v(blur_tmp, luma_b_raw, map_w, map_h, blur_radius);

        /* Resample blurred B to A dimensions */
        for (int i = 0; i < pixel_count; i++) {
            int x = i % w;
            int y = i / w;
            int mx, my;
            if (stretch) {
                mx = (map_w == w) ? x : (int)(x * (float)map_w / w);
                my = (map_h == h) ? y : (int)(y * (float)map_h / h);
            } else {
                mx = x; my = y;
            }
            mx = clampi(mx, map_w - 1);
            my = clampi(my, map_h - 1);
            blur_b[i] = luma_b_raw[my * map_w + mx];
        }
        mlt_pool_release(luma_b_raw);
    }

    /* Per-pixel: compute color difference and derive alpha */
    for (int i = 0; i < pixel_count; i++) {
        int x = i % w;
        int y = i / w;

        float diff;

        if (blur_radius > 0) {
            /* Use blurred luminance difference */
            diff = fabsf((float)blur_a[i] - (float)blur_b[i]) / 255.0f;
        } else {
            /* Direct RGB difference */
            int mx, my;
            if (stretch) {
                mx = (map_w == w) ? x : (int)(x * (float)map_w / w);
                my = (map_h == h) ? y : (int)(y * (float)map_h / h);
            } else {
                mx = x; my = y;
            }
            mx = clampi(mx, map_w - 1);
            my = clampi(my, map_h - 1);

            const uint8_t *pa = source + i * 4;
            const uint8_t *pb = image_b + (my * map_w + mx) * 4;

            float dr = (float)(pa[0] - pb[0]) / 255.0f;
            float dg = (float)(pa[1] - pb[1]) / 255.0f;
            float db = (float)(pa[2] - pb[2]) / 255.0f;
            diff = sqrtf(dr * dr + dg * dg + db * db) / 1.7320508f; /* normalize by sqrt(3) */
        }

        /* Map difference to alpha: similar pixels → transparent, different → opaque */
        float alpha;
        if (diff <= tol_low)
            alpha = 0.0f; /* identical → keyed out */
        else if (diff >= tol_high)
            alpha = 1.0f; /* different → keep */
        else
            alpha = (diff - tol_low) / (tol_high - tol_low);

        /* Multiply with existing alpha */
        uint8_t new_alpha = (uint8_t)(alpha * source[i * 4 + 3] + 0.5f);
        source[i * 4 + 3] = new_alpha;
    }

    if (blur_a) mlt_pool_release(blur_a);
    if (blur_b) mlt_pool_release(blur_b);
    if (blur_tmp) mlt_pool_release(blur_tmp);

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

mlt_transition transition_difference_matte_init(mlt_profile profile,
                                                mlt_service_type type,
                                                const char *id,
                                                char *arg)
{
    mlt_transition transition = mlt_transition_new();
    if (transition != NULL) {
        transition->process = transition_process;
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "_transition_type", 1);

        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "matching_tolerance", 10.0);
        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "matching_softness", 10.0);
        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "blur_before_difference", 0.0);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "stretch_to_fit", 1);

        return transition;
    }
    return NULL;
}
