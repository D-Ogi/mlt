/*
 * tile_fetcher.cpp -- Async tile fetcher via QNetworkAccessManager
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "tile_fetcher.h"

#include <QEventLoop>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

extern "C" {
#include <framework/mlt_log.h>
}

/* ---- TileFetchWorker (lives in worker thread) ---- */

TileFetchWorker::TileFetchWorker(TileCache *cache, QObject *parent)
    : QObject(parent)
    , m_cache(cache)
    , m_nam(nullptr)
{
}

TileFetchWorker::~TileFetchWorker()
{
    delete m_nam;
}

void TileFetchWorker::setMaxConcurrent(int max)
{
    m_maxConcurrent = qMax(1, max);
}

void TileFetchWorker::requestTile(const TileCoord &coord)
{
    /* Lazy-init NAM in the worker thread (must be created in thread with event loop) */
    if (!m_nam) {
        m_nam = new QNetworkAccessManager(this);
    }

    quint64 key = ((quint64) coord.z << 40) | ((quint64) (coord.x & 0xFFFFF) << 20)
                  | (quint64) (coord.y & 0xFFFFF);

    /* Skip if already fetching this tile */
    if (m_pending.contains(key))
        return;

    /* Skip if already cached */
    if (m_cache->hasTile(coord)) {
        Q_EMIT tileReady(coord);
        return;
    }

    /* Skip if already queued */
    for (const auto &q : m_queue) {
        if (q.z == coord.z && q.x == coord.x && q.y == coord.y)
            return;
    }

    /* Throttle: queue if at max concurrent requests */
    if (m_pending.size() >= m_maxConcurrent) {
        m_queue.append(coord);
        return;
    }

    startFetch(coord);
}

void TileFetchWorker::startFetch(const TileCoord &coord)
{
    quint64 key = ((quint64) coord.z << 40) | ((quint64) (coord.x & 0xFFFFF) << 20)
                  | (quint64) (coord.y & 0xFFFFF);

    m_pending.insert(key);

    QString url = m_cache->buildTileUrl(coord);
    QNetworkRequest req{QUrl(url)};
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("MLT-MapClip/1.0"));
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferNetwork);

    QNetworkReply *reply = m_nam->get(req);
    reply->setProperty("tile_z", coord.z);
    reply->setProperty("tile_x", coord.x);
    reply->setProperty("tile_y", coord.y);
    reply->setProperty("tile_key", key);

    connect(reply, &QNetworkReply::finished, this, &TileFetchWorker::onReplyFinished);
}

void TileFetchWorker::onReplyFinished()
{
    QNetworkReply *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply)
        return;

    TileCoord coord;
    coord.z = reply->property("tile_z").toInt();
    coord.x = reply->property("tile_x").toInt();
    coord.y = reply->property("tile_y").toInt();
    quint64 key = reply->property("tile_key").toULongLong();

    m_pending.remove(key);

    if (reply->error() == QNetworkReply::NoError) {
        QByteArray data = reply->readAll();
        m_cache->putTile(coord, data);
        Q_EMIT tileReady(coord);
    } else {
        int retryCount = reply->property("retry_count").toInt();
        if (retryCount < 2) {
            /* Retry up to 2 more times (3 total attempts) */
            mlt_log_info(nullptr,
                         "[mapclip] Tile %d/%d/%d fetch failed, retrying (%d/3): %s\n",
                         coord.z, coord.x, coord.y, retryCount + 1,
                         reply->errorString().toUtf8().constData());

            QString url = m_cache->buildTileUrl(coord);
            QNetworkRequest req{QUrl(url)};
            req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("MLT-MapClip/1.0"));
            req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferNetwork);

            m_pending.insert(key);
            QNetworkReply *retry = m_nam->get(req);
            retry->setProperty("tile_z", coord.z);
            retry->setProperty("tile_x", coord.x);
            retry->setProperty("tile_y", coord.y);
            retry->setProperty("tile_key", key);
            retry->setProperty("retry_count", retryCount + 1);
            connect(retry, &QNetworkReply::finished, this, &TileFetchWorker::onReplyFinished);
        } else {
            mlt_log_warning(nullptr,
                            "[mapclip] Tile fetch failed %d/%d/%d after 3 attempts: %s\n",
                            coord.z, coord.x, coord.y,
                            reply->errorString().toUtf8().constData());
            Q_EMIT tileFailed(coord, reply->errorString());
        }
    }

    reply->deleteLater();

    /* Drain queued requests now that a slot freed up */
    while (!m_queue.isEmpty() && m_pending.size() < m_maxConcurrent) {
        TileCoord next = m_queue.takeFirst();
        /* Re-check cache in case it arrived while queued */
        if (m_cache->hasTile(next)) {
            Q_EMIT tileReady(next);
            continue;
        }
        startFetch(next);
    }
}

