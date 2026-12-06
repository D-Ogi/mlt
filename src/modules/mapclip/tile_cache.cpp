/*
 * tile_cache.cpp -- Disk-first tile cache with memory LRU
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "tile_cache.h"

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QPainterPath>
#include <QStandardPaths>

extern "C" {
#include <framework/mlt_log.h>
}

#ifdef _WIN32
#include <shlobj.h>
#include <windows.h>
#endif

TileCache::TileCache(const QString &providerUrlTemplate, int ttlSeconds, const QString &layer)
    : m_urlTemplate(providerUrlTemplate)
    , m_layer(layer)
    , m_ttlSeconds(ttlSeconds)
    , m_memoryCache(200) /* ~200 tiles in memory LRU */
{
    m_cacheDir = cacheBaseDir();
}

TileCache::~TileCache()
{
    closeMBTiles();
}

void TileCache::setProvider(const QString &urlTemplate, const QString &subdomains)
{
    QMutexLocker lock(&m_mutex);
    if (m_urlTemplate != urlTemplate || m_subdomains != subdomains) {
        m_urlTemplate = urlTemplate;
        m_subdomains = subdomains;
    }
}

void TileCache::setLayer(const QString &layer)
{
    m_layer = layer;
}

QString TileCache::layer() const
{
    return m_layer;
}

void TileCache::setCacheMode(CacheMode mode)
{
    m_mode = mode;
}

QString TileCache::cacheBaseDir()
{
#ifdef _WIN32
    char appdata[MAX_PATH] = {0};
    if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_APPDATA, NULL, 0, appdata))) {
        return QString::fromLocal8Bit(appdata) + QStringLiteral("/mlt/tile_cache");
    }
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
           + QStringLiteral("/mlt/tile_cache");
#else
    const char *home = getenv("HOME");
    if (home)
        return QString::fromLocal8Bit(home) + QStringLiteral("/.local/share/mlt/tile_cache");
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
           + QStringLiteral("/mlt/tile_cache");
#endif
}

QString TileCache::providerHash() const
{
    QByteArray hash = QCryptographicHash::hash(m_urlTemplate.toUtf8(), QCryptographicHash::Md5);
    return QString::fromLatin1(hash.toHex().left(12));
}

QString TileCache::diskPath(const TileCoord &coord) const
{
    if (m_layer.isEmpty()) {
        return QString("%1/%2/%3/%4/%5.png")
            .arg(m_cacheDir)
            .arg(providerHash())
            .arg(coord.z)
            .arg(coord.x)
            .arg(coord.y);
    }
    return QString("%1/%2/%3/%4/%5/%6.png")
        .arg(m_cacheDir)
        .arg(providerHash())
        .arg(m_layer)
        .arg(coord.z)
        .arg(coord.x)
        .arg(coord.y);
}

quint64 TileCache::tileKey(const TileCoord &c)
{
    return ((quint64) c.z << 40) | ((quint64) (c.x & 0xFFFFF) << 20) | (quint64) (c.y & 0xFFFFF);
}

bool TileCache::isTileExpired(const QString &path) const
{
    QFileInfo fi(path);
    if (!fi.exists())
        return true;
    qint64 age = fi.lastModified().secsTo(QDateTime::currentDateTime());
    return age > m_ttlSeconds;
}

QImage TileCache::getTile(const TileCoord &coord)
{
    QMutexLocker lock(&m_mutex);

    quint64 key = tileKey(coord);

    /* Check memory LRU first */
    QImage *cached = m_memoryCache.object(key);
    if (cached)
        return *cached;

    /* Check MBTiles source (before disk cache) */
    if (m_mbtilesOpen) {
        QImage mbtImg = getTileFromMBTiles(coord);
        if (!mbtImg.isNull()) {
            m_memoryCache.insert(key, new QImage(mbtImg));
            return mbtImg;
        }
    }

    /* Check disk */
    QString path = diskPath(coord);
    QImage img;
    if (QFile::exists(path) && (m_mode == CacheMode::Strict || !isTileExpired(path))) {
        if (img.load(path)) {
            m_memoryCache.insert(key, new QImage(img));
            return img;
        }
    }

    return QImage(); /* null = not cached */
}

