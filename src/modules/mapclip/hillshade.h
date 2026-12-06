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
#include <QString>

enum class HillshadeMode { Tiles, DEM };

enum class HillshadeBlend { Multiply, Overlay, SoftLight, LinearBurn, Normal };

enum class DemEncoding { Terrarium, TerrainRGB, SingleChannel };

struct HillshadeParams {
    double azimuth  = 315.0;  // Sun direction in degrees (0=N, 90=E, default=NW)
    double altitude = 45.0;   // Sun elevation angle in degrees (0=horizon, 90=zenith)
    double opacity  = 0.35;   // Blend opacity (0=invisible, 1=fully opaque)
    double zFactor  = 1.0;    // Vertical exaggeration factor

    HillshadeMode mode = HillshadeMode::DEM;
    HillshadeBlend blend = HillshadeBlend::Multiply;
    double strength = 1.0;        // Hillshade contrast (0=neutral gray, 1=full range)
    double gamma = 1.0;           // Gamma curve (1=linear, >1 brightens shadows)
    DemEncoding encoding = DemEncoding::Terrarium;
    double demExaggeration = 1.0; // Zoom-aware vertical exaggeration multiplier
    double demScale = 1.0;        // SingleChannel: elevation = pixel * scale + offset
    double demOffset = 0.0;       // SingleChannel offset
    QString hillshadeTileUrl;     // URL template for Tiles mode (pre-rendered hillshade tiles)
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

    /* Render hillshade from pre-rendered tiles (Tiles mode). */
    QImage renderFromTiles(const MapViewport &vp,
                           TileCache &hsCache,
                           const HillshadeParams &params);

    /* Apply strength and gamma post-processing to a hillshade image. */
    static void applyStrengthGamma(QImage &hillshade, double strength, double gamma);

    /* Blend hillshade overlay onto a base image. */
    static void blendHillshade(QImage &base,
                               const QImage &hillshade,
                               HillshadeBlend mode,
                               double opacity);

    /* Decode Mapbox TerrainRGB to elevation in meters. */
    static double decodeTerrainRGB(int r, int g, int b);

    /* Decode single-channel elevation: value * scale + offset. */
    static double decodeSingleChannel(int value, double scale, double offset);

    /* Dispatch to the correct decoder based on encoding type. */
    static double decodeElevation(int r, int g, int b,
                                  DemEncoding encoding,
                                  double scale = 1.0,
                                  double offset = 0.0);

private:
    /* Decode Terrarium RGB to elevation in meters */
    static double decodeTerrarium(int r, int g, int b);

    /* Build an elevation grid from DEM tiles for the viewport (Terrarium default) */
    QVector<QVector<double>> buildElevationGrid(const MapViewport &vp,
                                                  TileCache &demCache,
                                                  int gridW,
                                                  int gridH);

    /* Build an elevation grid with configurable DEM encoding */
    QVector<QVector<double>> buildElevationGrid(const MapViewport &vp,
                                                  TileCache &demCache,
                                                  int gridW,
                                                  int gridH,
                                                  DemEncoding encoding,
                                                  double demScale,
                                                  double demOffset);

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