/* ---- TileFetcher (main-thread API) ---- */

TileFetcher::TileFetcher(TileCache *cache, QObject *parent)
    : QObject(parent)
    , m_cache(cache)
{
    m_worker = new TileFetchWorker(cache);
    m_worker->moveToThread(&m_workerThread);

    connect(&m_workerThread, &QThread::finished, m_worker, &QObject::deleteLater);

    /* Cross-thread signal for requesting tiles */
    qRegisterMetaType<TileCoord>("TileCoord");
    connect(this, &TileFetcher::doRequestTile, m_worker, &TileFetchWorker::requestTile);
    connect(m_worker, &TileFetchWorker::tileReady, this, [this](TileCoord coord) {
        quint64 key = ((quint64) coord.z << 40) | ((quint64) (coord.x & 0xFFFFF) << 20)
                      | (quint64) (coord.y & 0xFFFFF);
        QMutexLocker lock(&m_waitMutex);
        m_waitingFor.remove(key);
        if (m_waitingFor.isEmpty())
            m_waitCond.wakeAll();
        Q_EMIT tileReady(coord);
    });
    connect(m_worker, &TileFetchWorker::tileFailed, this, [this](TileCoord coord, QString) {
        quint64 key = ((quint64) coord.z << 40) | ((quint64) (coord.x & 0xFFFFF) << 20)
                      | (quint64) (coord.y & 0xFFFFF);
        QMutexLocker lock(&m_waitMutex);
        m_waitingFor.remove(key);
        if (m_waitingFor.isEmpty())
            m_waitCond.wakeAll();
    });

    m_workerThread.start();
}

TileFetcher::~TileFetcher()
{
    m_workerThread.quit();
    m_workerThread.wait(3000);
}

void TileFetcher::requestTile(const TileCoord &coord)
{
    Q_EMIT doRequestTile(coord);
}

void TileFetcher::setMaxConcurrent(int max)
{
    QMetaObject::invokeMethod(m_worker, "setMaxConcurrent", Qt::QueuedConnection,
                              Q_ARG(int, max));
}

int TileFetcher::ensureTiles(const QVector<TileCoord> &coords, int timeoutMs)
{
    QVector<TileCoord> needed;
    for (const auto &c : coords) {
        if (!m_cache->hasTile(c))
            needed.append(c);
    }

    if (needed.isEmpty())
        return 0;

    {
        QMutexLocker lock(&m_waitMutex);
        m_waitingFor.clear();
        for (const auto &c : needed) {
            quint64 key = ((quint64) c.z << 40) | ((quint64) (c.x & 0xFFFFF) << 20)
                          | (quint64) (c.y & 0xFFFFF);
            m_waitingFor.insert(key);
        }
    }

    /* Request all tiles */
    for (const auto &c : needed)
        Q_EMIT doRequestTile(c);

    /* Wait for completion or timeout */
    QMutexLocker lock(&m_waitMutex);
    if (!m_waitingFor.isEmpty()) {
        m_waitCond.wait(&m_waitMutex, timeoutMs);
    }

    return m_waitingFor.size(); /* number of tiles that failed/timed out */
}
