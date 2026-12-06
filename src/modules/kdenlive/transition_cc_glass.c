/*
 * transition_cc_glass.c -- glass distortion using bump map from another track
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

/* "Using" channel enum — matches AE CC Glass */
#define USING_RED       1
#define USING_GREEN     2
#define USING_LIGHTNESS 3
#define USING_ALPHA     4

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline int clampi(int v, int max)
{
    if (v < 0) return 0;
    if (v > max) return max;
    return v;
}

/** Extract bump value [0,255] from pixel for the given channel. */
static inline uint8_t get_bump_value(const uint8_t *pixel, int channel)
{
    switch (channel) {
    case USING_RED:
        return pixel[0];
    case USING_GREEN:
        return pixel[1];
    case USING_LIGHTNESS:
        return (uint8_t)(0.2126f * pixel[0] + 0.7152f * pixel[1] + 0.0722f * pixel[2] + 0.5f);
    case USING_ALPHA:
        return pixel[3];
    default:
        return (uint8_t)(0.2126f * pixel[0] + 0.7152f * pixel[1] + 0.0722f * pixel[2] + 0.5f);
    }
}

/** Bilinear sample from an RGBA image with clamping. */
static inline void bilinear_sample(const uint8_t *src, int w, int h,
                                   float fx, float fy, uint8_t *out)
{
    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    float dx = fx - x0;
    float dy = fy - y0;

    int x0c = clampi(x0, w - 1);
    int x1c = clampi(x0 + 1, w - 1);
    int y0c = clampi(y0, h - 1);
    int y1c = clampi(y0 + 1, h - 1);

    const uint8_t *p00 = src + (y0c * w + x0c) * 4;
    const uint8_t *p10 = src + (y0c * w + x1c) * 4;
    const uint8_t *p01 = src + (y1c * w + x0c) * 4;
    const uint8_t *p11 = src + (y1c * w + x1c) * 4;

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

    double displacement = mlt_properties_anim_get_double(properties, "displacement", position, length);
    double softness = mlt_properties_anim_get_double(properties, "softness", position, length);
    double light_dir = mlt_properties_anim_get_double(properties, "light_direction", position, length);
    double light_intensity = mlt_properties_anim_get_double(properties, "light_intensity", position, length);
    int using_channel = mlt_properties_get_int(properties, "using");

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
    if (displacement <= 0.0 && light_intensity <= 0.0)
        return 0;

    const uint8_t *source = *image;

    /* Build bump map: extract channel values from B, resample to A size */
    float *bump = mlt_pool_alloc(w * h * sizeof(float));
    if (!bump)
        return 1;

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int mx = (map_w == w) ? x : (int)(x * (float)map_w / w);
            int my = (map_h == h) ? y : (int)(y * (float)map_h / h);
            mx = clampi(mx, map_w - 1);
            my = clampi(my, map_h - 1);
            bump[y * w + x] = get_bump_value(image_b + (my * map_w + mx) * 4, using_channel) / 255.0f;
        }
    }

    /* Apply softness (simple box blur on bump map) */
    if (softness > 0.0) {
        int blur_r = (int)(softness / 2.0 + 0.5);
        if (blur_r > 0) {
            float *tmp = mlt_pool_alloc(w * h * sizeof(float));
            if (tmp) {
                /* Horizontal pass */
                for (int y = 0; y < h; y++) {
                    float sum = 0;
                    int count = 0;
                    for (int x = 0; x <= blur_r && x < w; x++) {
                        sum += bump[y * w + x];
                        count++;
                    }
                    for (int x = 0; x < w; x++) {
                        tmp[y * w + x] = sum / count;
                        int right = x + blur_r + 1;
                        if (right < w) { sum += bump[y * w + right]; count++; }
                        int left = x - blur_r;
                        if (left >= 0) { sum -= bump[y * w + left]; count--; }
                    }
                }
                /* Vertical pass */
                for (int x = 0; x < w; x++) {
                    float sum = 0;
                    int count = 0;
                    for (int y = 0; y <= blur_r && y < h; y++) {
                        sum += tmp[y * w + x];
                        count++;
                    }
                    for (int y = 0; y < h; y++) {
                        bump[y * w + x] = sum / count;
                        int bottom = y + blur_r + 1;
                        if (bottom < h) { sum += tmp[bottom * w + x]; count++; }
                        int top = y - blur_r;
                        if (top >= 0) { sum -= tmp[top * w + x]; count--; }
                    }
                }
                mlt_pool_release(tmp);
            }
        }
    }

    /* Allocate output */
    int size = w * h * 4;
    uint8_t *output = mlt_pool_alloc(size);
    if (!output) {
        mlt_pool_release(bump);
        return 1;
    }

    /* Light direction vector */
    float light_rad = (float)(light_dir * M_PI / 180.0);
    float lx = cosf(light_rad);
    float ly = sinf(light_rad);
    float light_scale = (float)(light_intensity / 100.0);

    /* Per-pixel: compute gradient from bump, apply displacement + lighting */
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            /* Gradient (Sobel-like: central difference) */
            float bx0 = (x > 0) ? bump[y * w + (x - 1)] : bump[y * w + x];
            float bx1 = (x < w - 1) ? bump[y * w + (x + 1)] : bump[y * w + x];
            float by0 = (y > 0) ? bump[(y - 1) * w + x] : bump[y * w + x];
            float by1 = (y < h - 1) ? bump[(y + 1) * w + x] : bump[y * w + x];

            float gx = (bx1 - bx0) * 0.5f;
            float gy = (by1 - by0) * 0.5f;

            /* Displacement: shift source coordinates by gradient */
            float disp = (float)displacement;
            float src_x = x + gx * disp;
            float src_y = y + gy * disp;

            /* Sample source with bilinear interpolation */
            uint8_t pixel[4];
            bilinear_sample(source, w, h, src_x, src_y, pixel);

            /* Lighting: dot product of gradient normal with light direction */
            float shade = (gx * lx + gy * ly) * light_scale;

            /* Apply lighting to RGB */
            for (int c = 0; c < 3; c++) {
                int v = pixel[c] + (int)(shade * 255.0f);
                pixel[c] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
            }

            uint8_t *out = output + (y * w + x) * 4;
            out[0] = pixel[0];
            out[1] = pixel[1];
            out[2] = pixel[2];
            out[3] = pixel[3];
        }
    }

    mlt_frame_set_image(a_frame, output, size, mlt_pool_release);
    *image = output;

    mlt_pool_release(bump);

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

mlt_transition transition_cc_glass_init(mlt_profile profile,
                                        mlt_service_type type,
                                        const char *id,
                                        char *arg)
{
    mlt_transition transition = mlt_transition_new();
    if (transition != NULL) {
        transition->process = transition_process;
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "_transition_type", 1);

        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "displacement", 20.0);
        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "softness", 0.0);
        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "light_direction", 0.0);
        mlt_properties_set_double(MLT_TRANSITION_PROPERTIES(transition), "light_intensity", 100.0);
        mlt_properties_set_int(MLT_TRANSITION_PROPERTIES(transition), "using", USING_LIGHTNESS);

        return transition;
    }
    return NULL;
}
