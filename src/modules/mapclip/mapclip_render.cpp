/*
 * mapclip_render.cpp -- Shared rendering logic for Map Clip producer & filter
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "mapclip_render.h"
#include "tile_provider.h"

extern "C" {
#include <framework/mlt_log.h>
#include <framework/mlt_pool.h>
}

#include <QApplication>
#include <QImage>
#include <QLocale>
#include <QPainter>
#include <cstring>

mapclip_private *mapclip_get_or_init_pdata(mlt_properties props)
{
    mapclip_private *pdata
        = (mapclip_private *) mlt_properties_get_data(props, "_mapclip", nullptr);
    if (!pdata) {
        pdata = new mapclip_private();
        const char *url = mlt_properties_get(props, "provider_url_template");
        pdata->cache = new TileCache(url ? QString::fromUtf8(url) : QString());
        pdata->fetcher = new TileFetcher(pdata->cache);
        pdata->compositor = new MapCompositor();
        pdata->overlay = new OverlayRenderer();
        pdata->hillshade = new HillshadeRenderer();
        pdata->demCache = new TileCache(
            QStringLiteral(
                "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png"),
            7 * 24 * 3600,
            QStringLiteral("dem"));
        pdata->demFetcher = new TileFetcher(pdata->demCache);
        pdata->demFetcher->setMaxConcurrent(2); /* lower priority than base tiles */
        pdata->hsCache = new TileCache(QString(), 7 * 24 * 3600, QStringLiteral("hillshade"));
        pdata->hsFetcher = new TileFetcher(pdata->hsCache);
        pdata->hsFetcher->setMaxConcurrent(2); /* lower priority than base tiles */
        pdata->neIndex = new NaturalEarthIndex();
        pdata->vectorRenderer = new VectorLayerRenderer();
        pdata->vectorRenderer->setIndex(pdata->neIndex);
        pdata->last_gpx_path[0] = '\0';
        pdata->last_marker_icon_path[0] = '\0';
        pdata->last_mbtiles_path[0] = '\0';
        pdata->last_vector_source[0] = '\0';
        mlt_properties_set_data(props, "_mapclip", pdata, 0, nullptr, nullptr);
    }
    return pdata;
}

