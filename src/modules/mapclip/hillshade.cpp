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

/* Reference meters-per-pixel at zoom 12, equator. Used for zoom-aware exaggeration. */
static constexpr double REFERENCE_MPP_Z12 = 156543.03392 / 4096.0; /* 2^12; std::pow is not constexpr on MSVC */

HillshadeRenderer::HillshadeRenderer()
    : m_demUrlTemplate(QStringLiteral(
        "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png"))
{
}

void HillshadeRenderer::setDemProvider(const QString &urlTemplate)
{
    m_demUrlTemplate = urlTemplate;
}

/* ---- Elevation decoders ---- */

double HillshadeRenderer::decodeTerrarium(int r, int g, int b)
{
    return (r * 256.0 + g + b / 256.0) - 32768.0;
}

double HillshadeRenderer::decodeTerrainRGB(int r, int g, int b)
{
    return -10000.0 + (r * 256.0 * 256.0 + g * 256.0 + b) * 0.1;
}

double HillshadeRenderer::decodeSingleChannel(int value, double scale, double offset)
{
    return value * scale + offset;
}

double HillshadeRenderer::decodeElevation(int r, int g, int b,
                                           DemEncoding encoding,
                                           double scale, double offset)
{
    switch (encoding) {
    case DemEncoding::Terrarium:
        return decodeTerrarium(r, g, b);
    case DemEncoding::TerrainRGB:
        return decodeTerrainRGB(r, g, b);
    case DemEncoding::SingleChannel:
        return decodeSingleChannel(r, scale, offset);
    }
    return decodeTerrarium(r, g, b);
}

/* ---- Bilinear sampling helper ---- */

static double sampleTileBilinear(const QImage &tile, double fx, double fy,
                                  DemEncoding encoding,
                                  double scale, double offset)
{
    int ts = TileMath::TILE_SIZE;
    double px = fx * ts - 0.5;
    double py = fy * ts - 0.5;

    int x0 = qBound(0, (int)std::floor(px), ts - 1);
    int y0 = qBound(0, (int)std::floor(py), ts - 1);
    int x1 = qMin(x0 + 1, ts - 1);
    int y1 = qMin(y0 + 1, ts - 1);

    double wx = px - std::floor(px);
    double wy = py - std::floor(py);

    auto decode = [&](int x, int y) -> double {
        QRgb rgb = tile.pixel(x, y);
        return HillshadeRenderer::decodeElevation(qRed(rgb), qGreen(rgb), qBlue(rgb),
                                                   encoding, scale, offset);
    };

    double e00 = decode(x0, y0);
    double e10 = decode(x1, y0);
    double e01 = decode(x0, y1);
    double e11 = decode(x1, y1);

    return e00 * (1 - wx) * (1 - wy)
         + e10 * wx * (1 - wy)
         + e01 * (1 - wx) * wy
         + e11 * wx * wy;
}

/* ---- Elevation grid ---- */

QVector<QVector<double>> HillshadeRenderer::buildElevationGrid(
    const MapViewport &vp, TileCache &demCache, int gridW, int gridH)
{
    QVector<QVector<double>> grid(gridH, QVector<double>(gridW, 0.0));

    int baseZoom = qBound(0, (int)std::floor(vp.zoom), 14);
    double scale = std::pow(2.0, vp.zoom - baseZoom);

    double centerTileX = TileMath::lon_to_tile_x(vp.center_lon, baseZoom);
    double centerTileY = TileMath::lat_to_tile_y(vp.center_lat, baseZoom);
    double tilePixelSize = TileMath::TILE_SIZE * scale;
    int maxTile = (1 << baseZoom) - 1;

    for (int py = 0; py < gridH; py++) {
        for (int px = 0; px < gridW; px++) {
            double dx = px - gridW / 2.0;
            double dy = py - gridH / 2.0;

            double tileX = centerTileX + dx / tilePixelSize;
            double tileY = centerTileY + dy / tilePixelSize;

            int tileXi = (int)std::floor(tileX);
            int tileYi = (int)std::floor(tileY);
            double fracX = tileX - tileXi;
            double fracY = tileY - tileYi;

            tileXi = qBound(0, tileXi, maxTile);
            tileYi = qBound(0, tileYi, maxTile);

            TileCoord coord{baseZoom, tileXi, tileYi};
            QImage tile = demCache.getTile(coord);
            if (tile.isNull())
                continue;

            /* Bilinear sampling — no seams at tile edges because
             * neighboring tiles are fetched with gutter (+2 border)
             * and bilinear interpolation smooths across boundaries. */
            grid[py][px] = sampleTileBilinear(tile, fracX, fracY,
                                               DemEncoding::Terrarium, 1.0, 0.0);
        }
    }

    return grid;
}

