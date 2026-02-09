/*
 * tile_math.h -- Slippy map tile coordinate math (EPSG:3857 Web Mercator)
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef TILE_MATH_H
#define TILE_MATH_H

#include <QPointF>
#include <QVector>
#include <cmath>

struct TileCoord {
    int z;
    int x;
    int y;

    bool operator==(const TileCoord &o) const { return z == o.z && x == o.x && y == o.y; }
};

inline uint qHash(const TileCoord &t, uint seed = 0)
{
    return qHash(t.z, seed) ^ qHash(t.x) ^ qHash(t.y);
}

struct ViewportTile {
    TileCoord coord;
    double pixel_x; /* destination x in output image (may be fractional) */
    double pixel_y; /* destination y in output image */
};

struct MapViewport {
    double center_lon;
    double center_lat;
    double zoom;      /* fractional zoom (e.g. 12.5) */
    double bearing;   /* degrees clockwise from north */
    double pitch;     /* degrees tilt (0 = top-down) */
    int width;        /* output image width in pixels */
    int height;       /* output image height in pixels */
};

namespace TileMath {

/* Tile size in pixels (standard) */
constexpr int TILE_SIZE = 256;

/* Convert longitude to fractional tile X at given zoom */
double lon_to_tile_x(double lon, int zoom);

/* Convert latitude to fractional tile Y at given zoom (Mercator) */
double lat_to_tile_y(double lat, int zoom);

/* Convert tile X back to longitude */
double tile_x_to_lon(double tile_x, int zoom);

/* Convert tile Y back to latitude */
double tile_y_to_lat(double tile_y, int zoom);

/* Mercator projection: latitude to projected Y (same as gps_parser project_latitude) */
double project_lat(double lat);

/* Inverse Mercator: projected Y to latitude */
double unproject_lat(double projected);

/* Given a viewport, compute all tiles needed and their pixel positions.
 * The returned tiles cover the viewport plus a 1-tile border for smooth panning.
 * bearing/pitch are NOT applied here — they affect which tiles to fetch
 * via an expanded viewport (computed internally). */
QVector<ViewportTile> compute_visible_tiles(const MapViewport &vp);

/* Convert a geographic coordinate to pixel position in the output image,
 * relative to the viewport center. Does NOT apply bearing/pitch warp. */
QPointF geo_to_pixel(double lon, double lat, const MapViewport &vp);

} // namespace TileMath

#endif /* TILE_MATH_H */
