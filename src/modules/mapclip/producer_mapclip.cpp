/*
 * producer_mapclip.cpp -- Map Clip generator: tiled basemap + overlays
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "producer_mapclip.h"
#include "tile_provider.h"

extern "C" {
#include <framework/mlt_frame.h>
#include <framework/mlt_log.h>
#include <framework/mlt_pool.h>
#include <framework/mlt_producer.h>
}

#include <QApplication>
#include <QImage>
#include <QLocale>
#include <QPainter>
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

    mlt_properties props = MLT_PRODUCER_PROPERTIES(producer);
    mlt_service_lock(MLT_PRODUCER_SERVICE(producer));

    /* Lazy-init Qt objects (must happen after QApplication exists) */
    mapclip_private *pdata = (mapclip_private *) mlt_properties_get_data(props, "_mapclip", nullptr);
    if (!pdata) {
        pdata = new mapclip_private();
        const char *url = mlt_properties_get(props, "provider_url_template");
        pdata->cache = new TileCache(url ? QString::fromUtf8(url) : QString());
        pdata->fetcher = new TileFetcher(pdata->cache);
        pdata->compositor = new MapCompositor();
        pdata->overlay = new OverlayRenderer();
        pdata->hillshade = new HillshadeRenderer();
        pdata->demCache = new TileCache(QStringLiteral(
            "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png"));
        pdata->demFetcher = new TileFetcher(pdata->demCache);
        pdata->last_gpx_path[0] = '\0';
        pdata->last_marker_icon_path[0] = '\0';
        pdata->last_mbtiles_path[0] = '\0';
        mlt_properties_set_data(props, "_mapclip", pdata, 0, nullptr, nullptr);
    }

    mlt_position position = mlt_frame_get_position(frame);
    mlt_position length = mlt_producer_get_length(producer);

    /* Read animated properties */
    double center_lat = mlt_properties_anim_get_double(props, "center_lat", position, length);
    double center_lon = mlt_properties_anim_get_double(props, "center_lon", position, length);
    double zoom = mlt_properties_anim_get_double(props, "zoom", position, length);
    double bearing = mlt_properties_anim_get_double(props, "bearing", position, length);
    double pitch = mlt_properties_anim_get_double(props, "pitch", position, length);
    double route_progress = mlt_properties_anim_get_double(props, "route_progress", position, length);
    int render_alpha = mlt_properties_anim_get_int(props, "render_alpha", position, length);

    /* Clamp values */
    zoom = qBound(1.0, zoom, 20.0);
    bearing = fmod(bearing, 360.0);
    if (bearing < 0) bearing += 360.0;
    pitch = qBound(0.0, pitch, 60.0);
    route_progress = qBound(0.0, route_progress / 100.0, 1.0); /* Property is 0-100, internal is 0-1 */

    /* Camera auto-follow: override center/zoom to track the route */
    const char *camera_mode = mlt_properties_get(props, "camera_mode");
    if (camera_mode && !strcmp(camera_mode, "follow") && pdata->overlay->hasRoute()) {
        auto [lon, lat] = pdata->overlay->positionAtProgress(route_progress);
        center_lon = lon;
        center_lat = lat;

        /* Auto-zoom: fit a window of ~500m around current position */
        double lookahead = mlt_properties_anim_get_double(props, "follow_lookahead", position, length);
        if (lookahead <= 0.0)
            lookahead = 500.0;
        auto bounds = pdata->overlay->boundsAroundProgress(route_progress, lookahead);

        /* Compute zoom to fit bounds in viewport */
        double latSpan = bounds.maxLat - bounds.minLat;
        double lonSpan = bounds.maxLon - bounds.minLon;
        mlt_profile profile_tmp = mlt_service_profile(MLT_PRODUCER_SERVICE(producer));
        int vpW = profile_tmp ? profile_tmp->width : 1920;
        int vpH = profile_tmp ? profile_tmp->height : 1080;

        /* zoom = log2(360 / span * imageSize / 256) */
        double zoomLat = (latSpan > 0) ? log2(180.0 / latSpan * vpH / 256.0) : 18.0;
        double zoomLon = (lonSpan > 0) ? log2(360.0 / lonSpan * vpW / 256.0) : 18.0;
        zoom = qBound(1.0, qMin(zoomLat, zoomLon) - 0.5, 18.0); /* -0.5 for padding */
    } else if (camera_mode && !strcmp(camera_mode, "overview") && pdata->overlay->hasRoute()) {
        /* Overview mode: fit the entire route in the viewport */
        auto bounds = pdata->overlay->boundsAroundProgress(0.5, 1e9);
        center_lon = (bounds.minLon + bounds.maxLon) / 2.0;
        center_lat = (bounds.minLat + bounds.maxLat) / 2.0;

        double latSpan = bounds.maxLat - bounds.minLat;
        double lonSpan = bounds.maxLon - bounds.minLon;
        mlt_profile profile_tmp = mlt_service_profile(MLT_PRODUCER_SERVICE(producer));
        int vpW = profile_tmp ? profile_tmp->width : 1920;
        int vpH = profile_tmp ? profile_tmp->height : 1080;

        double zoomLat = (latSpan > 0) ? log2(180.0 / latSpan * vpH / 256.0) : 18.0;
        double zoomLon = (lonSpan > 0) ? log2(360.0 / lonSpan * vpW / 256.0) : 18.0;
        zoom = qBound(1.0, qMin(zoomLat, zoomLon) - 1.0, 18.0); /* -1.0 for more padding */
    }

    mlt_profile profile = mlt_service_profile(MLT_PRODUCER_SERVICE(producer));
    if (*width <= 0)
        *width = profile ? profile->width : 1920;
    if (*height <= 0)
        *height = profile ? profile->height : 1080;

    *format = mlt_image_rgba;

    /* Update provider from preset or custom URL */
    const char *preset_id = mlt_properties_get(props, "provider_preset");
    if (preset_id && *preset_id && strcmp(preset_id, "custom") != 0) {
        const TileProvider *tp = TileProviderRegistry::byId(QString::fromUtf8(preset_id));
        if (tp) {
            pdata->cache->setProvider(tp->urlTemplate, tp->subdomains);
            /* Auto-set attribution from provider */
            if (!mlt_properties_get(props, "_attribution_override")
                || !*mlt_properties_get(props, "_attribution_override")) {
                mlt_properties_set(props,
                                   "attribution",
                                   tp->attribution.toUtf8().constData());
            }
        }
    } else {
        const char *url_template = mlt_properties_get(props, "provider_url_template");
        const char *subdomains = mlt_properties_get(props, "subdomains");
        if (url_template && *url_template) {
            pdata->cache->setProvider(QString::fromUtf8(url_template),
                                      subdomains ? QString::fromUtf8(subdomains) : QString());
        }
    }

    /* Update cache mode */
    const char *cache_mode_str = mlt_properties_get(props, "cache_mode");
    if (cache_mode_str) {
        if (!strcmp(cache_mode_str, "strict"))
            pdata->cache->setCacheMode(CacheMode::Strict);
        else if (!strcmp(cache_mode_str, "bypass"))
            pdata->cache->setCacheMode(CacheMode::Bypass);
        else
            pdata->cache->setCacheMode(CacheMode::Normal);
    }

    /* Load MBTiles if path changed */
    const char *mbtiles_path = mlt_properties_get(props, "mbtiles_path");
    if (mbtiles_path && *mbtiles_path && strcmp(mbtiles_path, pdata->last_mbtiles_path) != 0) {
        pdata->cache->loadMBTiles(QString::fromUtf8(mbtiles_path));
        snprintf(pdata->last_mbtiles_path, sizeof(pdata->last_mbtiles_path), "%s", mbtiles_path);
    } else if ((!mbtiles_path || !*mbtiles_path) && pdata->last_mbtiles_path[0]) {
        pdata->cache->closeMBTiles();
        pdata->last_mbtiles_path[0] = '\0';
    }

    /* Export cache to MBTiles (one-shot: set path, export, clear) */
    const char *export_path = mlt_properties_get(props, "mbtiles_export_path");
    if (export_path && *export_path) {
        const char *export_name = mlt_properties_get(props, "mbtiles_export_name");
        int n = pdata->cache->exportToMBTiles(
            QString::fromUtf8(export_path),
            (export_name && *export_name) ? QString::fromUtf8(export_name) : QString());
        mlt_properties_set_int(props, "mbtiles_export_result", n);
        mlt_properties_set(props, "mbtiles_export_path", "");
    }

    /* Load GPX if path changed (single-file backward compat) */
    const char *gpx_path = mlt_properties_get(props, "route_gpx_path");
    if (gpx_path && *gpx_path && strcmp(gpx_path, pdata->last_gpx_path) != 0) {
        pdata->overlay->loadGpx(QString::fromUtf8(gpx_path));
        snprintf(pdata->last_gpx_path, sizeof(pdata->last_gpx_path), "%s", gpx_path);
    }

    /* Load overlay_files: semicolon-separated list of GPX/GeoJSON paths */
    const char *overlay_files = mlt_properties_get(props, "overlay_files");
    if (overlay_files && *overlay_files)
        pdata->overlay->loadOverlayFiles(QString::fromUtf8(overlay_files));
    else
        pdata->overlay->clearAdditionalOverlays();

    /* Load SVG marker icon if path changed */
    const char *marker_icon = mlt_properties_get(props, "marker_icon_path");
    if (!marker_icon)
        marker_icon = "";
    if (strcmp(marker_icon, pdata->last_marker_icon_path) != 0) {
        pdata->overlay->setSvgMarkerIcon(QString::fromUtf8(marker_icon));
        snprintf(pdata->last_marker_icon_path,
                 sizeof(pdata->last_marker_icon_path),
                 "%s",
                 marker_icon);
    }

    /* Build viewport */
    MapViewport vp;
    vp.center_lon = center_lon;
    vp.center_lat = center_lat;
    vp.zoom = zoom;
    vp.bearing = bearing;
    vp.pitch = pitch;
    vp.width = *width;
    vp.height = *height;

    QImage result;

    if (render_alpha) {
        /* Overlay-only mode: transparent background */
        result = QImage(vp.width, vp.height, QImage::Format_ARGB32_Premultiplied);
        result.fill(Qt::transparent);
    } else {
        /* Fetch tiles */
        QVector<ViewportTile> tiles = TileMath::compute_visible_tiles(vp);
        if (pdata->cache->cacheMode() != CacheMode::Strict) {
            QVector<TileCoord> coords;
            coords.reserve(tiles.size());
            for (const auto &vt : tiles)
                coords.append(vt.coord);
            pdata->fetcher->ensureTiles(coords, 8000);
        }

        /* Composite flat map */
        result = pdata->compositor->renderFlat(vp, *pdata->cache);
    }

    /* Draw hillshade overlay */
    int hillshade_enabled = mlt_properties_anim_get_int(props, "hillshade_enabled", position, length);
    if (hillshade_enabled && !render_alpha) {
        HillshadeParams hp;
        hp.azimuth = mlt_properties_anim_get_double(props, "hillshade_azimuth", position, length);
        hp.altitude = mlt_properties_anim_get_double(props, "hillshade_altitude", position, length);
        hp.opacity = mlt_properties_anim_get_double(props, "hillshade_opacity", position, length) / 100.0;
        hp.zFactor = mlt_properties_anim_get_double(props, "hillshade_z_factor", position, length);

        /* Update DEM provider URL if custom */
        const char *dem_url = mlt_properties_get(props, "hillshade_dem_url");
        if (dem_url && *dem_url)
            pdata->hillshade->setDemProvider(QString::fromUtf8(dem_url));

        /* Fetch DEM tiles for the current viewport */
        int demZoom = qBound(0, (int)std::floor(vp.zoom), 14);
        double demScale = std::pow(2.0, vp.zoom - demZoom);
        double centerTileX = TileMath::lon_to_tile_x(vp.center_lon, demZoom);
        double centerTileY = TileMath::lat_to_tile_y(vp.center_lat, demZoom);
        double tilePixelSize = TileMath::TILE_SIZE * demScale;
        int tilesX = (int)std::ceil(vp.width / tilePixelSize) / 2 + 2;
        int tilesY = (int)std::ceil(vp.height / tilePixelSize) / 2 + 2;
        int maxTile = (1 << demZoom) - 1;

        QVector<TileCoord> demCoords;
        for (int dy = -tilesY; dy <= tilesY; dy++) {
            for (int dx = -tilesX; dx <= tilesX; dx++) {
                int tx = qBound(0, (int)std::floor(centerTileX) + dx, maxTile);
                int ty = qBound(0, (int)std::floor(centerTileY) + dy, maxTile);
                demCoords.append(TileCoord{demZoom, tx, ty});
            }
        }
        if (pdata->demCache->cacheMode() != CacheMode::Strict)
            pdata->demFetcher->ensureTiles(demCoords, 8000);

        QImage hillshadeImg = pdata->hillshade->renderHillshade(vp, *pdata->demCache, hp);
        if (!hillshadeImg.isNull()) {
            QPainter hsPainter(&result);
            hsPainter.setOpacity(hp.opacity);
            hsPainter.setCompositionMode(QPainter::CompositionMode_Multiply);
            hsPainter.drawImage(0, 0, hillshadeImg);
            hsPainter.end();
        }
    }

    /* Draw overlays */
    if (pdata->overlay->hasRoute()) {
        RouteStyle rs;
        mlt_color rc = mlt_properties_get_color(props, "route_color");
        rs.color = QColor(rc.r, rc.g, rc.b, rc.a);
        rs.width = mlt_properties_anim_get_double(props, "route_width", position, length);
        rs.progress = route_progress;
        rs.glowWidth = mlt_properties_anim_get_double(props, "route_glow_width", position, length);
        /* Pulse phase: cycles once per second at profile fps */
        mlt_profile prof = mlt_service_profile(MLT_PRODUCER_SERVICE(producer));
        double fps = prof ? mlt_profile_fps(prof) : 25.0;
        rs.nowDotPulsePhase = fmod((double) position / fps, 1.0);
        pdata->overlay->drawRoute(result, vp, rs);
    }

    if (pdata->overlay->hasMarkers() && mlt_properties_get_int(props, "markers_enabled")) {
        MarkerStyle ms;
        mlt_color mc = mlt_properties_get_color(props, "marker_color");
        ms.pinColor = QColor(mc.r, mc.g, mc.b, mc.a);
        ms.showLabels = mlt_properties_get_int(props, "labels_enabled");
        ms.iconSize = mlt_properties_anim_get_double(props, "marker_icon_size", position, length);
        if (ms.iconSize <= 0)
            ms.iconSize = 24.0;
        pdata->overlay->drawMarkers(result, vp, ms);
    }

    if (pdata->overlay->hasGeoJsonFeatures()) {
        pdata->overlay->drawGeoJson(result, vp);
    }

    /* Draw attribution */
    if (!render_alpha) {
        const char *attribution = mlt_properties_get(props, "attribution");
        if (attribution && *attribution)
            MapCompositor::drawAttribution(result, QString::fromUtf8(attribution));
        else
            MapCompositor::drawAttribution(result, QStringLiteral("\u00A9 OpenStreetMap contributors"));
    }

    /* Draw scale bar */
    if (!render_alpha && mlt_properties_get_int(props, "scale_bar_enabled")) {
        MapCompositor::drawScaleBar(result, vp);
    }

    /* Draw compass rose (only when bearing != 0) */
    if (!render_alpha && bearing != 0.0) {
        MapCompositor::drawCompassRose(result, bearing);
    }

    /* Apply perspective warp */
    if (bearing != 0.0 || pitch != 0.0) {
        result = MapCompositor::applyPerspective(result, bearing, pitch);
    }

    /* Copy QImage to MLT frame buffer */
    int size = *width * *height * 4;
    *buffer = (uint8_t *) mlt_pool_alloc(size);

    /* QImage is ARGB32_Premultiplied (BGRA on little-endian).
     * MLT wants RGBA. Convert. */
    QImage rgba = result.convertToFormat(QImage::Format_RGBA8888);
    if (rgba.width() == *width && rgba.height() == *height) {
        memcpy(*buffer, rgba.constBits(), size);
    } else {
        /* Shouldn't happen, but safety fallback */
        QImage scaled = rgba.scaled(*width, *height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        memcpy(*buffer, scaled.constBits(), qMin(size, (int) scaled.sizeInBytes()));
    }

    mlt_frame_set_image(frame, *buffer, size, mlt_pool_release);

    mlt_service_unlock(MLT_PRODUCER_SERVICE(producer));
    return 0;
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
    if (pdata) {
        delete pdata->demFetcher;
        delete pdata->demCache;
        delete pdata->hillshade;
        delete pdata->fetcher;
        delete pdata->cache;
        delete pdata->compositor;
        delete pdata->overlay;
        delete pdata;
    }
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

    mlt_properties props = MLT_PRODUCER_PROPERTIES(producer);

    /* Default property values */
    mlt_properties_set_double(props, "center_lat", 52.2297);
    mlt_properties_set_double(props, "center_lon", 21.0122);
    mlt_properties_set_double(props, "zoom", 12.0);
    mlt_properties_set_double(props, "bearing", 0.0);
    mlt_properties_set_double(props, "pitch", 0.0);
    mlt_properties_set(props, "provider_preset", "osm-standard");
    mlt_properties_set(props,
                       "provider_url_template",
                       "https://tile.openstreetmap.org/{z}/{x}/{y}.png");
    mlt_properties_set(props, "subdomains", "");
    mlt_properties_set(props, "api_key", "");
    mlt_properties_set(props, "cache_mode", "normal");
    mlt_properties_set_int(props, "render_alpha", 0);
    mlt_properties_set(props, "route_gpx_path", "");
    mlt_properties_set_double(props, "route_progress", 100.0);
    mlt_properties_set(props, "route_color", "#0078FF");
    mlt_properties_set_double(props, "route_width", 3.0);
    mlt_properties_set_double(props, "route_glow_width", 0.0); /* 0 = auto (route_width + 4) */
    mlt_properties_set_int(props, "labels_enabled", 1);
    mlt_properties_set_int(props, "markers_enabled", 1);
    mlt_properties_set(props, "marker_color", "#DC3232");
    mlt_properties_set(props, "marker_icon_path", "");
    mlt_properties_set_double(props, "marker_icon_size", 24.0);
    mlt_properties_set(props, "mbtiles_path", "");
    mlt_properties_set(props, "mbtiles_export_path", "");
    mlt_properties_set(props, "mbtiles_export_name", "");
    mlt_properties_set_int(props, "scale_bar_enabled", 1);
    mlt_properties_set(props, "camera_mode", "manual"); /* manual, follow, overview */
    mlt_properties_set_double(props, "follow_lookahead", 500.0); /* meters around current pos */
    mlt_properties_set(props, "attribution", "\xC2\xA9 OpenStreetMap contributors");
    mlt_properties_set_int(props, "hillshade_enabled", 0);
    mlt_properties_set_double(props, "hillshade_azimuth", 315.0);
    mlt_properties_set_double(props, "hillshade_altitude", 45.0);
    mlt_properties_set_double(props, "hillshade_opacity", 35.0);
    mlt_properties_set_double(props, "hillshade_z_factor", 1.0);
    mlt_properties_set(props, "hillshade_dem_url", "");
    mlt_properties_set_double(props, "aspect_ratio", mlt_profile_sar(profile));

    /* Private data is lazy-initialized in get_image (after QApplication exists).
     * We just mark it as nullptr here. */

    return producer;
}

} // extern "C"