int mapclip_render_image(MapRenderContext &ctx,
                         mapclip_private *pdata,
                         uint8_t **buffer,
                         mlt_image_format *format,
                         int *width,
                         int *height)
{
    mlt_properties props = ctx.props;
    mlt_position position = ctx.position;
    mlt_position length = ctx.length;

    /* Read animated properties */
    double center_lat = mlt_properties_anim_get_double(props, "center_lat", position, length);
    double center_lon = mlt_properties_anim_get_double(props, "center_lon", position, length);
    double zoom = mlt_properties_anim_get_double(props, "zoom", position, length);
    double bearing = mlt_properties_anim_get_double(props, "bearing", position, length);
    double pitch = mlt_properties_anim_get_double(props, "pitch", position, length);
    double route_progress
        = mlt_properties_anim_get_double(props, "route_progress", position, length);
    int render_alpha = mlt_properties_anim_get_int(props, "render_alpha", position, length);

    /* Clamp values */
    zoom = qBound(1.0, zoom, 20.0);
    bearing = fmod(bearing, 360.0);
    if (bearing < 0)
        bearing += 360.0;
    pitch = qBound(0.0, pitch, 60.0);
    route_progress
        = qBound(0.0, route_progress / 100.0, 1.0); /* Property is 0-100, internal is 0-1 */

    /* Camera auto-follow: override center/zoom to track the route */
    const char *camera_mode = mlt_properties_get(props, "camera_mode");
    if (camera_mode && !strcmp(camera_mode, "follow") && pdata->overlay->hasRoute()) {
        auto [lon, lat] = pdata->overlay->positionAtProgress(route_progress);
        center_lon = lon;
        center_lat = lat;

        /* Auto-bearing: rotate camera to face travel direction */
        int follow_bearing_flag = mlt_properties_get_int(props, "follow_bearing");
        if (follow_bearing_flag)
            bearing = pdata->overlay->headingAtProgress(route_progress);

        /* Auto-zoom: fit a window of ~500m around current position */
        double lookahead
            = mlt_properties_anim_get_double(props, "follow_lookahead", position, length);
        if (lookahead <= 0.0)
            lookahead = 500.0;
        auto bounds = pdata->overlay->boundsAroundProgress(route_progress, lookahead);

        /* Compute zoom to fit bounds in viewport */
        double latSpan = bounds.maxLat - bounds.minLat;
        double lonSpan = bounds.maxLon - bounds.minLon;
        int vpW = ctx.profile ? ctx.profile->width : 1920;
        int vpH = ctx.profile ? ctx.profile->height : 1080;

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
        int vpW = ctx.profile ? ctx.profile->width : 1920;
        int vpH = ctx.profile ? ctx.profile->height : 1080;

        double zoomLat = (latSpan > 0) ? log2(180.0 / latSpan * vpH / 256.0) : 18.0;
        double zoomLon = (lonSpan > 0) ? log2(360.0 / lonSpan * vpW / 256.0) : 18.0;
        zoom = qBound(1.0, qMin(zoomLat, zoomLon) - 1.0, 18.0); /* -1.0 for more padding */
    }

    if (*width <= 0)
        *width = ctx.profile ? ctx.profile->width : 1920;
    if (*height <= 0)
        *height = ctx.profile ? ctx.profile->height : 1080;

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
                mlt_properties_set(props, "attribution", tp->attribution.toUtf8().constData());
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
    if (mbtiles_path && *mbtiles_path
        && strcmp(mbtiles_path, pdata->last_mbtiles_path) != 0) {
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

    /* ── Early zoom-to-feature: apply viewport override BEFORE tile rendering ── */
    const char *vector_source = mlt_properties_get(props, "vector_source");
    bool has_vector = vector_source && strcmp(vector_source, "none") != 0 && *vector_source;
    if (has_vector) {
        /* Load Natural Earth data on first use or source change */
        if (strcmp(vector_source, pdata->last_vector_source) != 0) {
            QString dataDir = QString::fromUtf8(mlt_environment("MLT_DATA"))
                              + QStringLiteral("/mapclip/data/");

            if (!strcmp(vector_source, "ne110m") || !strcmp(vector_source, "ne50m")) {
                if (!pdata->neIndex->hasScale(NaturalEarthScale::NE_110m))
                    pdata->neIndex->load(dataDir + QStringLiteral("ne_110m_admin_0.geojson"),
                                         NaturalEarthScale::NE_110m);
            }
            if (!strcmp(vector_source, "ne50m")) {
                if (!pdata->neIndex->hasScale(NaturalEarthScale::NE_50m))
                    pdata->neIndex->load(dataDir + QStringLiteral("ne_50m_admin_0.geojson"),
                                         NaturalEarthScale::NE_50m);
            }
            if (!strcmp(vector_source, "custom")) {
                const char *vfiles = mlt_properties_get(props, "vector_files");
                if (vfiles && *vfiles) {
                    QStringList paths
                        = QString::fromUtf8(vfiles).split(';', Qt::SkipEmptyParts);
                    for (const QString &p : paths)
                        pdata->neIndex->load(p.trimmed(), NaturalEarthScale::NE_110m);
                }
            }
            snprintf(pdata->last_vector_source,
                     sizeof(pdata->last_vector_source),
                     "%s",
                     vector_source);
        }

        /* Zoom-to-feature: override viewport to fit the selected feature */
        int ztf = mlt_properties_get_int(props, "zoom_to_feature");
        const char *vf = mlt_properties_get(props, "vector_feature");
        if (ztf && vf && *vf) {
            double ztPadding
                = mlt_properties_anim_get_double(props, "zoom_to_padding", position, length)
                  / 100.0;
            double fLon, fLat, fZoom;
            if (pdata->vectorRenderer->computeFeatureView(
                    QString::fromUtf8(vf), vp.width, vp.height, ztPadding, fLon, fLat, fZoom)) {
                double ease = route_progress; /* 0->1 */
                ease = ease * ease * (3.0 - 2.0 * ease); /* smoothstep */
                vp.center_lon = vp.center_lon + (fLon - vp.center_lon) * ease;
                vp.center_lat = vp.center_lat + (fLat - vp.center_lat) * ease;
                vp.zoom = vp.zoom + (fZoom - vp.zoom) * ease;
            }
        }
    }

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
            pdata->fetcher->ensureTiles(coords, ctx.realtime ? 0 : 8000);
        }

        /* Composite flat map */
        result = pdata->compositor->renderFlat(vp, *pdata->cache);
    }

    /* Draw hillshade overlay */
    int hillshade_enabled
        = mlt_properties_anim_get_int(props, "hillshade_enabled", position, length);
    if (hillshade_enabled && !render_alpha) {
        HillshadeParams hp;
        hp.azimuth
            = mlt_properties_anim_get_double(props, "hillshade_azimuth", position, length);
        hp.altitude
            = mlt_properties_anim_get_double(props, "hillshade_altitude", position, length);
        hp.opacity
            = mlt_properties_anim_get_double(props, "hillshade_opacity", position, length) / 100.0;
        hp.zFactor
            = mlt_properties_anim_get_double(props, "hillshade_z_factor", position, length);
        hp.strength
            = mlt_properties_anim_get_double(props, "hillshade_strength", position, length)
              / 100.0;
        hp.gamma = mlt_properties_anim_get_double(props, "hillshade_gamma", position, length);
        hp.demExaggeration
            = mlt_properties_anim_get_double(props, "dem_exaggeration", position, length);

        /* Parse hillshade mode */
        const char *hs_mode = mlt_properties_get(props, "hillshade_mode");
        hp.mode = (hs_mode && !strcmp(hs_mode, "tiles")) ? HillshadeMode::Tiles : HillshadeMode::DEM;

        /* Parse blend mode */
        const char *hs_blend = mlt_properties_get(props, "hillshade_blend");
        if (hs_blend) {
            if (!strcmp(hs_blend, "overlay"))
                hp.blend = HillshadeBlend::Overlay;
            else if (!strcmp(hs_blend, "softlight"))
                hp.blend = HillshadeBlend::SoftLight;
            else if (!strcmp(hs_blend, "linearburn"))
                hp.blend = HillshadeBlend::LinearBurn;
            else if (!strcmp(hs_blend, "normal"))
                hp.blend = HillshadeBlend::Normal;
            else
                hp.blend = HillshadeBlend::Multiply;
        }

        /* Parse DEM encoding */
        const char *enc = mlt_properties_get(props, "dem_encoding");
        if (enc) {
            if (!strcmp(enc, "terrain-rgb"))
                hp.encoding = DemEncoding::TerrainRGB;
            else if (!strcmp(enc, "single-channel"))
                hp.encoding = DemEncoding::SingleChannel;
            else
                hp.encoding = DemEncoding::Terrarium;
        }
        hp.demScale = mlt_properties_anim_get_double(props, "dem_scale", position, length);
        hp.demOffset = mlt_properties_anim_get_double(props, "dem_offset", position, length);

        QImage hillshadeImg;

        if (hp.mode == HillshadeMode::Tiles) {
            /* Tryb A: pre-rendered hillshade tiles */
            const char *hs_url = mlt_properties_get(props, "hillshade_url_template");
            if (hs_url && *hs_url) {
                pdata->hsCache->setProvider(QString::fromUtf8(hs_url));

                QVector<ViewportTile> hsTiles = TileMath::compute_visible_tiles(vp);
                if (pdata->hsCache->cacheMode() != CacheMode::Strict) {
                    QVector<TileCoord> hsCoords;
                    hsCoords.reserve(hsTiles.size());
                    for (const auto &vt : hsTiles)
                        hsCoords.append(vt.coord);
                    pdata->hsFetcher->ensureTiles(hsCoords, ctx.realtime ? 0 : 3000);
                }
                hillshadeImg = pdata->hillshade->renderFromTiles(vp, *pdata->hsCache, hp);
            }
        } else {
            /* Tryb B: DEM computation */
            const char *dem_url = mlt_properties_get(props, "hillshade_dem_url");
            if (dem_url && *dem_url)
                pdata->hillshade->setDemProvider(QString::fromUtf8(dem_url));

            /* Fetch DEM tiles with +2 gutter for seamless edges */
            int demZoom = qBound(0, (int) std::floor(vp.zoom), 14);
            double demScale = std::pow(2.0, vp.zoom - demZoom);
            double centerTileX = TileMath::lon_to_tile_x(vp.center_lon, demZoom);
            double centerTileY = TileMath::lat_to_tile_y(vp.center_lat, demZoom);
            double tilePixelSize = TileMath::TILE_SIZE * demScale;
            int tilesX = (int) std::ceil(vp.width / tilePixelSize) / 2 + 2;
            int tilesY = (int) std::ceil(vp.height / tilePixelSize) / 2 + 2;
            int maxTile = (1 << demZoom) - 1;

            QVector<TileCoord> demCoords;
            for (int dy = -tilesY; dy <= tilesY; dy++) {
                for (int dx = -tilesX; dx <= tilesX; dx++) {
                    int tx = qBound(0, (int) std::floor(centerTileX) + dx, maxTile);
                    int ty = qBound(0, (int) std::floor(centerTileY) + dy, maxTile);
                    demCoords.append(TileCoord{demZoom, tx, ty});
                }
            }
            if (pdata->demCache->cacheMode() != CacheMode::Strict)
                pdata->demFetcher->ensureTiles(demCoords, ctx.realtime ? 0 : 3000);

            hillshadeImg = pdata->hillshade->renderHillshade(vp, *pdata->demCache, hp);
        }

        /* Post-process: strength + gamma */
        if (!hillshadeImg.isNull())
            HillshadeRenderer::applyStrengthGamma(hillshadeImg, hp.strength, hp.gamma);

        /* Blend hillshade onto base map using selected mode */
        if (!hillshadeImg.isNull())
            HillshadeRenderer::blendHillshade(result, hillshadeImg, hp.blend, hp.opacity);
    }

    /* ── Phase 4: Vector overlay drawing ─────────────────────── */
    /* NE data loading and zoom_to_feature already handled above (before tile rendering) */
    if (has_vector) {
        /* Read vector style properties */
        VectorStyle vs;

        /* Start from a preset */
        const char *vs_preset = mlt_properties_get(props, "vector_style");
        vs = VectorLayerRenderer::resolvePreset(parseStylePreset(vs_preset));

        /* Override from explicit properties (if user customized) */
        mlt_color vfc = mlt_properties_get_color(props, "vector_fill_color");
        if (vfc.r || vfc.g || vfc.b || vfc.a)
            vs.fillColor = QColor(vfc.r, vfc.g, vfc.b, vfc.a);

        mlt_color vsc = mlt_properties_get_color(props, "vector_stroke_color");
        if (vsc.r || vsc.g || vsc.b || vsc.a)
            vs.strokeColor = QColor(vsc.r, vsc.g, vsc.b, vsc.a);

        double sw = mlt_properties_anim_get_double(props, "vector_stroke_width", position, length);
        if (sw > 0.01)
            vs.strokeWidth = sw;

        double fo = mlt_properties_anim_get_double(props, "vector_fill_opacity", position, length);
        vs.fillOpacity = fo / 100.0;

        double so
            = mlt_properties_anim_get_double(props, "vector_stroke_opacity", position, length);
        vs.strokeOpacity = so / 100.0;

        vs.labelsEnabled
            = mlt_properties_anim_get_int(props, "vector_labels", position, length);
        double ls
            = mlt_properties_anim_get_double(props, "vector_label_size", position, length);
        if (ls > 0)
            vs.labelSize = ls;

        mlt_color vlc = mlt_properties_get_color(props, "vector_label_color");
        if (vlc.r || vlc.g || vlc.b || vlc.a)
            vs.labelColor = QColor(vlc.r, vlc.g, vlc.b, vlc.a);

        /* Focus mode */
        const char *fm_str = mlt_properties_get(props, "focus_mode");
        vs.focusMode = parseFocusMode(fm_str);
        vs.focusOpacity
            = mlt_properties_anim_get_double(props, "focus_opacity", position, length) / 100.0;
        vs.focusFeather
            = mlt_properties_anim_get_double(props, "focus_feather", position, length);

        /* Animation */
        double vr = mlt_properties_anim_get_double(props, "vector_reveal", position, length);
        vs.animProgress = qBound(0.0, vr / 100.0, 1.0);
        if (vs.animProgress < 0.999)
            vs.animMode = VectorAnimMode::Reveal;

        /* Feature for focus/drawing */
        QString focusIso;
        const char *vf = mlt_properties_get(props, "vector_feature");
        if (vf && *vf)
            focusIso = QString::fromUtf8(vf);

        /* Draw all vector layers */
        pdata->vectorRenderer->draw(result, vp, vs, focusIso);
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
        double fps = ctx.profile ? mlt_profile_fps(ctx.profile) : 25.0;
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

    /* Apply perspective warp (bearing rotation + pitch foreshortening) */
    if (bearing != 0.0 || pitch != 0.0) {
        result = MapCompositor::applyPerspective(result, bearing, pitch);
    }

    /* Horizon gradient: fade stretched top area at high pitch angles */
    if (pitch > 10.0 && !render_alpha) {
        mlt_color hc = mlt_properties_get_color(props, "horizon_color");
        QColor skyColor(hc.r, hc.g, hc.b, hc.a);
        if (skyColor.alpha() > 0)
            MapCompositor::drawHorizon(result, pitch, skyColor);
    }

    /* Screen-space UI overlays: drawn AFTER perspective warp so they stay flat */
    if (!render_alpha) {
        const char *attribution = mlt_properties_get(props, "attribution");
        if (attribution && *attribution)
            MapCompositor::drawAttribution(result, QString::fromUtf8(attribution));
        else
            MapCompositor::drawAttribution(result,
                                           QStringLiteral("\u00A9 OpenStreetMap contributors"));
    }

    if (!render_alpha && mlt_properties_get_int(props, "scale_bar_enabled")) {
        MapCompositor::drawScaleBar(result, vp);
    }

    if (!render_alpha && bearing != 0.0) {
        MapCompositor::drawCompassRose(result, bearing);
    }

    /* Copy QImage to MLT buffer */
    int size = *width * *height * 4;
    *buffer = (uint8_t *) mlt_pool_alloc(size);

    /* QImage is ARGB32_Premultiplied (BGRA on little-endian).
     * MLT wants RGBA. Convert. */
    QImage rgba = result.convertToFormat(QImage::Format_RGBA8888);
    if (rgba.width() == *width && rgba.height() == *height) {
        memcpy(*buffer, rgba.constBits(), size);
    } else {
        /* Shouldn't happen, but safety fallback */
        QImage scaled
            = rgba.scaled(*width, *height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        memcpy(*buffer, scaled.constBits(), qMin(size, (int) scaled.sizeInBytes()));
    }

    return 0;
}

void mapclip_set_defaults(mlt_properties props, mlt_profile profile)
{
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
    mlt_properties_set_int(props, "follow_bearing", 0); /* auto-rotate to face travel direction */
    mlt_properties_set(props, "horizon_color", "#B0C4DEFF"); /* light steel blue sky */
    mlt_properties_set(props, "attribution", "\xC2\xA9 OpenStreetMap contributors");
    mlt_properties_set_int(props, "hillshade_enabled", 0);
    mlt_properties_set_double(props, "hillshade_azimuth", 315.0);
    mlt_properties_set_double(props, "hillshade_altitude", 45.0);
    mlt_properties_set_double(props, "hillshade_opacity", 35.0);
    mlt_properties_set_double(props, "hillshade_z_factor", 1.0);
    mlt_properties_set(props, "hillshade_dem_url", "");
    mlt_properties_set(props, "hillshade_mode", "dem");
    mlt_properties_set(props, "hillshade_blend", "multiply");
    mlt_properties_set_double(props, "hillshade_strength", 100.0);
    mlt_properties_set_double(props, "hillshade_gamma", 1.0);
    mlt_properties_set(props, "hillshade_url_template", "");
    mlt_properties_set(props, "dem_encoding", "terrarium");
    mlt_properties_set_double(props, "dem_exaggeration", 1.0);
    mlt_properties_set_double(props, "dem_scale", 1.0);
    mlt_properties_set_double(props, "dem_offset", 0.0);

    /* Phase 4: Vector overlay defaults */
    mlt_properties_set(props, "vector_source", "none");
    mlt_properties_set(props, "vector_files", "");
    mlt_properties_set(props, "vector_style", "clean");
    mlt_properties_set(props, "vector_fill_color", "#C8C8C832");
    mlt_properties_set(props, "vector_stroke_color", "#787878FF");
    mlt_properties_set_double(props, "vector_stroke_width", 1.0);
    mlt_properties_set_double(props, "vector_fill_opacity", 30.0);
    mlt_properties_set_double(props, "vector_stroke_opacity", 70.0);
    mlt_properties_set_int(props, "vector_labels", 1);
    mlt_properties_set_double(props, "vector_label_size", 11.0);
    mlt_properties_set(props, "vector_label_color", "#282828FF");
    mlt_properties_set(props, "vector_feature", "");
    mlt_properties_set_int(props, "zoom_to_feature", 0);
    mlt_properties_set_double(props, "zoom_to_padding", 15.0);
    mlt_properties_set(props, "focus_mode", "none");
    mlt_properties_set_double(props, "focus_opacity", 60.0);
    mlt_properties_set_double(props, "focus_feather", 0.0);
    mlt_properties_set_double(props, "vector_reveal", 100.0);

    mlt_properties_set_double(props, "aspect_ratio", mlt_profile_sar(profile));
}

void mapclip_destroy_pdata(mapclip_private *pdata)
{
    if (pdata) {
        delete pdata->vectorRenderer;
        delete pdata->neIndex;
        delete pdata->hsFetcher;
        delete pdata->hsCache;
        delete pdata->demFetcher;
        delete pdata->demCache;
        delete pdata->hillshade;
        delete pdata->fetcher;
        delete pdata->cache;
        delete pdata->compositor;
        delete pdata->overlay;
        delete pdata;
    }
}
