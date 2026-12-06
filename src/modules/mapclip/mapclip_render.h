/*
 * mapclip_render.h -- Shared rendering logic for Map Clip producer & filter
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef MAPCLIP_RENDER_H
#define MAPCLIP_RENDER_H

#include "producer_mapclip.h"

extern "C" {
#include <framework/mlt.h>
}

/** Rendering context — abstracts over producer vs filter caller. */
struct MapRenderContext {
    mlt_properties props;    /* properties source (filter or producer) */
    mlt_position position;   /* current frame position */
    mlt_position length;     /* clip length (for animation interpolation) */
    mlt_profile profile;     /* video profile */
    mlt_service service;     /* service handle (for profile fallback) */
    bool realtime = false;   /* true = interactive preview (non-blocking tile fetch) */
};

/** Lazy-initialize the mapclip_private data on first use.
 *  Caller must ensure QApplication exists before calling this. */
mapclip_private *mapclip_get_or_init_pdata(mlt_properties props);

/** Main map rendering function — produces a complete RGBA frame.
 *  Caller must hold service lock. Does NOT call ensureQApp. */
int mapclip_render_image(MapRenderContext &ctx, mapclip_private *pdata,
                         uint8_t **buffer, mlt_image_format *format,
                         int *width, int *height);

/** Set all default property values (shared between producer_init and filter_init). */
void mapclip_set_defaults(mlt_properties props, mlt_profile profile);

/** Delete all objects in mapclip_private. */
void mapclip_destroy_pdata(mapclip_private *pdata);

#endif /* MAPCLIP_RENDER_H */