void TileCache::putTile(const TileCoord &coord, const QByteArray &data)
{
    QMutexLocker lock(&m_mutex);

    /* Decode image */
    QImage img;
    if (!img.loadFromData(data)) {
        mlt_log_warning(nullptr,
                        "[mapclip] Failed to decode tile %d/%d/%d\n",
                        coord.z,
                        coord.x,
                        coord.y);
        return;
    }

    quint64 key = tileKey(coord);
    m_memoryCache.insert(key, new QImage(img));

    if (m_mode == CacheMode::Bypass)
        return;

    /* Write to disk (atomic: write .tmp then rename) */
    QString path = diskPath(coord);
    QDir().mkpath(QFileInfo(path).absolutePath());

    QString tmpPath = path + QStringLiteral(".tmp");
    QFile f(tmpPath);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(data);
        f.close();
        /* Remove old file and rename */
        QFile::remove(path);
        QFile::rename(tmpPath, path);
    }
}

bool TileCache::hasTile(const TileCoord &coord)
{
    QMutexLocker lock(&m_mutex);

    quint64 key = tileKey(coord);
    if (m_memoryCache.contains(key))
        return true;

    if (m_mbtilesOpen && !getTileFromMBTiles(coord).isNull())
        return true;

    QString path = diskPath(coord);
    return QFile::exists(path) && (m_mode == CacheMode::Strict || !isTileExpired(path));
}

QString TileCache::buildTileUrl(const TileCoord &coord) const
{
    QString url = m_urlTemplate;
    url.replace(QStringLiteral("{z}"), QString::number(coord.z));
    url.replace(QStringLiteral("{x}"), QString::number(coord.x));
    url.replace(QStringLiteral("{y}"), QString::number(coord.y));

    /* Handle {s} subdomain substitution */
    if (url.contains(QStringLiteral("{s}")) && !m_subdomains.isEmpty()) {
        QStringList subs = m_subdomains.split(QLatin1Char(','), Qt::SkipEmptyParts);
        if (!subs.isEmpty()) {
            int idx = (coord.x + coord.y) % subs.size();
            url.replace(QStringLiteral("{s}"), subs[idx].trimmed());
        }
    }

    /* Handle {key} API key substitution */
    /* Not yet — API key is appended as query param if needed */

    return url;
}

bool TileCache::loadMBTiles(const QString &path)
{
    closeMBTiles();

    if (path.isEmpty())
        return false;

    /* Each TileCache instance needs a unique connection name */
    m_mbtilesConnName = QString("mbtiles_%1").arg((quintptr) this, 0, 16);

    m_mbtilesDb = QSqlDatabase::addDatabase("QSQLITE", m_mbtilesConnName);
    m_mbtilesDb.setDatabaseName(path);
    m_mbtilesDb.setConnectOptions("QSQLITE_OPEN_READONLY");

    if (!m_mbtilesDb.open()) {
        mlt_log_warning(nullptr,
                        "[mapclip] Cannot open MBTiles: %s (%s)\n",
                        path.toUtf8().constData(),
                        m_mbtilesDb.lastError().text().toUtf8().constData());
        return false;
    }

    /* Verify it has a tiles table */
    QSqlQuery q(m_mbtilesDb);
    if (!q.exec("SELECT count(*) FROM tiles LIMIT 1")) {
        mlt_log_warning(nullptr,
                        "[mapclip] MBTiles has no tiles table: %s\n",
                        path.toUtf8().constData());
        m_mbtilesDb.close();
        return false;
    }

    m_mbtilesOpen = true;
    m_mbtilesPath = path;

    /* Read metadata for logging */
    QString name = mbtilesMetadata("name");
    QString format = mbtilesMetadata("format");
    mlt_log_info(nullptr,
                 "[mapclip] Loaded MBTiles: %s (format: %s)\n",
                 name.toUtf8().constData(),
                 format.toUtf8().constData());

    return true;
}

