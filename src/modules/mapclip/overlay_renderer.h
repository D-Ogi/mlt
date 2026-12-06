/*
 * overlay_renderer.h -- Route, marker, and label overlays on map
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef OVERLAY_RENDERER_H
#define OVERLAY_RENDERER_H

#include "tile_math.h"

#include <QColor>
#include <QImage>
#include <QPainterPath>
#include <QString>
#include <QVector>

class QSvgRenderer;

struct GeoPoint {
    double lon;
    double lat;
    double ele;       /* elevation in meters, NaN if unknown */
    QString name;     /* waypoint name (empty for track points) */
};

struct RouteStyle {
    QColor color        = QColor(0, 120, 255);
    QColor futureColor  = QColor(180, 180, 180, 120);
    double width        = 3.0;
    double progress     = 1.0; /* 0.0-1.0 reveal animation */
    bool showNowDot     = true;
    double nowDotRadius = 6.0;

    /* Glow/outline behind route for visibility on busy maps */
    QColor glowColor    = QColor(255, 255, 255, 200);
    double glowWidth    = 0.0; /* 0 = auto (route width + 4). Set explicitly to override. */

    /* Now-dot pulse animation: 0.0-1.0 phase in the pulse cycle */
    double nowDotPulsePhase = 0.0;
};

struct MarkerStyle {
    QColor pinColor   = QColor(220, 50, 50);
    QColor textColor  = QColor(255, 255, 255);
    double fontSize   = 12.0;
    bool showLabels   = true;
    QString svgIconPath;    /* Path to custom SVG icon (empty = use default circle pin) */
    double iconSize = 24.0; /* Size of SVG icon in pixels */
};

struct GeoJsonLineStyle {
    QColor strokeColor = QColor(0, 120, 255);
    double strokeWidth = 2.0;
    double strokeOpacity = 1.0;
};

struct GeoJsonLine {
    QVector<GeoPoint> points;
    GeoJsonLineStyle style;
    QString name;
};

struct GeoJsonPolygonStyle {
    QColor fillColor = QColor(0, 120, 255, 80);
    QColor strokeColor = QColor(0, 120, 255);
    double strokeWidth = 1.5;
    double fillOpacity = 0.3;
    double strokeOpacity = 1.0;
};

struct GeoJsonPolygon {
    QVector<QVector<GeoPoint>> rings; /* outer ring + holes */
    GeoJsonPolygonStyle style;
    QString name;
};

class OverlayRenderer
{
public:
    OverlayRenderer();
    ~OverlayRenderer();

    /* Set custom SVG marker icon. Empty path reverts to default circle pin. */
    void setSvgMarkerIcon(const QString &path);

    /* Load route from GPX file. Returns point count or -1 on error. */
    int loadGpx(const QString &path);

    /* Load points from GeoJSON file. Returns feature count or -1 on error. */
    int loadGeoJson(const QString &path);

    /* Clear all loaded data (route, markers, GeoJSON features). */
    void clear();

    /* Set route data directly. */
    void setRoute(const QVector<GeoPoint> &points);

    /* Set marker/waypoint data directly. */
    void setMarkers(const QVector<GeoPoint> &markers);

    /* Draw route overlay onto the image.
     * The viewport is needed to project geo coords to pixel coords. */
    void drawRoute(QImage &image, const MapViewport &vp, const RouteStyle &style);

    /* Draw markers and labels onto the image. */
    void drawMarkers(QImage &image, const MapViewport &vp, const MarkerStyle &style);

    /* Draw GeoJSON lines and polygons onto the image. */
    void drawGeoJson(QImage &image, const MapViewport &vp);

    /* Check if route data is loaded. */
    bool hasRoute() const { return !m_route.isEmpty(); }

    /* Check if marker data is loaded (including additional overlays). */
    bool hasMarkers() const { return !m_markers.isEmpty() || !m_additionalMarkers.isEmpty(); }

    /* Load multiple overlay files. Semicolon-separated paths (GPX or GeoJSON).
     * Clears previous additional overlays. Returns total feature count. */
    int loadOverlayFiles(const QString &paths);

    /* Clear all additional overlays (keep primary route from route_gpx_path). */
    void clearAdditionalOverlays();

    /* Check if GeoJSON lines or polygons are loaded (including additional overlays). */
    bool hasGeoJsonFeatures() const
    {
        return !m_geoJsonLines.isEmpty() || !m_geoJsonPolygons.isEmpty()
               || !m_additionalLines.isEmpty() || !m_additionalPolygons.isEmpty();
    }

    /* Total route distance in meters (approximation via Haversine). */
    double routeDistanceMeters() const;

    /* Get the geographic position at a given route progress (0.0-1.0).
     * Returns {lon, lat}. Used by camera auto-follow. */
    QPair<double, double> positionAtProgress(double progress) const;

    /* Get the travel heading at a given route progress (0.0-1.0).
     * Returns bearing in degrees clockwise from north (0-360).
     * Used by follow mode bearing lock. */
    double headingAtProgress(double progress) const;

    /* Get a bounding box of route points near the given progress.
     * Returns {minLon, minLat, maxLon, maxLat} for a window of
     * +/- lookahead meters around the current progress point.
     * Used to compute auto-follow zoom. */
    struct GeoBounds {
        double minLon, minLat, maxLon, maxLat;
    };
    GeoBounds boundsAroundProgress(double progress, double lookaheadMeters) const;

private:
    QVector<GeoPoint> m_route;
    QVector<GeoPoint> m_markers;
    QVector<GeoJsonLine> m_geoJsonLines;
    QVector<GeoJsonPolygon> m_geoJsonPolygons;

    /* Additional overlays beyond the primary route (from overlay_files property). */
    QVector<GeoJsonLine> m_additionalLines;
    QVector<GeoJsonPolygon> m_additionalPolygons;
    QVector<GeoPoint> m_additionalMarkers;
    QString m_lastOverlayFiles; /* track changes to avoid re-parsing */

    /* Cached route distances (cumulative, for progress interpolation). */
    QVector<double> m_routeCumDist;
    void recomputeRouteDist();

    /* Find the index + interpolation factor for a given progress value. */
    QPair<int, double> progressToIndex(double progress) const;

    /* SVG marker icon renderer (cached) */
    QSvgRenderer *m_svgRenderer = nullptr;
    QString m_svgPath;
};

#endif /* OVERLAY_RENDERER_H */
