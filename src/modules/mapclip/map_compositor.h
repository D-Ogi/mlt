/*
 * map_compositor.h -- Composites map tiles into a single image via QPainter
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef MAP_COMPOSITOR_H
#define MAP_COMPOSITOR_H

#include "tile_cache.h"
#include "tile_math.h"

#include <QImage>

class MapCompositor
{
public:
    MapCompositor();

    /* Render a flat 2D map (no perspective warp) for the given viewport.
     * Reads tiles from cache. Missing tiles get a placeholder. */
    QImage renderFlat(const MapViewport &vp, TileCache &cache);

    /* Apply 2.5D perspective warp (bearing + pitch) to a flat map image.
     * bearing: degrees clockwise from north (0-360)
     * pitch: degrees tilt forward (0 = top-down, max ~60)
     * Returns the warped image at the same dimensions. */
    static QImage applyPerspective(const QImage &flatMap, double bearing, double pitch);

    /* Render attribution text in the bottom-right corner. */
    static void drawAttribution(QImage &image, const QString &text);

    /* Render a scale bar showing distance at the current zoom and latitude.
     * Placed in the bottom-left corner of the image. */
    static void drawScaleBar(QImage &image, const MapViewport &vp);

    /* Render a compass rose when bearing != 0.
     * Placed in the top-right corner. Shows which direction is north. */
    static void drawCompassRose(QImage &image, double bearing);

    /* Draw a horizon gradient at the top of a pitched image.
     * Fades the stretched top area to a sky/background color.
     * Only visible when pitch > threshold (~10°). */
    static void drawHorizon(QImage &image, double pitch, const QColor &skyColor);
};

#endif /* MAP_COMPOSITOR_H */
