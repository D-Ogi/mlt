/*
 * hillshade.cpp -- DEM terrain hillshade computation
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "hillshade.h"

#include <QPainter>
#include <QtMath>
#include <cmath>

extern "C" {
#include <framework/mlt_log.h>
}

HillshadeRenderer::HillshadeRenderer()
    : m_demUrlTemplate(QStringLiteral(
        "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png"))
{
}

void HillshadeRenderer::setDemProvider(const QString &urlTemplate)
{
    m_demUrlTemplate = urlTemplate;
}

double HillshadeRenderer::decodeTerrarium(int r, int g, int b)
{
    // Terrarium encoding: elevation = (R * 256 + G + B / 256) - 32768
    return (r * 256.0 + g + b / 256.0) - 32768.0;
}

QVector<QVector<double>> HillshadeRenderer::buildElevationGrid(
    const MapViewport &vp, TileCache &demCache, int gridW, int gridH)
{
    // Initialize grid with 0 elevation (sea level)
    QVector<QVector<double>> grid(gridH, QVector<double>(gridW, 0.0));

    int baseZoom = qBound(0, (int)std::floor(vp.zoom), 14); // DEM tiles usually max at z14
    double scale = std::pow(2.0, vp.zoom - baseZoom);

    // Compute tile center
    double centerTileX = TileMath::lon_to_tile_x(vp.center_lon, baseZoom);
    double centerTileY = TileMath::lat_to_tile_y(vp.center_lat, baseZoom);
    double tilePixelSize = TileMath::TILE_SIZE * scale;

    // For each pixel in the output grid, find the corresponding DEM tile + pixel
    for (int py = 0; py < gridH; py++) {
        for (int px = 0; px < gridW; px++) {
            // Pixel offset from image center
            double dx = px - gridW / 2.0;
            double dy = py - gridH / 2.0;

            // Convert to tile coordinates
            double tileX = centerTileX + dx / tilePixelSize;
            double tileY = centerTileY + dy / tilePixelSize;

            int tileXi = (int)std::floor(tileX);
            int tileYi = (int)std::floor(tileY);
            double fracX = tileX - tileXi;
            double fracY = tileY - tileYi;

            int maxTile = (1 << baseZoom) - 1;
            tileXi = qBound(0, tileXi, maxTile);
            tileYi = qBound(0, tileYi, maxTile);

            TileCoord coord{baseZoom, tileXi, tileYi};
            QImage tile = demCache.getTile(coord);
            if (tile.isNull())
                continue;

            int tpx = qBound(0, (int)(fracX * TileMath::TILE_SIZE), TileMath::TILE_SIZE - 1);
            int tpy = qBound(0, (int)(fracY * TileMath::TILE_SIZE), TileMath::TILE_SIZE - 1);

            QRgb rgb = tile.pixel(tpx, tpy);
            grid[py][px] = decodeTerrarium(qRed(rgb), qGreen(rgb), qBlue(rgb));
        }
    }

    return grid;
}

double HillshadeRenderer::computeHillshadeCell(
    const QVector<QVector<double>> &grid,
    int row, int col,
    double cellSizeMeters,
    double azimuthRad,
    double altitudeRad,
    double zFactor)
{
    int rows = grid.size();
    int cols = grid[0].size();

    // Get 3x3 neighborhood (clamp at edges)
    auto e = [&](int r, int c) -> double {
        r = qBound(0, r, rows - 1);
        c = qBound(0, c, cols - 1);
        return grid[r][c];
    };

    // Horn's method for slope and aspect
    double dzdx = ((e(row-1,col+1) + 2*e(row,col+1) + e(row+1,col+1))
                  - (e(row-1,col-1) + 2*e(row,col-1) + e(row+1,col-1)))
                  / (8.0 * cellSizeMeters);
    double dzdy = ((e(row+1,col-1) + 2*e(row+1,col) + e(row+1,col+1))
                  - (e(row-1,col-1) + 2*e(row-1,col) + e(row-1,col+1)))
                  / (8.0 * cellSizeMeters);

    dzdx *= zFactor;
    dzdy *= zFactor;

    double slope = std::atan(std::sqrt(dzdx * dzdx + dzdy * dzdy));
    double aspect = std::atan2(dzdy, -dzdx);

    double hillshade = std::sin(altitudeRad) * std::cos(slope)
                     + std::cos(altitudeRad) * std::sin(slope) * std::cos(azimuthRad - aspect);

    return qBound(0.0, hillshade, 1.0);
}

QImage HillshadeRenderer::renderHillshade(
    const MapViewport &vp, TileCache &demCache, const HillshadeParams &params)
{
    int w = vp.width;
    int h = vp.height;

    // Use a downsampled grid for performance (every 2nd pixel)
    int gridScale = 2;
    int gridW = w / gridScale;
    int gridH = h / gridScale;

    // Build elevation grid
    QVector<QVector<double>> elevGrid = buildElevationGrid(vp, demCache, gridW, gridH);

    // Compute meters per pixel at viewport center
    double lat_rad = qDegreesToRadians(vp.center_lat);
    double metersPerPixel = 156543.03392 * std::cos(lat_rad) / std::pow(2.0, vp.zoom);
    double cellSize = metersPerPixel * gridScale;

    // Sun angles
    double azimuthRad = qDegreesToRadians(params.azimuth);
    double altitudeRad = qDegreesToRadians(params.altitude);

    // Compute hillshade for each grid cell.
    // Produce a fully opaque grayscale image — opacity is applied by the
    // caller via QPainter::setOpacity() during compositing.
    QImage hillshadeImg(gridW, gridH, QImage::Format_RGB32);

    for (int y = 0; y < gridH; y++) {
        for (int x = 0; x < gridW; x++) {
            double hs = computeHillshadeCell(elevGrid, y, x, cellSize,
                                              azimuthRad, altitudeRad, params.zFactor);
            int gray = qBound(0, (int)(hs * 255), 255);
            hillshadeImg.setPixel(x, y, qRgb(gray, gray, gray));
        }
    }

    // Scale up to full resolution with smooth interpolation
    if (gridScale > 1) {
        return hillshadeImg.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

    return hillshadeImg;
}