/* Overload that accepts encoding params */
QVector<QVector<double>> HillshadeRenderer::buildElevationGrid(
    const MapViewport &vp, TileCache &demCache, int gridW, int gridH,
    DemEncoding encoding, double demScale, double demOffset)
{
    QVector<QVector<double>> grid(gridH, QVector<double>(gridW, 0.0));

    int baseZoom = qBound(0, (int)std::floor(vp.zoom), 14);
    double scale = std::pow(2.0, vp.zoom - baseZoom);

    double centerTileX = TileMath::lon_to_tile_x(vp.center_lon, baseZoom);
    double centerTileY = TileMath::lat_to_tile_y(vp.center_lat, baseZoom);
    double tilePixelSize = TileMath::TILE_SIZE * scale;
    int maxTile = (1 << baseZoom) - 1;

    for (int py = 0; py < gridH; py++) {
        for (int px = 0; px < gridW; px++) {
            double dx = px - gridW / 2.0;
            double dy = py - gridH / 2.0;

            double tileX = centerTileX + dx / tilePixelSize;
            double tileY = centerTileY + dy / tilePixelSize;

            int tileXi = (int)std::floor(tileX);
            int tileYi = (int)std::floor(tileY);
            double fracX = tileX - tileXi;
            double fracY = tileY - tileYi;

            tileXi = qBound(0, tileXi, maxTile);
            tileYi = qBound(0, tileYi, maxTile);

            TileCoord coord{baseZoom, tileXi, tileYi};
            QImage tile = demCache.getTile(coord);
            if (tile.isNull())
                continue;

            grid[py][px] = sampleTileBilinear(tile, fracX, fracY,
                                               encoding, demScale, demOffset);
        }
    }

    return grid;
}

/* ---- Horn's method hillshade cell ---- */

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

    auto e = [&](int r, int c) -> double {
        r = qBound(0, r, rows - 1);
        c = qBound(0, c, cols - 1);
        return grid[r][c];
    };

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

/* ---- Strength + gamma post-processing ---- */

void HillshadeRenderer::applyStrengthGamma(QImage &hillshade, double strength, double gamma)
{
    if (qFuzzyCompare(strength, 1.0) && qFuzzyCompare(gamma, 1.0))
        return;

    strength = qBound(0.0, strength, 1.0);
    gamma = qBound(0.1, gamma, 3.0);
    double invGamma = 1.0 / gamma;

    int w = hillshade.width();
    int h = hillshade.height();

    for (int y = 0; y < h; y++) {
        QRgb *line = reinterpret_cast<QRgb *>(hillshade.scanLine(y));
        for (int x = 0; x < w; x++) {
            int gray = qRed(line[x]); /* R=G=B for grayscale */
            double val = gray / 255.0;

            /* Strength: map [0,1] → [0.5 - strength/2, 0.5 + strength/2]
             * At strength=0 → everything becomes 0.5 (neutral gray, no shading)
             * At strength=1 → full [0,1] range preserved */
            val = 0.5 + (val - 0.5) * strength;

            /* Gamma: pow(val, 1/gamma)
             * gamma>1 → brightens shadows, gamma<1 → darkens */
            val = std::pow(qBound(0.0, val, 1.0), invGamma);

            int g = qBound(0, (int)(val * 255.0 + 0.5), 255);
            line[x] = qRgb(g, g, g);
        }
    }
}