void TileCache::closeMBTiles()
{
    if (m_mbtilesOpen) {
        m_mbtilesDb.close();
        m_mbtilesOpen = false;
        m_mbtilesPath.clear();
    }
    if (!m_mbtilesConnName.isEmpty()) {
        QSqlDatabase::removeDatabase(m_mbtilesConnName);
        m_mbtilesConnName.clear();
    }
}

QString TileCache::mbtilesMetadata(const QString &key) const
{
    if (!m_mbtilesOpen)
        return QString();
    QSqlQuery q(m_mbtilesDb);
    q.prepare("SELECT value FROM metadata WHERE name = ?");
    q.addBindValue(key);
    if (q.exec() && q.next())
        return q.value(0).toString();
    return QString();
}

QImage TileCache::getTileFromMBTiles(const TileCoord &coord)
{
    if (!m_mbtilesOpen)
        return QImage();

    /* MBTiles uses TMS y-coordinate: tms_y = (2^zoom - 1) - slippy_y */
    int tms_y = (1 << coord.z) - 1 - coord.y;

    QSqlQuery q(m_mbtilesDb);
    q.prepare("SELECT tile_data FROM tiles WHERE zoom_level = ? AND tile_column = ? AND tile_row = ?");
    q.addBindValue(coord.z);
    q.addBindValue(coord.x);
    q.addBindValue(tms_y);

    if (q.exec() && q.next()) {
        QByteArray data = q.value(0).toByteArray();
        QImage img;
        if (img.loadFromData(data))
            return img;
    }

    return QImage();
}

