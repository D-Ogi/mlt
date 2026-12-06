/*
 * filter_mapclip.cpp -- Map Clip filter: tiled basemap + overlays as effect
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "mapclip_render.h"

extern "C" {
#include <framework/mlt_filter.h>
#include <framework/mlt_frame.h>
#include <framework/mlt_log.h>
#include <framework/mlt_pool.h>
}

#include <QApplication>
#include <QLocale>
#include <cstring>

static bool ensureQApp(mlt_service service)
{
    if (!qApp) {
#if defined(Q_OS_WIN) && defined(NODEPLOY)
        QCoreApplication::addLibraryPath(QString(mlt_environment("MLT_APPDIR"))
                                         + QStringLiteral("/bin"));
#endif
        if (!mlt_properties_get(mlt_global_properties(), "qt_argv"))
            mlt_properties_set(mlt_global_properties(), "qt_argv", "MLT");
        static int argc = 1;
        static char *argv[] = {mlt_properties_get(mlt_global_properties(), "qt_argv")};
        new QApplication(argc, argv);
        const char *localename = mlt_properties_get_lcnumeric(MLT_SERVICE_PROPERTIES(service));
        QLocale::setDefault(QLocale(localename));
    }
    return true;
}

/** Alpha-composite src (RGBA) over dst (RGBA) in-place. Standard Porter-Duff "over". */
static void composite_rgba(const uint8_t *src, uint8_t *dst, int width, int height)
{
    int count = width * height;
    for (int i = 0; i < count; i++) {
        int idx = i * 4;
        int sa = src[idx + 3];
        if (sa == 0)
            continue;
        if (sa == 255) {
            memcpy(dst + idx, src + idx, 4);
            continue;
        }
        int da = dst[idx + 3];
        int inv_sa = 255 - sa;
        dst[idx + 0] = (src[idx + 0] * sa + dst[idx + 0] * inv_sa) / 255;
        dst[idx + 1] = (src[idx + 1] * sa + dst[idx + 1] * inv_sa) / 255;
        dst[idx + 2] = (src[idx + 2] * sa + dst[idx + 2] * inv_sa) / 255;
        dst[idx + 3] = sa + da * inv_sa / 255;
    }
}

static int filter_get_image(mlt_frame frame, uint8_t **image,
                            mlt_image_format *format, int *width, int *height,
                            int writable)
{
    mlt_filter filter = (mlt_filter) mlt_frame_pop_service(frame);
    if (!ensureQApp(MLT_FILTER_SERVICE(filter)))
        return 1;

    mlt_properties props = MLT_FILTER_PROPERTIES(filter);
    mlt_position position = mlt_filter_get_position(filter, frame);
    mlt_position length = mlt_filter_get_length2(filter, frame);

    int render_alpha = mlt_properties_anim_get_int(props, "render_alpha", position, length);

    // In overlay mode, get the input frame first so we can composite over it
    if (render_alpha) {
        *format = mlt_image_rgba;
        int error = mlt_frame_get_image(frame, image, format, width, height, 1);
        if (error)
            return error;
    }

    mlt_service_lock(MLT_FILTER_SERVICE(filter));

    MapRenderContext ctx;
    ctx.props = props;
    ctx.position = position;
    ctx.length = length;
    ctx.profile = mlt_service_profile(MLT_FILTER_SERVICE(filter));
    ctx.service = MLT_FILTER_SERVICE(filter);
    ctx.realtime = true; /* interactive preview: non-blocking tile fetch */

    mapclip_private *pdata = mapclip_get_or_init_pdata(ctx.props);

    if (render_alpha) {
        // Overlay mode: render map to temporary buffer, alpha-composite onto input
        uint8_t *map_buf = nullptr;
        mlt_image_format map_fmt = mlt_image_rgba;
        int result = mapclip_render_image(ctx, pdata, &map_buf, &map_fmt, width, height);
        if (result == 0 && map_buf) {
            composite_rgba(map_buf, *image, *width, *height);
            mlt_pool_release(map_buf);
        }
    } else {
        // Replace mode: map completely replaces the input frame
        int result = mapclip_render_image(ctx, pdata, image, format, width, height);
        if (result == 0) {
            mlt_frame_set_image(frame, *image, *width * *height * 4, mlt_pool_release);
        }
    }

    mlt_service_unlock(MLT_FILTER_SERVICE(filter));
    return 0;
}

static mlt_frame filter_process(mlt_filter filter, mlt_frame frame)
{
    mlt_frame_push_service(frame, filter);
    mlt_frame_push_get_image(frame, filter_get_image);
    return frame;
}

extern "C" {

mlt_filter filter_mapclip_init(mlt_profile profile, mlt_service_type type,
                               const char *id, char *arg)
{
    mlt_filter filter = mlt_filter_new();
    if (filter) {
        filter->process = filter_process;
        mapclip_set_defaults(MLT_FILTER_PROPERTIES(filter), profile);
    }
    return filter;
}

} // extern "C"
