/*
 * tile_math.cpp -- Slippy map tile coordinate math (EPSG:3857 Web Mercator)
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "tile_math.h"

#include <QtMath>
#include <algorithm>

namespace TileMath {

double lon_to_tile_x(double lon, int zoom)
{
    return (lon + 180.0) / 360.0 * (1 << zoom);
}

double lat_to_tile_y(double lat, int zoom)
{
    double lat_rad = qDegreesToRadians(lat);
    return (1.0 - std::log(std::tan(lat_rad) + 1.0 / std::cos(lat_rad)) / M_PI) / 2.0
           * (1 << zoom);
}

double tile_x_to_lon(double tile_x, int zoom)
{
    return tile_x / (1 << zoom) * 360.0 - 180.0;
}

double tile_y_to_lat(double tile_y, int zoom)
{
    double n = M_PI - 2.0 * M_PI * tile_y / (1 << zoom);
    return qRadiansToDegrees(std::atan(0.5 * (std::exp(n) - std::exp(-n))));
}

double project_lat(double lat)
{
    return std::log(std::tan(((90.0 + lat) * M_PI) / 360.0)) / (M_PI / 180.0);
}

double unproject_lat(double projected)
{
    return (std::atan(std::exp(projected * (M_PI / 180.0))) * 360.0) / M_PI - 90.0;
}

QVector<ViewportTile> compute_visible_tiles(const MapViewport &vp)
{
    QVector<ViewportTile> result;

    int base_zoom = qBound(0, (int) std::floor(vp.zoom), 20);
    int n = 1 << base_zoom;

    /* Center tile position (fractional) */
    double center_tx = lon_to_tile_x(vp.center_lon, base_zoom);
    double center_ty = lat_to_tile_y(vp.center_lat, base_zoom);

    /* Scale factor for fractional zoom: if zoom=12.5, we use z=12 tiles
     * and scale each tile up by 2^0.5 ≈ 1.414 */
    double frac = vp.zoom - base_zoom;
    double scale = std::pow(2.0, frac);
    double scaled_tile = TILE_SIZE * scale;

    /* How many tiles we need in each direction to cover the viewport.
     * Pitch needs more tiles above center (foreshortening stretches the top).
     * Bearing rotation expands the bounding box — a rotated rectangle needs
     * up to sqrt(2) ≈ 1.414x more tiles at 45°. We use a simpler approximation. */
    double pitch_factor = 1.0 + std::tan(qDegreesToRadians(qBound(0.0, vp.pitch, 60.0))) * 0.5;
    double bearing_rad = qDegreesToRadians(vp.bearing);
    double bearing_expand = 1.0 + 0.42 * std::abs(std::sin(2.0 * bearing_rad));
    int tiles_x = (int) std::ceil(vp.width / scaled_tile / 2.0 * bearing_expand) + 2;
    int tiles_y = (int) std::ceil(vp.height / scaled_tile / 2.0 * pitch_factor * bearing_expand) + 2;

    /* Pixel offset: center of the viewport maps to center_tx/center_ty.
     * The fractional part determines the sub-tile offset. */
    double cx_frac = center_tx - std::floor(center_tx);
    double cy_frac = center_ty - std::floor(center_ty);

    int center_tile_x = (int) std::floor(center_tx);
    int center_tile_y = (int) std::floor(center_ty);

    double origin_px = vp.width / 2.0 - cx_frac * scaled_tile;
    double origin_py = vp.height / 2.0 - cy_frac * scaled_tile;

    for (int dy = -tiles_y; dy <= tiles_y; dy++) {
        for (int dx = -tiles_x; dx <= tiles_x; dx++) {
            int tx = center_tile_x + dx;
            int ty = center_tile_y + dy;

            /* Wrap X around the world, skip out-of-range Y */
            tx = ((tx % n) + n) % n;
            if (ty < 0 || ty >= n)
                continue;

            ViewportTile vt;
            vt.coord.z = base_zoom;
            vt.coord.x = tx;
            vt.coord.y = ty;
            vt.pixel_x = origin_px + dx * scaled_tile;
            vt.pixel_y = origin_py + dy * scaled_tile;

            /* Skip tiles entirely outside the viewport (with margin) */
            if (vt.pixel_x + scaled_tile < -scaled_tile
                || vt.pixel_x > vp.width + scaled_tile
                || vt.pixel_y + scaled_tile < -scaled_tile * pitch_factor
                || vt.pixel_y > vp.height + scaled_tile)
                continue;

            result.append(vt);
        }
    }

    return result;
}

QPointF geo_to_pixel(double lon, double lat, const MapViewport &vp)
{
    int base_zoom = qBound(0, (int) std::floor(vp.zoom), 20);
    double frac = vp.zoom - base_zoom;
    double scale = std::pow(2.0, frac);
    double scaled_tile = TILE_SIZE * scale;

    double center_tx = lon_to_tile_x(vp.center_lon, base_zoom);
    double center_ty = lat_to_tile_y(vp.center_lat, base_zoom);

    double point_tx = lon_to_tile_x(lon, base_zoom);
    double point_ty = lat_to_tile_y(lat, base_zoom);

    double px = vp.width / 2.0 + (point_tx - center_tx) * scaled_tile;
    double py = vp.height / 2.0 + (point_ty - center_ty) * scaled_tile;

    return QPointF(px, py);
}

} // namespace TileMath
