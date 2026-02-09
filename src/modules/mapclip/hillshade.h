/*
 * hillshade.h -- DEM terrain hillshade computation
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef HILLSHADE_H
#define HILLSHADE_H

#include "tile_cache.h"
#include "tile_math.h"

#include <QImage>

struct HillshadeParams {
    double azimuth  = 315.0;  // Sun direction in degrees (0=N, 90=E, default=NW)
    double altitude = 45.0;   // Sun elevation angle in degrees (0=horizon, 90=zenith)
    double opacity  = 0.35;   // Blend opacity (0=invisible, 1=fully opaque)
    double zFactor  = 1.0;    // Vertical exaggeration factor
};

class HillshadeRenderer
{
public:
    HillshadeRenderer();

    /* Set the DEM tile provider URL template.
     * Default: Mapzen Terrarium tiles. */
    void setDemProvider(const QString &urlTemplate);

    /* Render a hillshade overlay for the given viewport.
     * Fetches DEM tiles from the cache/fetcher, decodes elevation,
     * computes hillshade, returns a grayscale ARGB image (alpha = opacity).
     * The returned image can be composited over the basemap. */
    QImage renderHillshade(const MapViewport &vp,
                           TileCache &demCache,
                           const HillshadeParams &params);

private:
    /* Decode Terrarium RGB to elevation in meters */
    static double decodeTerrarium(int r, int g, int b);

    /* Build an elevation grid from DEM tiles for the viewport */
    QVector<QVector<double>> buildElevationGrid(const MapViewport &vp,
                                                  TileCache &demCache,
                                                  int gridW,
                                                  int gridH);

    /* Compute hillshade value for a cell (0.0-1.0) */
    static double computeHillshadeCell(const QVector<QVector<double>> &grid,
                                        int row, int col,
                                        double cellSizeMeters,
                                        double azimuthRad,
                                        double altitudeRad,
                                        double zFactor);

    QString m_demUrlTemplate;
};

#endif /* HILLSHADE_H */
