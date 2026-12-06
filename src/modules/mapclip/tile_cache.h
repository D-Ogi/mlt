/*
 * tile_cache.h -- Disk-first tile cache with memory LRU
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef TILE_CACHE_H
#define TILE_CACHE_H

#include "tile_math.h"

#include <QByteArray>
#include <QCache>
#include <QImage>
#include <QMutex>
#include <QSqlDatabase>
#include <QString>

enum class CacheMode {
    Normal,  /* fetch + cache (default) */
    Strict,  /* offline only — never fetch, use placeholder for missing */
    Bypass,  /* always fetch, don't write cache (debug) */
};

class TileCache
{
public:
    explicit TileCache(const QString &providerUrlTemplate = QString(),
                       int ttlSeconds = 7 * 24 * 3600 /* 7 days */,
                       const QString &layer = QString());
    ~TileCache();

    /* Set / change provider URL template */
    void setProvider(const QString &urlTemplate, const QString &subdomains = QString());

    /* Set / get the layer namespace (e.g. "dem", "hillshade").
     * Tiles for different layers are cached in separate directories. */
    void setLayer(const QString &layer);
    QString layer() const;

    /* Set cache operating mode */
    void setCacheMode(CacheMode mode);

    /* Look up a tile. Returns null QImage if not cached.
     * This checks memory LRU first, then disk. */
    QImage getTile(const TileCoord &coord);

    /* Store a tile (both memory + disk). Raw bytes from HTTP response. */
    void putTile(const TileCoord &coord, const QByteArray &data);

    /* Check if tile exists in cache (memory or disk) without loading. */
    bool hasTile(const TileCoord &coord);

    /* Build the full URL for a tile from the template. */
    QString buildTileUrl(const TileCoord &coord) const;

    /* Generate a placeholder image for missing tiles. */
    static QImage placeholderTile();

    /* Get the cache base directory. */
    static QString cacheBaseDir();

    CacheMode cacheMode() const { return m_mode; }

    /* Load an MBTiles file as tile source. Returns true on success.
     * When loaded, tiles are read from MBTiles first, then HTTP fallback. */
    bool loadMBTiles(const QString &path);

    /* Close any open MBTiles file. */
    void closeMBTiles();

    /* Check if an MBTiles source is loaded. */
    bool hasMBTiles() const { return m_mbtilesOpen; }

    /* Read metadata from MBTiles (e.g., attribution, bounds). */
    QString mbtilesMetadata(const QString &key) const;

    /* Export cached tiles for the current provider to an MBTiles file.
     * Returns number of tiles exported, or -1 on error. */
    int exportToMBTiles(const QString &outputPath, const QString &name = QString()) const;

private:
    QString diskPath(const TileCoord &coord) const;
    QString providerHash() const;
    bool isTileExpired(const QString &path) const;
    QImage getTileFromMBTiles(const TileCoord &coord);

    QString m_urlTemplate;
    QString m_subdomains;
    QString m_layer;
    CacheMode m_mode = CacheMode::Normal;
    int m_ttlSeconds;
    QString m_cacheDir;

    QCache<quint64, QImage> m_memoryCache; /* LRU, ~200 tiles */
    QMutex m_mutex;

    QSqlDatabase m_mbtilesDb;
    bool m_mbtilesOpen = false;
    QString m_mbtilesPath;
    QString m_mbtilesConnName;

    static quint64 tileKey(const TileCoord &c);
};

#endif /* TILE_CACHE_H */
