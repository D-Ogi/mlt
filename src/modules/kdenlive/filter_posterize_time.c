/*
 * filter_posterize_time.c -- temporal frame-hold filter (AE Posterize Time)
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

#include <framework/mlt_filter.h>
#include <framework/mlt_frame.h>
#include <framework/mlt_log.h>
#include <framework/mlt_profile.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

static int get_image(mlt_frame frame,
                     uint8_t **image,
                     mlt_image_format *format,
                     int *width,
                     int *height,
                     int writable)
{
    int error;
    mlt_filter filter = mlt_frame_pop_service(frame);
    mlt_properties properties = MLT_FILTER_PROPERTIES(filter);
    mlt_position position = mlt_filter_get_position(filter, frame);
    mlt_position length = mlt_filter_get_length2(filter, frame);

    double target_fps
        = mlt_properties_anim_get_double(properties, "frame_rate", position, length);
    mlt_profile profile = mlt_service_profile(MLT_FILTER_SERVICE(filter));
    double project_fps = mlt_profile_fps(profile);

    /* Passthrough if target fps is invalid or >= project fps */
    if (target_fps <= 0 || target_fps >= project_fps) {
        return mlt_frame_get_image(frame, image, format, width, height, writable);
    }

    double interval = project_fps / target_fps;
    mlt_position pos = mlt_frame_get_position(frame);
    mlt_position snapped = (mlt_position) (floor((double) pos / interval) * interval);

    mlt_service_lock(MLT_FILTER_SERVICE(filter));

    mlt_frame cached_frame = mlt_properties_get_data(properties, "cached_frame", NULL);
    mlt_position cached_snapped = mlt_properties_get_int(properties, "cached_snapped");

    if (cached_frame && snapped == cached_snapped) {
        /* Serve from cache — skip upstream render entirely */
        mlt_service_unlock(MLT_FILTER_SERVICE(filter));

        /* Still need to call get_image to satisfy the frame contract,
         * but we overwrite the result with cached data */
        error = mlt_frame_get_image(frame, image, format, width, height, writable);
        if (!error) {
            mlt_properties cached_props = MLT_FRAME_PROPERTIES(cached_frame);
            int size = 0;
            void *data = mlt_properties_get_data(cached_props, "image", &size);
            if (data) {
                *width = mlt_properties_get_int(cached_props, "width");
                *height = mlt_properties_get_int(cached_props, "height");
                *format = mlt_properties_get_int(cached_props, "format");
                if (!size) {
                    size = mlt_image_format_size(*format, *width, *height, NULL);
                }
                *image = mlt_pool_alloc(size);
                memcpy(*image, data, size);
                mlt_frame_set_image(frame, *image, size, mlt_pool_release);

                data = mlt_frame_get_alpha_size(cached_frame, &size);
                if (data) {
                    if (!size) {
                        size = (*width) * (*height);
                    }
                    void *copy = mlt_pool_alloc(size);
                    memcpy(copy, data, size);
                    mlt_frame_set_alpha(frame, copy, size, mlt_pool_release);
                }
            }
        }
    } else {
        /* New interval — render upstream and cache */
        mlt_service_unlock(MLT_FILTER_SERVICE(filter));

        error = mlt_frame_get_image(frame, image, format, width, height, writable);
        if (!error) {
            mlt_service_lock(MLT_FILTER_SERVICE(filter));
            mlt_frame cloned = mlt_frame_clone(frame, 1);
            mlt_properties_set_data(properties,
                                    "cached_frame",
                                    cloned,
                                    0,
                                    (mlt_destructor) mlt_frame_close,
                                    NULL);
            mlt_properties_set_int(properties, "cached_snapped", snapped);
            mlt_service_unlock(MLT_FILTER_SERVICE(filter));
        }
    }
    return error;
}

static mlt_frame process(mlt_filter filter, mlt_frame frame)
{
    mlt_frame_push_service(frame, filter);
    mlt_frame_push_get_image(frame, get_image);
    return frame;
}

mlt_filter filter_posterize_time_init(mlt_profile profile,
                                      mlt_service_type type,
                                      const char *id,
                                      char *arg)
{
    mlt_filter filter = mlt_filter_new();
    if (filter) {
        filter->process = process;
        mlt_properties_set(MLT_FILTER_PROPERTIES(filter), "frame_rate", arg ? arg : "12");
    }
    return filter;
}
