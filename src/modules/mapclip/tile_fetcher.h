/*
 * tile_fetcher.h -- Async tile fetcher via QNetworkAccessManager
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef TILE_FETCHER_H
#define TILE_FETCHER_H

#include "tile_cache.h"
#include "tile_math.h"

#include <QMutex>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>
#include <QThread>
#include <QWaitCondition>

class TileFetchWorker : public QObject
{
    Q_OBJECT
public:
    explicit TileFetchWorker(TileCache *cache, QObject *parent = nullptr);
    ~TileFetchWorker();

public Q_SLOTS:
    void requestTile(const TileCoord &coord);
    void setMaxConcurrent(int max);

Q_SIGNALS:
    void tileReady(TileCoord coord);
    void tileFailed(TileCoord coord, QString error);

private Q_SLOTS:
    void onReplyFinished();

private:
    void startFetch(const TileCoord &coord);

    TileCache *m_cache;
    QNetworkAccessManager *m_nam;
    QSet<quint64> m_pending; /* tiles currently being fetched */
    QVector<TileCoord> m_queue; /* requests waiting for a free slot */
    int m_maxConcurrent = 6;
};

class TileFetcher : public QObject
{
    Q_OBJECT
public:
    explicit TileFetcher(TileCache *cache, QObject *parent = nullptr);
    ~TileFetcher();

    /* Request a tile. If already cached, returns immediately.
     * Otherwise, queues async fetch. Use ensureTiles() for blocking. */
    void requestTile(const TileCoord &coord);

    /* Set maximum concurrent HTTP requests (default 6).
     * Use lower values for secondary fetchers (hillshade/DEM) to avoid
     * starving the base map fetcher of bandwidth. Thread-safe. */
    void setMaxConcurrent(int max);

    /* Block until all requested tiles are fetched or timeout (ms).
     * Returns number of tiles that failed. */
    int ensureTiles(const QVector<TileCoord> &coords, int timeoutMs = 5000);

Q_SIGNALS:
    void doRequestTile(const TileCoord &coord);
    void tileReady(TileCoord coord);

private:
    TileCache *m_cache;
    QThread m_workerThread;
    TileFetchWorker *m_worker;

    QMutex m_waitMutex;
    QWaitCondition m_waitCond;
    QSet<quint64> m_waitingFor;
};

#endif /* TILE_FETCHER_H */