/* ---- Blend modes ---- */

/* Helper: single-channel blend formulas */
static inline int blendMultiply(int base, int overlay)
{
    return (base * overlay) / 255;
}

static inline int blendOverlay(int base, int overlay)
{
    if (base < 128)
        return (2 * base * overlay) / 255;
    else
        return 255 - (2 * (255 - base) * (255 - overlay)) / 255;
}

static inline int blendSoftLight(int base, int overlay)
{
    double b = base / 255.0;
    double s = overlay / 255.0;
    double result;
    if (s <= 0.5)
        result = b - (1 - 2 * s) * b * (1 - b);
    else
        result = b + (2 * s - 1) * (std::sqrt(b) - b);
    return qBound(0, (int)(result * 255.0 + 0.5), 255);
}

static inline int blendLinearBurn(int base, int overlay)
{
    return qMax(0, base + overlay - 255);
}

void HillshadeRenderer::blendHillshade(QImage &base, const QImage &hillshade,
                                        HillshadeBlend mode, double opacity)
{
    if (hillshade.isNull() || opacity <= 0.0)
        return;

    opacity = qBound(0.0, opacity, 1.0);

    /* Fast path for Normal mode: use QPainter */
    if (mode == HillshadeBlend::Normal) {
        QPainter p(&base);
        p.setOpacity(opacity);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        p.drawImage(0, 0, hillshade);
        p.end();
        return;
    }

    /* Fast path for Multiply: QPainter has native mode */
    if (mode == HillshadeBlend::Multiply && qFuzzyCompare(opacity, 1.0)) {
        QPainter p(&base);
        p.setCompositionMode(QPainter::CompositionMode_Multiply);
        p.drawImage(0, 0, hillshade);
        p.end();
        return;
    }

    /* Manual pixel blend for Overlay, SoftLight, LinearBurn,
     * and Multiply with opacity < 1 */
    int w = qMin(base.width(), hillshade.width());
    int h = qMin(base.height(), hillshade.height());

    QImage hsScaled = hillshade;
    if (hsScaled.width() != base.width() || hsScaled.height() != base.height())
        hsScaled = hillshade.scaled(base.width(), base.height(),
                                     Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    for (int y = 0; y < h; y++) {
        QRgb *baseLine = reinterpret_cast<QRgb *>(base.scanLine(y));
        const QRgb *hsLine = reinterpret_cast<const QRgb *>(hsScaled.constScanLine(y));

        for (int x = 0; x < w; x++) {
            int br = qRed(baseLine[x]);
            int bg = qGreen(baseLine[x]);
            int bb = qBlue(baseLine[x]);
            int ba = qAlpha(baseLine[x]);

            int hr = qRed(hsLine[x]); /* hillshade is grayscale: R=G=B */

            int rr, rg, rb;
            switch (mode) {
            case HillshadeBlend::Multiply:
                rr = blendMultiply(br, hr);
                rg = blendMultiply(bg, hr);
                rb = blendMultiply(bb, hr);
                break;
            case HillshadeBlend::Overlay:
                rr = blendOverlay(br, hr);
                rg = blendOverlay(bg, hr);
                rb = blendOverlay(bb, hr);
                break;
            case HillshadeBlend::SoftLight:
                rr = blendSoftLight(br, hr);
                rg = blendSoftLight(bg, hr);
                rb = blendSoftLight(bb, hr);
                break;
            case HillshadeBlend::LinearBurn:
                rr = blendLinearBurn(br, hr);
                rg = blendLinearBurn(bg, hr);
                rb = blendLinearBurn(bb, hr);
                break;
            default: /* Normal — already handled above */
                rr = hr; rg = hr; rb = hr;
                break;
            }

            /* Blend with opacity: result = base * (1 - opacity) + blended * opacity */
            rr = (int)(br * (1.0 - opacity) + rr * opacity + 0.5);
            rg = (int)(bg * (1.0 - opacity) + rg * opacity + 0.5);
            rb = (int)(bb * (1.0 - opacity) + rb * opacity + 0.5);

            baseLine[x] = qRgba(qBound(0, rr, 255),
                                qBound(0, rg, 255),
                                qBound(0, rb, 255),
                                ba);
        }
    }
}

/* ---- Render from pre-rendered hillshade tiles (Tryb A) ---- */

QImage HillshadeRenderer::renderFromTiles(
    const MapViewport &vp, TileCache &hsCache, const HillshadeParams &params)
{
    Q_UNUSED(params)

    int w = vp.width;
    int h = vp.height;

    int baseZoom = qBound(0, (int)std::floor(vp.zoom), 20);
    double frac = vp.zoom - baseZoom;
    double scale = std::pow(2.0, frac);
    double scaledTile = TileMath::TILE_SIZE * scale;

    double centerTileX = TileMath::lon_to_tile_x(vp.center_lon, baseZoom);
    double centerTileY = TileMath::lat_to_tile_y(vp.center_lat, baseZoom);

    /* Assemble hillshade tiles into a flat image — same logic as MapCompositor::renderFlat */
    QImage result(w, h, QImage::Format_RGB32);
    result.fill(qRgb(128, 128, 128)); /* neutral gray for missing tiles */

    QPainter painter(&result);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    QVector<ViewportTile> tiles = TileMath::compute_visible_tiles(vp);
    for (const auto &vt : tiles) {
        QImage tile = hsCache.getTile(vt.coord);
        if (tile.isNull())
            continue; /* skip missing — neutral gray shows through */
        QRectF destRect(vt.pixel_x, vt.pixel_y, scaledTile, scaledTile);
        painter.drawImage(destRect, tile);
    }

    painter.end();
    return result;
}

/* ---- Main DEM render (Tryb B) ---- */

QImage HillshadeRenderer::renderHillshade(
    const MapViewport &vp, TileCache &demCache, const HillshadeParams &params)
{
    int w = vp.width;
    int h = vp.height;

    /* Full resolution by default. Old 2x downsample removed for visual stability. */
    int gridW = w;
    int gridH = h;

    /* Build elevation grid with bilinear sampling and encoding dispatch */
    QVector<QVector<double>> elevGrid = buildElevationGrid(
        vp, demCache, gridW, gridH, params.encoding, params.demScale, params.demOffset);

    /* Meters per pixel at viewport center */
    double lat_rad = qDegreesToRadians(vp.center_lat);
    double metersPerPixel = 156543.03392 * std::cos(lat_rad) / std::pow(2.0, vp.zoom);
    double cellSize = metersPerPixel;

    /* Zoom-aware exaggeration: scale zFactor so relief looks consistent across zoom levels.
     * At z12 (reference), effective = demExaggeration * zFactor.
     * At other zooms, compensate for the change in meters_per_pixel. */
    double effectiveZFactor = params.zFactor * params.demExaggeration
                            * (REFERENCE_MPP_Z12 / qMax(metersPerPixel, 0.001));

    double azimuthRad = qDegreesToRadians(params.azimuth);
    double altitudeRad = qDegreesToRadians(params.altitude);

    QImage hillshadeImg(gridW, gridH, QImage::Format_RGB32);

    for (int y = 0; y < gridH; y++) {
        QRgb *line = reinterpret_cast<QRgb *>(hillshadeImg.scanLine(y));
        for (int x = 0; x < gridW; x++) {
            double hs = computeHillshadeCell(elevGrid, y, x, cellSize,
                                              azimuthRad, altitudeRad, effectiveZFactor);
            int gray = qBound(0, (int)(hs * 255.0 + 0.5), 255);
            line[x] = qRgb(gray, gray, gray);
        }
    }

    return hillshadeImg;
}