int TileCache::exportToMBTiles(const QString &outputPath, const QString &name) const
{
    QString connName = QString("mbtiles_export_%1").arg((quintptr) this, 0, 16);
    int exported = 0;

    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", connName);
        db.setDatabaseName(outputPath);

        if (!db.open()) {
            mlt_log_warning(nullptr,
                            "[mapclip] Cannot create MBTiles: %s\n",
                            outputPath.toUtf8().constData());
            db.close();
            QSqlDatabase::removeDatabase(connName);
            return -1;
        }

        QSqlQuery q(db);

        /* Create MBTiles schema */
        q.exec("CREATE TABLE IF NOT EXISTS metadata (name TEXT, value TEXT)");
        q.exec("CREATE TABLE IF NOT EXISTS tiles "
               "(zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, tile_data BLOB)");
        q.exec("CREATE UNIQUE INDEX IF NOT EXISTS tile_index "
               "ON tiles (zoom_level, tile_column, tile_row)");

        /* Helper: insert or replace metadata key */
        auto setMeta = [&](const QString &key, const QString &value) {
            q.prepare("INSERT OR REPLACE INTO metadata (name, value) VALUES (?, ?)");
            q.addBindValue(key);
            q.addBindValue(value);
            q.exec();
        };

        setMeta("name", name.isEmpty() ? QStringLiteral("Map Clip Export") : name);
        setMeta("format", QStringLiteral("png"));
        setMeta("type", QStringLiteral("baselayer"));
        setMeta("version", QStringLiteral("1"));
        setMeta("description", QStringLiteral("Exported from Kdenlive Map Clip tile cache"));

        /* Scan the provider's cache directory for tiles */
        QString provDir = QString("%1/%2").arg(m_cacheDir, providerHash());
        QDir baseDir(provDir);
        if (!baseDir.exists()) {
            mlt_log_warning(nullptr, "[mapclip] No cached tiles to export for current provider\n");
            db.close();
            QSqlDatabase::removeDatabase(connName);
            return 0;
        }

        int minZoom = 99, maxZoom = 0;
        double minLon = 180, minLat = 90, maxLon = -180, maxLat = -90;

        db.transaction();

        const QStringList zDirs = baseDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &zStr : zDirs) {
            int z = zStr.toInt();
            QDir zDir(baseDir.filePath(zStr));
            const QStringList xDirs = zDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);

            for (const QString &xStr : xDirs) {
                int x = xStr.toInt();
                QDir xDir(zDir.filePath(xStr));
                const QStringList yFiles = xDir.entryList(QStringList() << "*.png", QDir::Files);

                for (const QString &yFile : yFiles) {
                    int y = yFile.left(yFile.lastIndexOf('.')).toInt();

                    QFile f(xDir.filePath(yFile));
                    if (!f.open(QIODevice::ReadOnly))
                        continue;
                    QByteArray data = f.readAll();
                    f.close();

                    /* MBTiles uses TMS y: tms_y = (2^z - 1) - slippy_y */
                    int tms_y = (1 << z) - 1 - y;

                    q.prepare("INSERT OR REPLACE INTO tiles "
                              "(zoom_level, tile_column, tile_row, tile_data) VALUES (?, ?, ?, ?)");
                    q.addBindValue(z);
                    q.addBindValue(x);
                    q.addBindValue(tms_y);
                    q.addBindValue(data);
                    q.exec();

                    exported++;
                    minZoom = qMin(minZoom, z);
                    maxZoom = qMax(maxZoom, z);

                    /* Compute geographic bounds from tile coordinates */
                    double tileLon = TileMath::tile_x_to_lon(x, z);
                    double tileLat = TileMath::tile_y_to_lat(y, z);
                    double tileLon2 = TileMath::tile_x_to_lon(x + 1, z);
                    double tileLat2 = TileMath::tile_y_to_lat(y + 1, z);
                    minLon = qMin(minLon, qMin(tileLon, tileLon2));
                    maxLon = qMax(maxLon, qMax(tileLon, tileLon2));
                    minLat = qMin(minLat, qMin(tileLat, tileLat2));
                    maxLat = qMax(maxLat, qMax(tileLat, tileLat2));
                }
            }
        }

        db.commit();

        if (exported > 0) {
            setMeta("minzoom", QString::number(minZoom));
            setMeta("maxzoom", QString::number(maxZoom));
            setMeta("bounds", QString("%1,%2,%3,%4")
                                  .arg(minLon)
                                  .arg(minLat)
                                  .arg(maxLon)
                                  .arg(maxLat));
        }

        mlt_log_info(nullptr,
                     "[mapclip] Exported %d tiles to MBTiles: %s\n",
                     exported,
                     outputPath.toUtf8().constData());

        db.close();
    }

    QSqlDatabase::removeDatabase(connName);
    return exported;
}

QImage TileCache::placeholderTile()
{
    static QImage placeholder;
    if (placeholder.isNull()) {
        const int S = TileMath::TILE_SIZE;
        placeholder = QImage(S, S, QImage::Format_ARGB32_Premultiplied);
        placeholder.fill(QColor(235, 235, 230));

        QPainter painter(&placeholder);
        painter.setRenderHint(QPainter::Antialiasing, true);

        /* Subtle crosshatch grid */
        QPen gridPen(QColor(215, 215, 210), 1.0);
        painter.setPen(gridPen);
        for (int y = 0; y < S; y += 32) {
            painter.drawLine(0, y, S, y);
        }
        for (int x = 0; x < S; x += 32) {
            painter.drawLine(x, 0, x, S);
        }

        /* Center "loading" icon: a small map pin silhouette */
        int cx = S / 2;
        int cy = S / 2;
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(190, 190, 185));

        /* Pin body (teardrop) */
        QPainterPath pin;
        pin.addEllipse(cx - 8, cy - 14, 16, 16);
        pin.moveTo(cx, cy + 6);
        pin.lineTo(cx - 6, cy - 4);
        pin.lineTo(cx + 6, cy - 4);
        pin.closeSubpath();
        painter.drawPath(pin);

        /* Inner dot */
        painter.setBrush(QColor(235, 235, 230));
        painter.drawEllipse(QPointF(cx, cy - 6), 4, 4);

        painter.end();
    }
    return placeholder;
}
