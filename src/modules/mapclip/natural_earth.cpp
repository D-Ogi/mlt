/*
 * natural_earth.cpp -- Natural Earth country boundaries index
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "natural_earth.h"
#include "tile_math.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>

NaturalEarthIndex::NaturalEarthIndex() {}

NaturalEarthIndex::~NaturalEarthIndex() {}

/* ─── Load GeoJSON ────────────────────────────────────────────── */

int NaturalEarthIndex::load(const QString &geojsonPath, NaturalEarthScale scale)
{
    QFile f(geojsonPath);
    if (!f.open(QIODevice::ReadOnly))
        return -1;

    QByteArray data = f.readAll();
    f.close();

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(data, &err);
    if (doc.isNull())
        return -1;

    QJsonArray features = doc.object().value(QLatin1String("features")).toArray();
    if (features.isEmpty())
        return -1;

    QVector<NaturalEarthCountry> countries;
    countries.reserve(features.size());

    for (const QJsonValue &val : features) {
        if (!val.isObject())
            continue;
        NaturalEarthCountry c = parseFeature(val.toObject());
        if (!c.name.isEmpty())
            countries.append(std::move(c));
    }

    QMutexLocker lock(&m_mutex);

    switch (scale) {
    case NaturalEarthScale::NE_110m: m_countries110m = std::move(countries); break;
    case NaturalEarthScale::NE_50m:  m_countries50m = std::move(countries); break;
    case NaturalEarthScale::NE_10m:  m_countries10m = std::move(countries); break;
    }

    buildIndices(scale);
    return countriesForScale(scale).size();
}

bool NaturalEarthIndex::hasScale(NaturalEarthScale scale) const
{
    QMutexLocker lock(&m_mutex);
    return !countriesForScale(scale).isEmpty();
}

NaturalEarthScale NaturalEarthIndex::bestScale(double zoom) const
{
    if (zoom >= 8.0 && hasScale(NaturalEarthScale::NE_10m))
        return NaturalEarthScale::NE_10m;
    if (zoom >= 5.0 && hasScale(NaturalEarthScale::NE_50m))
        return NaturalEarthScale::NE_50m;
    if (hasScale(NaturalEarthScale::NE_110m))
        return NaturalEarthScale::NE_110m;
    /* Fallback chain */
    if (hasScale(NaturalEarthScale::NE_50m))
        return NaturalEarthScale::NE_50m;
    return NaturalEarthScale::NE_10m;
}

const QVector<NaturalEarthCountry> &NaturalEarthIndex::countries(NaturalEarthScale scale) const
{
    return countriesForScale(scale);
}

/* ─── Lookup ──────────────────────────────────────────────────── */

const NaturalEarthCountry *NaturalEarthIndex::findCountry(const QString &query,
                                                            NaturalEarthScale scale) const
{
    if (query.isEmpty())
        return nullptr;

    QMutexLocker lock(&m_mutex);
    const auto &countries = countriesForScale(scale);
    if (countries.isEmpty())
        return nullptr;

    QString upper = query.toUpper().trimmed();
    QString lower = query.toLower().trimmed();

    /* Try ISO A2 first (2 chars) */
    if (upper.length() == 2) {
        const auto &idx = isoA2IndexForScale(scale);
        auto it = idx.find(upper);
        if (it != idx.end())
            return &countries[it.value()];
    }

    /* Try ISO A3 (3 chars) */
    if (upper.length() == 3) {
        const auto &idx = isoA3IndexForScale(scale);
        auto it = idx.find(upper);
        if (it != idx.end())
            return &countries[it.value()];
    }

    /* Try name (case-insensitive) */
    {
        const auto &idx = nameIndexForScale(scale);
        auto it = idx.find(lower);
        if (it != idx.end())
            return &countries[it.value()];
    }

    return nullptr;
}

const NaturalEarthCountry *NaturalEarthIndex::findCountry(const QString &query, double zoom) const
{
    return findCountry(query, bestScale(zoom));
}

/* ─── Geometry: screen path ───────────────────────────────────── */

