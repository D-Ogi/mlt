/*
 * natural_earth.h -- Natural Earth country boundaries index
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef NATURAL_EARTH_H
#define NATURAL_EARTH_H

#include "tile_math.h"

#include <QHash>
#include <QMutex>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>

/* ─── Per-country data ────────────────────────────────────────── */

struct NaturalEarthCountry {
    QString name;
    QString isoA2;       /* ISO 3166-1 alpha-2 (e.g. "PL") */
    QString isoA3;       /* ISO 3166-1 alpha-3 (e.g. "POL") */
    QString continent;
    int mapcolor7 = 1;   /* pre-assigned 7-color map coloring */
    double labelX = 0.0; /* suggested label longitude */
    double labelY = 0.0; /* suggested label latitude */

    /* Geometry: outer ring(s) + holes. For MultiPolygon, multiple outer rings. */
    QVector<QVector<QPointF>> rings; /* each ring: QVector of (lon, lat) points */
    bool isMultiPolygon = false;     /* true if geometry is MultiPolygon */

    /* Cached data (computed on load) */
    QRectF bbox;          /* bounding box in geo coords */
    QPainterPath geoPath; /* cached QPainterPath in geo coords (lon=x, lat=y) */
};

/* ─── LOD scale identifiers ───────────────────────────────────── */

enum class NaturalEarthScale {
    NE_110m, /* ~110m resolution, 177 countries, 10K vertices — world/continent zoom */
    NE_50m,  /* ~50m resolution, 242 countries, 100K vertices — regional zoom */
    NE_10m   /* ~10m resolution, 258 countries, 550K vertices — country zoom (future) */
};

/* ─── Main index class ────────────────────────────────────────── */

class NaturalEarthIndex
{
public:
    NaturalEarthIndex();
    ~NaturalEarthIndex();

    /* Load a stripped GeoJSON file at the given scale.
     * Returns feature count or -1 on error.
     * Can be called multiple times for different scales. */
    int load(const QString &geojsonPath, NaturalEarthScale scale);

    /* Check if a given scale is loaded */
    bool hasScale(NaturalEarthScale scale) const;

    /* Auto-select the best LOD for a given zoom level:
     * zoom < 5  → 110m
     * zoom < 8  → 50m
     * zoom >= 8 → 10m (falls back to 50m or 110m if not loaded) */
    NaturalEarthScale bestScale(double zoom) const;

    /* Get all countries at a given scale */
    const QVector<NaturalEarthCountry> &countries(NaturalEarthScale scale) const;

    /* ── Lookup by ISO code or name ───────────────────────────── */

    /* Find a country by ISO A2, ISO A3, or name (case-insensitive).
     * Returns nullptr if not found. Uses the specified scale. */
    const NaturalEarthCountry *findCountry(const QString &query,
                                            NaturalEarthScale scale) const;

    /* Convenience: find using best scale for given zoom */
    const NaturalEarthCountry *findCountry(const QString &query, double zoom) const;

    /* ── Geometry access ──────────────────────────────────────── */

    /* Get a QPainterPath in SCREEN coordinates for a country.
     * The path is projected from geo coords using TileMath::geo_to_pixel().
     * NOT cached (depends on viewport). */
    QPainterPath screenPath(const NaturalEarthCountry &country,
                            const MapViewport &vp) const;

    /* Get all country screen paths at the best LOD for current zoom.
     * Returns pairs of (country index, screen path). */
    QVector<QPair<int, QPainterPath>> allScreenPaths(const MapViewport &vp) const;

    /* ── Bounding box helpers ─────────────────────────────────── */

    /* Check if a country's bbox intersects the current viewport */
    bool isVisible(const NaturalEarthCountry &country,
                   const MapViewport &vp) const;

    /* Compute viewport-space bbox for a country */
    QRectF screenBBox(const NaturalEarthCountry &country,
                      const MapViewport &vp) const;

private:
    /* Per-scale storage */
    QVector<NaturalEarthCountry> m_countries110m;
    QVector<NaturalEarthCountry> m_countries50m;
    QVector<NaturalEarthCountry> m_countries10m;

    /* Lookup indices (built during load) */
    QHash<QString, int> m_isoA2Index110m;
    QHash<QString, int> m_isoA2Index50m;
    QHash<QString, int> m_isoA2Index10m;
    QHash<QString, int> m_isoA3Index110m;
    QHash<QString, int> m_isoA3Index50m;
    QHash<QString, int> m_isoA3Index10m;
    QHash<QString, int> m_nameIndex110m; /* lowercase name → index */
    QHash<QString, int> m_nameIndex50m;
    QHash<QString, int> m_nameIndex10m;

    /* Scale-specific access helpers */
    const QVector<NaturalEarthCountry> &countriesForScale(NaturalEarthScale s) const;
    const QHash<QString, int> &isoA2IndexForScale(NaturalEarthScale s) const;
    const QHash<QString, int> &isoA3IndexForScale(NaturalEarthScale s) const;
    const QHash<QString, int> &nameIndexForScale(NaturalEarthScale s) const;

    /* Parse a single GeoJSON feature into NaturalEarthCountry */
    static NaturalEarthCountry parseFeature(const QJsonObject &feature);

    /* Build lookup indices for a given scale */
    void buildIndices(NaturalEarthScale scale);

    /* Thread safety for load operations */
    mutable QMutex m_mutex;
};

#endif /* NATURAL_EARTH_H */
