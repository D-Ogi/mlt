/*
 * producer_mapclip.h -- Map Clip generator: tiled basemap + overlays
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef PRODUCER_MAPCLIP_H
#define PRODUCER_MAPCLIP_H

#include "hillshade.h"
#include "map_compositor.h"
#include "overlay_renderer.h"
#include "tile_cache.h"
#include "tile_fetcher.h"
#include "tile_math.h"

extern "C" {
#include <framework/mlt.h>
}

struct mapclip_private {
    TileCache *cache;
    TileFetcher *fetcher;
    MapCompositor *compositor;
    OverlayRenderer *overlay;
    HillshadeRenderer *hillshade;
    TileCache *demCache;       /* separate cache for DEM tiles */
    TileFetcher *demFetcher;   /* separate fetcher for DEM tiles */

    /* Last loaded GPX path — used to detect changes. */
    char last_gpx_path[512];

    /* Last loaded SVG marker icon path — used to detect changes. */
    char last_marker_icon_path[512];

    /* Last loaded MBTiles path — used to detect changes. */
    char last_mbtiles_path[512];
};

#endif /* PRODUCER_MAPCLIP_H */
