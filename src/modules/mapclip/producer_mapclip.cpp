/*
 * producer_mapclip.cpp -- Map Clip generator (thin wrapper)
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "mapclip_render.h"
#include "tile_provider.h"

extern "C" {
#include <framework/mlt_frame.h>
#include <framework/mlt_log.h>
#include <framework/mlt_pool.h>
#include <framework/mlt_producer.h>
}

#include <QApplication>
#include <QLocale>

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

static int producer_get_image(mlt_frame frame,
                              uint8_t **buffer,
                              mlt_image_format *format,
                              int *width,
                              int *height,
                              int writable)
{
    mlt_producer producer = (mlt_producer) mlt_frame_pop_service(frame);
    if (!ensureQApp(MLT_PRODUCER_SERVICE(producer)))
        return 1;

    mlt_service_lock(MLT_PRODUCER_SERVICE(producer));

    MapRenderContext ctx;
    ctx.props = MLT_PRODUCER_PROPERTIES(producer);
    ctx.position = mlt_frame_get_position(frame);
    ctx.length = mlt_producer_get_length(producer);
    ctx.profile = mlt_service_profile(MLT_PRODUCER_SERVICE(producer));
    ctx.service = MLT_PRODUCER_SERVICE(producer);

    mapclip_private *pdata = mapclip_get_or_init_pdata(ctx.props);
    int result = mapclip_render_image(ctx, pdata, buffer, format, width, height);

    mlt_frame_set_image(frame, *buffer, *width * *height * 4, mlt_pool_release);

    mlt_service_unlock(MLT_PRODUCER_SERVICE(producer));
    return result;
}

static int producer_get_frame(mlt_producer producer, mlt_frame_ptr frame, int index)
{
    *frame = mlt_frame_init(MLT_PRODUCER_SERVICE(producer));

    if (*frame) {
        mlt_properties frame_props = MLT_FRAME_PROPERTIES(*frame);

        mlt_frame_set_position(*frame, mlt_producer_position(producer));

        mlt_properties_set_int(frame_props, "progressive", 1);
        mlt_profile profile = mlt_service_profile(MLT_PRODUCER_SERVICE(producer));
        mlt_properties_set_double(frame_props, "aspect_ratio", mlt_profile_sar(profile));
        mlt_properties_set_int(frame_props, "meta.media.width", profile->width);
        mlt_properties_set_int(frame_props, "meta.media.height", profile->height);
        mlt_properties_set_int(frame_props, "format", mlt_image_rgba);

        mlt_frame_push_service(*frame, producer);
        mlt_frame_push_get_image(*frame, producer_get_image);
    }

    mlt_producer_prepare_next(producer);
    return 0;
}

static void producer_close(mlt_producer producer)
{
    mapclip_private *pdata
        = (mapclip_private *) mlt_properties_get_data(MLT_PRODUCER_PROPERTIES(producer),
                                                      "_mapclip",
                                                      nullptr);
    if (pdata)
        mapclip_destroy_pdata(pdata);
    producer->close = nullptr;
    mlt_producer_close(producer);
    free(producer);
}

extern "C" {

mlt_producer producer_mapclip_init(mlt_profile profile,
                                   mlt_service_type type,
                                   const char *id,
                                   char *arg)
{
    mlt_producer producer = (mlt_producer) calloc(1, sizeof(struct mlt_producer_s));
    if (!producer || mlt_producer_init(producer, nullptr) != 0) {
        free(producer);
        return nullptr;
    }

    producer->get_frame = producer_get_frame;
    producer->close = (mlt_destructor) producer_close;

    mapclip_set_defaults(MLT_PRODUCER_PROPERTIES(producer), profile);

    return producer;
}

} // extern "C"