QPainterPath NaturalEarthIndex::screenPath(const NaturalEarthCountry &country,
                                            const MapViewport &vp) const
{
    QPainterPath path;
    for (const auto &ring : country.rings) {
        if (ring.size() < 3)
            continue;
        QPointF start = TileMath::geo_to_pixel(ring[0].x(), ring[0].y(), vp);
        path.moveTo(start);
        for (int i = 1; i < ring.size(); i++) {
            QPointF pt = TileMath::geo_to_pixel(ring[i].x(), ring[i].y(), vp);
            path.lineTo(pt);
        }
        path.closeSubpath();
    }
    return path;
}

QVector<QPair<int, QPainterPath>> NaturalEarthIndex::allScreenPaths(const MapViewport &vp) const
{
    NaturalEarthScale scale = bestScale(vp.zoom);
    const auto &ctrs = countriesForScale(scale);

    QVector<QPair<int, QPainterPath>> result;
    result.reserve(ctrs.size());

    for (int i = 0; i < ctrs.size(); i++) {
        if (!isVisible(ctrs[i], vp))
            continue;
        result.append({i, screenPath(ctrs[i], vp)});
    }
    return result;
}

/* ─── Visibility / bbox ───────────────────────────────────────── */

bool NaturalEarthIndex::isVisible(const NaturalEarthCountry &country,
                                   const MapViewport &vp) const
{
    /* Quick reject: convert country bbox corners to screen and check overlap */
    QPointF tl = TileMath::geo_to_pixel(country.bbox.left(), country.bbox.top(), vp);
    QPointF br = TileMath::geo_to_pixel(country.bbox.right(), country.bbox.bottom(), vp);

    double minX = qMin(tl.x(), br.x());
    double maxX = qMax(tl.x(), br.x());
    double minY = qMin(tl.y(), br.y());
    double maxY = qMax(tl.y(), br.y());

    /* Expand the viewport check by 10% margin for features partially on screen */
    double mx = vp.width * 0.1;
    double my = vp.height * 0.1;

    return maxX >= -mx && minX <= vp.width + mx
        && maxY >= -my && minY <= vp.height + my;
}

QRectF NaturalEarthIndex::screenBBox(const NaturalEarthCountry &country,
                                      const MapViewport &vp) const
{
    QPointF tl = TileMath::geo_to_pixel(country.bbox.left(), country.bbox.top(), vp);
    QPointF br = TileMath::geo_to_pixel(country.bbox.right(), country.bbox.bottom(), vp);
    return QRectF(tl, br).normalized();
}

/* ─── Internal: parse feature ─────────────────────────────────── */

NaturalEarthCountry NaturalEarthIndex::parseFeature(const QJsonObject &feature)
{
    NaturalEarthCountry c;

    QJsonObject props = feature.value(QLatin1String("properties")).toObject();
    c.name      = props.value(QLatin1String("NAME")).toString();
    c.isoA2     = props.value(QLatin1String("ISO_A2")).toString();
    c.isoA3     = props.value(QLatin1String("ISO_A3")).toString();
    c.continent = props.value(QLatin1String("CONTINENT")).toString();
    c.mapcolor7 = props.value(QLatin1String("MAPCOLOR7")).toInt(1);
    c.labelX    = props.value(QLatin1String("LABEL_X")).toDouble();
    c.labelY    = props.value(QLatin1String("LABEL_Y")).toDouble();

    /* Parse geometry */
    QJsonObject geom = feature.value(QLatin1String("geometry")).toObject();
    QString gtype = geom.value(QLatin1String("type")).toString();
    QJsonArray coords = geom.value(QLatin1String("coordinates")).toArray();

    double minLon = 180, maxLon = -180, minLat = 90, maxLat = -90;

    auto parseRing = [&](const QJsonArray &ringArr) -> QVector<QPointF> {
        QVector<QPointF> ring;
        ring.reserve(ringArr.size());
        for (const QJsonValue &ptVal : ringArr) {
            QJsonArray pt = ptVal.toArray();
            if (pt.size() >= 2) {
                double lon = pt[0].toDouble();
                double lat = pt[1].toDouble();
                ring.append(QPointF(lon, lat));
                minLon = qMin(minLon, lon);
                maxLon = qMax(maxLon, lon);
                minLat = qMin(minLat, lat);
                maxLat = qMax(maxLat, lat);
            }
        }
        return ring;
    };

    if (gtype == QLatin1String("Polygon")) {
        for (const QJsonValue &ringVal : coords) {
            QVector<QPointF> ring = parseRing(ringVal.toArray());
            if (!ring.isEmpty())
                c.rings.append(std::move(ring));
        }
    } else if (gtype == QLatin1String("MultiPolygon")) {
        c.isMultiPolygon = true;
        for (const QJsonValue &polyVal : coords) {
            QJsonArray polyArr = polyVal.toArray();
            for (const QJsonValue &ringVal : polyArr) {
                QVector<QPointF> ring = parseRing(ringVal.toArray());
                if (!ring.isEmpty())
                    c.rings.append(std::move(ring));
            }
        }
    }

    c.bbox = QRectF(QPointF(minLon, minLat), QPointF(maxLon, maxLat));

    /* Build geo-space QPainterPath for fast later use */
    for (const auto &ring : c.rings) {
        if (ring.size() < 3)
            continue;
        c.geoPath.moveTo(ring[0]);
        for (int i = 1; i < ring.size(); i++)
            c.geoPath.lineTo(ring[i]);
        c.geoPath.closeSubpath();
    }

    return c;
}

/* ─── Internal: build indices ─────────────────────────────────── */

void NaturalEarthIndex::buildIndices(NaturalEarthScale scale)
{
    const auto &ctrs = countriesForScale(scale);
    QHash<QString, int> *a2, *a3, *name;

    switch (scale) {
    case NaturalEarthScale::NE_110m:
        a2 = &m_isoA2Index110m; a3 = &m_isoA3Index110m; name = &m_nameIndex110m; break;
    case NaturalEarthScale::NE_50m:
        a2 = &m_isoA2Index50m; a3 = &m_isoA3Index50m; name = &m_nameIndex50m; break;
    case NaturalEarthScale::NE_10m:
        a2 = &m_isoA2Index10m; a3 = &m_isoA3Index10m; name = &m_nameIndex10m; break;
    default: return;
    }

    a2->clear();
    a3->clear();
    name->clear();

    for (int i = 0; i < ctrs.size(); i++) {
        const auto &c = ctrs[i];
        if (!c.isoA2.isEmpty() && c.isoA2 != QLatin1String("-99"))
            a2->insert(c.isoA2.toUpper(), i);
        if (!c.isoA3.isEmpty() && c.isoA3 != QLatin1String("-99"))
            a3->insert(c.isoA3.toUpper(), i);
        if (!c.name.isEmpty())
            name->insert(c.name.toLower(), i);
    }
}

/* ─── Internal: scale dispatch ────────────────────────────────── */

const QVector<NaturalEarthCountry> &NaturalEarthIndex::countriesForScale(NaturalEarthScale s) const
{
    switch (s) {
    case NaturalEarthScale::NE_50m:  return m_countries50m;
    case NaturalEarthScale::NE_10m:  return m_countries10m;
    default:                          return m_countries110m;
    }
}

const QHash<QString, int> &NaturalEarthIndex::isoA2IndexForScale(NaturalEarthScale s) const
{
    switch (s) {
    case NaturalEarthScale::NE_50m:  return m_isoA2Index50m;
    case NaturalEarthScale::NE_10m:  return m_isoA2Index10m;
    default:                          return m_isoA2Index110m;
    }
}

const QHash<QString, int> &NaturalEarthIndex::isoA3IndexForScale(NaturalEarthScale s) const
{
    switch (s) {
    case NaturalEarthScale::NE_50m:  return m_isoA3Index50m;
    case NaturalEarthScale::NE_10m:  return m_isoA3Index10m;
    default:                          return m_isoA3Index110m;
    }
}

const QHash<QString, int> &NaturalEarthIndex::nameIndexForScale(NaturalEarthScale s) const
{
    switch (s) {
    case NaturalEarthScale::NE_50m:  return m_nameIndex50m;
    case NaturalEarthScale::NE_10m:  return m_nameIndex10m;
    default:                          return m_nameIndex110m;
    }
}
