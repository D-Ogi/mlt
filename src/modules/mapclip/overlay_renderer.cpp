/*
 * overlay_renderer.cpp -- Route, marker, and label overlays on map
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "overlay_renderer.h"

#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QStringList>
#include <QSvgRenderer>
#include <QXmlStreamReader>
#include <QtMath>
#include <cmath>

extern "C" {
#include <framework/mlt_log.h>
}

OverlayRenderer::OverlayRenderer() {}

OverlayRenderer::~OverlayRenderer()
{
    delete m_svgRenderer;
}

void OverlayRenderer::setSvgMarkerIcon(const QString &path)
{
    if (path == m_svgPath)
        return;
    m_svgPath = path;
    delete m_svgRenderer;
    m_svgRenderer = nullptr;
    if (!path.isEmpty()) {
        m_svgRenderer = new QSvgRenderer(path);
        if (!m_svgRenderer->isValid()) {
            mlt_log_warning(nullptr,
                            "[mapclip] Invalid SVG marker icon: %s\n",
                            path.toUtf8().constData());
            delete m_svgRenderer;
            m_svgRenderer = nullptr;
        }
    }
}

int OverlayRenderer::loadGpx(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        mlt_log_warning(nullptr,
                        "[mapclip] Cannot open GPX file: %s\n",
                        path.toUtf8().constData());
        return -1;
    }

    QVector<GeoPoint> points;
    QVector<GeoPoint> waypoints;
    QXmlStreamReader xml(&file);

    bool inTrkpt = false;
    bool inWpt = false;
    GeoPoint current;

    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            if (xml.name() == QStringLiteral("trkpt") || xml.name() == QStringLiteral("rtept")) {
                inTrkpt = true;
                current = GeoPoint();
                current.lat = xml.attributes().value(QStringLiteral("lat")).toDouble();
                current.lon = xml.attributes().value(QStringLiteral("lon")).toDouble();
                current.ele = std::nan("");
            } else if (xml.name() == QStringLiteral("wpt")) {
                inWpt = true;
                current = GeoPoint();
                current.lat = xml.attributes().value(QStringLiteral("lat")).toDouble();
                current.lon = xml.attributes().value(QStringLiteral("lon")).toDouble();
                current.ele = std::nan("");
            } else if ((inTrkpt || inWpt) && xml.name() == QStringLiteral("ele")) {
                current.ele = xml.readElementText().toDouble();
            } else if ((inTrkpt || inWpt) && xml.name() == QStringLiteral("name")) {
                current.name = xml.readElementText();
            }
        } else if (xml.isEndElement()) {
            if (xml.name() == QStringLiteral("trkpt") || xml.name() == QStringLiteral("rtept")) {
                inTrkpt = false;
                points.append(current);
            } else if (xml.name() == QStringLiteral("wpt")) {
                inWpt = false;
                waypoints.append(current);
            }
        }
    }

    file.close();

    if (xml.hasError()) {
        mlt_log_warning(nullptr,
                        "[mapclip] GPX parse error: %s\n",
                        xml.errorString().toUtf8().constData());
    }

    m_route = points;
    m_markers = waypoints;
    recomputeRouteDist();

    mlt_log_info(nullptr,
                 "[mapclip] Loaded GPX: %d track points, %d waypoints\n",
                 points.size(),
                 waypoints.size());

    return points.size() + waypoints.size();
}

/* ---- GeoJSON helpers (file-local) ---- */

namespace {

GeoPoint parseCoordinate(const QJsonArray &coord)
{
    GeoPoint pt;
    pt.lon = coord.size() > 0 ? coord[0].toDouble() : 0.0;
    pt.lat = coord.size() > 1 ? coord[1].toDouble() : 0.0;
    pt.ele = coord.size() > 2 ? coord[2].toDouble() : std::nan("");
    return pt;
}

QVector<GeoPoint> parseCoordArray(const QJsonArray &coords)
{
    QVector<GeoPoint> points;
    points.reserve(coords.size());
    for (const auto &c : coords)
        points.append(parseCoordinate(c.toArray()));
    return points;
}

GeoJsonLineStyle parseLineStyle(const QJsonObject &props)
{
    GeoJsonLineStyle s;
    if (props.contains(QStringLiteral("stroke")))
        s.strokeColor = QColor(props.value(QStringLiteral("stroke")).toString());
    if (props.contains(QStringLiteral("stroke-width")))
        s.strokeWidth = props.value(QStringLiteral("stroke-width")).toDouble(2.0);
    if (props.contains(QStringLiteral("stroke-opacity")))
        s.strokeOpacity = props.value(QStringLiteral("stroke-opacity")).toDouble(1.0);
    return s;
}

GeoJsonPolygonStyle parsePolygonStyle(const QJsonObject &props)
{
    GeoJsonPolygonStyle s;
    if (props.contains(QStringLiteral("stroke")))
        s.strokeColor = QColor(props.value(QStringLiteral("stroke")).toString());
    if (props.contains(QStringLiteral("stroke-width")))
        s.strokeWidth = props.value(QStringLiteral("stroke-width")).toDouble(1.5);
    if (props.contains(QStringLiteral("stroke-opacity")))
        s.strokeOpacity = props.value(QStringLiteral("stroke-opacity")).toDouble(1.0);
    if (props.contains(QStringLiteral("fill")))
        s.fillColor = QColor(props.value(QStringLiteral("fill")).toString());
    if (props.contains(QStringLiteral("fill-opacity")))
        s.fillOpacity = props.value(QStringLiteral("fill-opacity")).toDouble(0.3);
    return s;
}

QString parseName(const QJsonObject &props)
{
    if (props.contains(QStringLiteral("title")))
        return props.value(QStringLiteral("title")).toString();
    if (props.contains(QStringLiteral("name")))
        return props.value(QStringLiteral("name")).toString();
    return {};
}

QColor parseMarkerColor(const QJsonObject &props)
{
    if (props.contains(QStringLiteral("marker-color")))
        return QColor(props.value(QStringLiteral("marker-color")).toString());
    return {};
}

} /* anonymous namespace */

int OverlayRenderer::loadGeoJson(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        mlt_log_warning(nullptr,
                        "[mapclip] Cannot open GeoJSON file: %s\n",
                        path.toUtf8().constData());
        return -1;
    }

    QByteArray data = file.readAll();
    file.close();

    QJsonParseError parseErr;
    QJsonDocument doc = QJsonDocument::fromJson(data, &parseErr);
    if (doc.isNull()) {
        mlt_log_warning(nullptr,
                        "[mapclip] GeoJSON parse error at offset %d: %s\n",
                        static_cast<int>(parseErr.offset),
                        parseErr.errorString().toUtf8().constData());
        return -1;
    }

    if (!doc.isObject()) {
        mlt_log_warning(nullptr, "[mapclip] GeoJSON root is not an object\n");
        return -1;
    }

    QVector<GeoPoint> points;
    QVector<GeoJsonLine> lines;
    QVector<GeoJsonPolygon> polygons;
    int featureCount = 0;

    /* Recursive lambda to process a single geometry with its properties */
    std::function<void(const QJsonObject &geo, const QJsonObject &props)> processGeometry;
    processGeometry = [&](const QJsonObject &geo, const QJsonObject &props) {
        QString type = geo.value(QStringLiteral("type")).toString();
        QJsonArray coords = geo.value(QStringLiteral("coordinates")).toArray();
        QString name = parseName(props);

        if (type == QStringLiteral("Point")) {
            GeoPoint pt = parseCoordinate(coords);
            pt.name = name;
            QColor mc = parseMarkerColor(props);
            if (mc.isValid())
                pt.name = name; /* marker-color stored on marker style, name is enough here */
            points.append(pt);
            featureCount++;

        } else if (type == QStringLiteral("MultiPoint")) {
            for (const auto &c : coords) {
                GeoPoint pt = parseCoordinate(c.toArray());
                pt.name = name;
                points.append(pt);
            }
            featureCount++;

        } else if (type == QStringLiteral("LineString")) {
            GeoJsonLine line;
            line.points = parseCoordArray(coords);
            line.style = parseLineStyle(props);
            line.name = name;
            lines.append(line);
            featureCount++;

        } else if (type == QStringLiteral("MultiLineString")) {
            GeoJsonLineStyle ls = parseLineStyle(props);
            for (const auto &lineCoords : coords) {
                GeoJsonLine line;
                line.points = parseCoordArray(lineCoords.toArray());
                line.style = ls;
                line.name = name;
                lines.append(line);
            }
            featureCount++;

        } else if (type == QStringLiteral("Polygon")) {
            GeoJsonPolygon poly;
            poly.style = parsePolygonStyle(props);
            poly.name = name;
            for (const auto &ring : coords)
                poly.rings.append(parseCoordArray(ring.toArray()));
            polygons.append(poly);
            featureCount++;

        } else if (type == QStringLiteral("MultiPolygon")) {
            GeoJsonPolygonStyle ps = parsePolygonStyle(props);
            for (const auto &polyCoords : coords) {
                GeoJsonPolygon poly;
                poly.style = ps;
                poly.name = name;
                for (const auto &ring : polyCoords.toArray())
                    poly.rings.append(parseCoordArray(ring.toArray()));
                polygons.append(poly);
            }
            featureCount++;

        } else if (type == QStringLiteral("GeometryCollection")) {
            QJsonArray geometries = geo.value(QStringLiteral("geometries")).toArray();
            for (const auto &g : geometries)
                processGeometry(g.toObject(), props);

        } else {
            mlt_log_warning(nullptr,
                            "[mapclip] Unknown GeoJSON geometry type: %s\n",
                            type.toUtf8().constData());
        }
    };

    /* Process a single Feature */
    auto processFeature = [&](const QJsonObject &feature) {
        QJsonObject geo = feature.value(QStringLiteral("geometry")).toObject();
        QJsonObject props = feature.value(QStringLiteral("properties")).toObject();
        processGeometry(geo, props);
    };

    /* Top-level dispatch */
    QJsonObject root = doc.object();
    QString rootType = root.value(QStringLiteral("type")).toString();

    if (rootType == QStringLiteral("FeatureCollection")) {
        QJsonArray features = root.value(QStringLiteral("features")).toArray();
        for (const auto &f : features)
            processFeature(f.toObject());
    } else if (rootType == QStringLiteral("Feature")) {
        processFeature(root);
    } else {
        /* Bare geometry (no Feature wrapper) */
        processGeometry(root, QJsonObject());
    }

    /* Store results — points go to m_markers, first LineString also populates m_route */
    m_markers.append(points);

    if (!lines.isEmpty() && m_route.isEmpty()) {
        /* Use the first line as the primary route for camera follow */
        m_route = lines.first().points;
        recomputeRouteDist();
    }

    m_geoJsonLines.append(lines);
    m_geoJsonPolygons.append(polygons);

    mlt_log_info(nullptr,
                 "[mapclip] Loaded GeoJSON: %d features (%d points, %d lines, %d polygons)\n",
                 featureCount,
                 points.size(),
                 lines.size(),
                 polygons.size());

    return featureCount;
}

void OverlayRenderer::clear()
{
    m_route.clear();
    m_markers.clear();
    m_routeCumDist.clear();
    m_geoJsonLines.clear();
    m_geoJsonPolygons.clear();
    clearAdditionalOverlays();
}

void OverlayRenderer::clearAdditionalOverlays()
{
    m_additionalLines.clear();
    m_additionalPolygons.clear();
    m_additionalMarkers.clear();
    m_lastOverlayFiles.clear();
}

int OverlayRenderer::loadOverlayFiles(const QString &paths)
{
    if (paths == m_lastOverlayFiles)
        return 0;

    m_additionalLines.clear();
    m_additionalPolygons.clear();
    m_additionalMarkers.clear();
    m_lastOverlayFiles = paths;

    if (paths.isEmpty())
        return 0;

    int totalFeatures = 0;
    const QStringList fileList = paths.split(QLatin1Char(';'), Qt::SkipEmptyParts);

    for (const QString &filePath : fileList) {
        QString trimmed = filePath.trimmed();
        if (trimmed.isEmpty())
            continue;

        /* Save current primary state */
        auto savedRoute = m_route;
        auto savedMarkers = m_markers;
        auto savedCumDist = m_routeCumDist;
        auto savedLines = m_geoJsonLines;
        auto savedPolygons = m_geoJsonPolygons;

        /* Clear for fresh parse */
        m_route.clear();
        m_markers.clear();
        m_routeCumDist.clear();
        m_geoJsonLines.clear();
        m_geoJsonPolygons.clear();

        int count = 0;
        if (trimmed.endsWith(QStringLiteral(".gpx"), Qt::CaseInsensitive)) {
            count = loadGpx(trimmed);
        } else if (trimmed.endsWith(QStringLiteral(".geojson"), Qt::CaseInsensitive)
                   || trimmed.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) {
            count = loadGeoJson(trimmed);
        } else {
            mlt_log_warning(nullptr,
                            "[mapclip] Unknown overlay format: %s\n",
                            trimmed.toUtf8().constData());
        }

        if (count > 0) {
            /* Merge parsed route into additional lines */
            if (!m_route.isEmpty()) {
                GeoJsonLine line;
                line.points = m_route;
                line.name = QFileInfo(trimmed).baseName();
                m_additionalLines.append(line);
            }
            m_additionalMarkers.append(m_markers);
            m_additionalLines.append(m_geoJsonLines);
            m_additionalPolygons.append(m_geoJsonPolygons);
            totalFeatures += count;
        }

        /* Restore primary state */
        m_route = savedRoute;
        m_markers = savedMarkers;
        m_routeCumDist = savedCumDist;
        m_geoJsonLines = savedLines;
        m_geoJsonPolygons = savedPolygons;
    }

    mlt_log_info(nullptr,
                 "[mapclip] Loaded %d additional overlay files (%d features)\n",
                 fileList.size(),
                 totalFeatures);
    return totalFeatures;
}

void OverlayRenderer::setRoute(const QVector<GeoPoint> &points)
{
    m_route = points;
    recomputeRouteDist();
}

void OverlayRenderer::setMarkers(const QVector<GeoPoint> &markers)
{
    m_markers = markers;
}

void OverlayRenderer::recomputeRouteDist()
{
    m_routeCumDist.clear();
    if (m_route.size() < 2)
        return;

    m_routeCumDist.resize(m_route.size());
    m_routeCumDist[0] = 0.0;

    for (int i = 1; i < m_route.size(); i++) {
        double lat1 = qDegreesToRadians(m_route[i - 1].lat);
        double lat2 = qDegreesToRadians(m_route[i].lat);
        double dLat = lat2 - lat1;
        double dLon = qDegreesToRadians(m_route[i].lon - m_route[i - 1].lon);

        /* Haversine formula */
        double a = std::sin(dLat / 2) * std::sin(dLat / 2)
                   + std::cos(lat1) * std::cos(lat2) * std::sin(dLon / 2) * std::sin(dLon / 2);
        double c = 2 * std::atan2(std::sqrt(a), std::sqrt(1 - a));
        double d = 6371000.0 * c; /* Earth radius in meters */

        m_routeCumDist[i] = m_routeCumDist[i - 1] + d;
    }
}

double OverlayRenderer::routeDistanceMeters() const
{
    if (m_routeCumDist.isEmpty())
        return 0.0;
    return m_routeCumDist.last();
}

QPair<int, double> OverlayRenderer::progressToIndex(double progress) const
{
    if (m_routeCumDist.isEmpty() || m_route.size() < 2)
        return {0, 0.0};

    double totalDist = m_routeCumDist.last();
    if (totalDist <= 0)
        return {m_route.size() - 1, 0.0};

    double targetDist = progress * totalDist;

    for (int i = 1; i < m_routeCumDist.size(); i++) {
        if (m_routeCumDist[i] >= targetDist) {
            double segDist = m_routeCumDist[i] - m_routeCumDist[i - 1];
            double frac = (segDist > 0) ? (targetDist - m_routeCumDist[i - 1]) / segDist : 0.0;
            return {i - 1, frac};
        }
    }

    return {m_route.size() - 2, 1.0};
}

QPair<double, double> OverlayRenderer::positionAtProgress(double progress) const
{
    if (m_route.isEmpty())
        return {0.0, 0.0};
    if (m_route.size() == 1 || progress <= 0.0)
        return {m_route.first().lon, m_route.first().lat};
    if (progress >= 1.0)
        return {m_route.last().lon, m_route.last().lat};

    auto [idx, frac] = progressToIndex(progress);
    if (idx >= m_route.size() - 1)
        return {m_route.last().lon, m_route.last().lat};

    double lon = m_route[idx].lon + (m_route[idx + 1].lon - m_route[idx].lon) * frac;
    double lat = m_route[idx].lat + (m_route[idx + 1].lat - m_route[idx].lat) * frac;
    return {lon, lat};
}

double OverlayRenderer::headingAtProgress(double progress) const
{
    if (m_route.size() < 2)
        return 0.0;

    /* Sample two points slightly apart to compute tangent direction */
    const double delta = 0.002;
    double p0 = qMax(0.0, progress - delta);
    double p1 = qMin(1.0, progress + delta);
    if (p0 == p1)
        return 0.0;

    auto [lon0, lat0] = positionAtProgress(p0);
    auto [lon1, lat1] = positionAtProgress(p1);

    /* Forward azimuth (initial bearing) using Haversine formula */
    double dLon = qDegreesToRadians(lon1 - lon0);
    double lat0r = qDegreesToRadians(lat0);
    double lat1r = qDegreesToRadians(lat1);

    double y = std::sin(dLon) * std::cos(lat1r);
    double x = std::cos(lat0r) * std::sin(lat1r)
               - std::sin(lat0r) * std::cos(lat1r) * std::cos(dLon);

    double bearing = qRadiansToDegrees(std::atan2(y, x));
    bearing = std::fmod(bearing + 360.0, 360.0);
    return bearing;
}

OverlayRenderer::GeoBounds OverlayRenderer::boundsAroundProgress(double progress,
                                                                  double lookaheadMeters) const
{
    GeoBounds bounds = {180.0, 90.0, -180.0, -90.0};
    if (m_route.isEmpty() || m_routeCumDist.isEmpty())
        return bounds;

    double totalDist = m_routeCumDist.last();
    if (totalDist <= 0.0) {
        /* Degenerate route: all points at same location */
        auto [lon, lat] = positionAtProgress(progress);
        return {lon - 0.001, lat - 0.001, lon + 0.001, lat + 0.001};
    }

    double centerDist = progress * totalDist;
    double minDist = qMax(0.0, centerDist - lookaheadMeters);
    double maxDist = qMin(totalDist, centerDist + lookaheadMeters);

    for (int i = 0; i < m_route.size(); i++) {
        double d = m_routeCumDist[i];
        if (d >= minDist && d <= maxDist) {
            bounds.minLon = qMin(bounds.minLon, m_route[i].lon);
            bounds.minLat = qMin(bounds.minLat, m_route[i].lat);
            bounds.maxLon = qMax(bounds.maxLon, m_route[i].lon);
            bounds.maxLat = qMax(bounds.maxLat, m_route[i].lat);
        }
    }

    /* Always include the exact center point */
    auto [clon, clat] = positionAtProgress(progress);
    bounds.minLon = qMin(bounds.minLon, clon);
    bounds.minLat = qMin(bounds.minLat, clat);
    bounds.maxLon = qMax(bounds.maxLon, clon);
    bounds.maxLat = qMax(bounds.maxLat, clat);

    /* In overview mode (lookahead covers entire route), include additional overlays */
    if (lookaheadMeters >= totalDist) {
        auto expandBounds = [&](const QVector<GeoPoint> &pts) {
            for (const auto &pt : pts) {
                bounds.minLon = qMin(bounds.minLon, pt.lon);
                bounds.minLat = qMin(bounds.minLat, pt.lat);
                bounds.maxLon = qMax(bounds.maxLon, pt.lon);
                bounds.maxLat = qMax(bounds.maxLat, pt.lat);
            }
        };
        for (const auto &line : m_additionalLines)
            expandBounds(line.points);
        for (const auto &poly : m_additionalPolygons) {
            for (const auto &ring : poly.rings)
                expandBounds(ring);
        }
        expandBounds(m_additionalMarkers);
    }

    /* Ensure minimum bounds (avoid infinite zoom) */
    if (bounds.maxLon - bounds.minLon < 0.001) {
        bounds.minLon -= 0.0005;
        bounds.maxLon += 0.0005;
    }
    if (bounds.maxLat - bounds.minLat < 0.001) {
        bounds.minLat -= 0.0005;
        bounds.maxLat += 0.0005;
    }

    return bounds;
}

void OverlayRenderer::drawRoute(QImage &image, const MapViewport &vp, const RouteStyle &style)
{
    if (m_route.size() < 2)
        return;

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    /* Glow width: auto = route width + 4, or explicit override */
    double actualGlowWidth = (style.glowWidth > 0.0) ? style.glowWidth : (style.width + 4.0);

    /* Find the split point for route progress */
    auto [splitIdx, splitFrac] = progressToIndex(style.progress);

    /* Compute the interpolated split point */
    QPointF splitPixel;
    if (splitIdx < m_route.size() - 1) {
        QPointF p1 = TileMath::geo_to_pixel(m_route[splitIdx].lon, m_route[splitIdx].lat, vp);
        QPointF p2
            = TileMath::geo_to_pixel(m_route[splitIdx + 1].lon, m_route[splitIdx + 1].lat, vp);
        splitPixel = p1 + (p2 - p1) * splitFrac;
    }

    /* Build the full route path once — reused for glow and color layers */
    QPainterPath fullPath;
    QPointF firstPt = TileMath::geo_to_pixel(m_route[0].lon, m_route[0].lat, vp);
    fullPath.moveTo(firstPt);
    for (int i = 1; i < m_route.size(); i++) {
        QPointF p = TileMath::geo_to_pixel(m_route[i].lon, m_route[i].lat, vp);
        fullPath.lineTo(p);
    }

    /* Build past path (up to split point) */
    QPainterPath pastPath;
    if (style.progress > 0.0) {
        pastPath.moveTo(firstPt);
        int endIdx = qMin(splitIdx + 1, m_route.size() - 1);
        for (int i = 1; i <= endIdx; i++) {
            QPointF p = TileMath::geo_to_pixel(m_route[i].lon, m_route[i].lat, vp);
            pastPath.lineTo(p);
        }
        if (splitIdx < m_route.size() - 1)
            pastPath.lineTo(splitPixel);
    }

    /* Build future path (from split point to end) */
    QPainterPath futurePath;
    if (style.progress < 1.0 && splitIdx < m_route.size() - 1) {
        futurePath.moveTo(splitPixel);
        for (int i = splitIdx + 1; i < m_route.size(); i++) {
            QPointF p = TileMath::geo_to_pixel(m_route[i].lon, m_route[i].lat, vp);
            futurePath.lineTo(p);
        }
    }

    /* --- Layer 1: Glow/outline on full route (white halo for visibility) --- */
    {
        QPen glowPen(style.glowColor, actualGlowWidth, Qt::SolidLine);
        glowPen.setCapStyle(Qt::RoundCap);
        glowPen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(glowPen);
        painter.drawPath(fullPath);
    }

    /* --- Layer 2: Future portion (faded dashed) --- */
    if (!futurePath.isEmpty()) {
        QPen futurePen(style.futureColor, style.width, Qt::DashLine);
        futurePen.setCapStyle(Qt::RoundCap);
        futurePen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(futurePen);
        painter.drawPath(futurePath);
    }

    /* --- Layer 3: Past portion (solid color) --- */
    if (!pastPath.isEmpty()) {
        QPen pastPen(style.color, style.width, Qt::SolidLine);
        pastPen.setCapStyle(Qt::RoundCap);
        pastPen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(pastPen);
        painter.drawPath(pastPath);
    }

    /* --- Layer 4: "Now dot" at progress point with pulse animation --- */
    if (style.showNowDot && style.progress > 0.0 && style.progress < 1.0) {
        painter.setPen(Qt::NoPen);

        /* Compute pulsing radius: base +-30% via sine wave */
        double pulseScale = 1.0 + 0.3 * std::sin(style.nowDotPulsePhase * 2.0 * M_PI);
        double pulsedRadius = style.nowDotRadius * pulseScale;

        /* Outer pulse ring (faded, larger) */
        double ringRadius = pulsedRadius + 4.0;
        QColor ringColor = style.color;
        ringColor.setAlpha(60);
        painter.setBrush(ringColor);
        painter.drawEllipse(splitPixel, ringRadius, ringRadius);

        /* White outline */
        painter.setBrush(Qt::white);
        painter.drawEllipse(splitPixel, pulsedRadius + 2, pulsedRadius + 2);

        /* Colored fill */
        painter.setBrush(style.color);
        painter.drawEllipse(splitPixel, pulsedRadius, pulsedRadius);
    }

    painter.end();
}

void OverlayRenderer::drawMarkers(QImage &image, const MapViewport &vp, const MarkerStyle &style)
{
    if (m_markers.isEmpty() && m_additionalMarkers.isEmpty())
        return;

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QFont labelFont;
    labelFont.setPixelSize(qRound(style.fontSize));
    painter.setFont(labelFont);

    /* Combine primary + additional markers */
    QVector<const GeoPoint *> allMarkers;
    allMarkers.reserve(m_markers.size() + m_additionalMarkers.size());
    for (const auto &m : m_markers)
        allMarkers.append(&m);
    for (const auto &m : m_additionalMarkers)
        allMarkers.append(&m);

    for (const auto *markerPtr : allMarkers) {
        const auto &marker = *markerPtr;
        QPointF pos = TileMath::geo_to_pixel(marker.lon, marker.lat, vp);

        /* Skip markers outside the visible area (with margin) */
        if (pos.x() < -50 || pos.x() > image.width() + 50 || pos.y() < -50
            || pos.y() > image.height() + 50)
            continue;

        /* Draw marker: SVG icon if available, otherwise default circle pin */
        if (m_svgRenderer && m_svgRenderer->isValid()) {
            double sz = style.iconSize;
            QRectF iconRect(pos.x() - sz / 2, pos.y() - sz / 2, sz, sz);
            m_svgRenderer->render(&painter, iconRect);
        } else {
            /* Default circle pin */
            painter.setPen(QPen(style.pinColor.darker(120), 2));
            painter.setBrush(style.pinColor);
            painter.drawEllipse(pos, 8, 8);

            /* Inner dot */
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::white);
            painter.drawEllipse(pos, 3, 3);
        }

        /* Draw label */
        if (style.showLabels && !marker.name.isEmpty()) {
            QString label = marker.name;
            if (!std::isnan(marker.ele))
                label += QStringLiteral("\n%1 m").arg(qRound(marker.ele));

            QRectF textRect = painter.fontMetrics().boundingRect(
                QRect(0, 0, 200, 100), Qt::AlignLeft | Qt::TextWordWrap, label);
            textRect.moveTopLeft(pos + QPointF(12, -textRect.height() / 2));

            /* Text background */
            QRectF bgRect = textRect.adjusted(-3, -2, 3, 2);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 140));
            painter.drawRoundedRect(bgRect, 3, 3);

            /* Text */
            painter.setPen(style.textColor);
            painter.drawText(textRect, Qt::AlignLeft | Qt::TextWordWrap, label);
        }
    }

    painter.end();
}

void OverlayRenderer::drawGeoJson(QImage &image, const MapViewport &vp)
{
    if (!hasGeoJsonFeatures())
        return;

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    /* Collect all polygons and lines (primary + additional overlays) */
    QVector<const GeoJsonPolygon *> allPolygons;
    for (const auto &p : m_geoJsonPolygons)
        allPolygons.append(&p);
    for (const auto &p : m_additionalPolygons)
        allPolygons.append(&p);

    QVector<const GeoJsonLine *> allLines;
    for (const auto &l : m_geoJsonLines)
        allLines.append(&l);
    for (const auto &l : m_additionalLines)
        allLines.append(&l);

    /* --- Polygons (draw first, behind lines) --- */
    for (const auto *poly : allPolygons) {
        if (poly->rings.isEmpty())
            continue;

        /* Build path from outer ring + holes */
        QPainterPath polyPath;
        for (int r = 0; r < poly->rings.size(); r++) {
            const auto &ring = poly->rings[r];
            if (ring.isEmpty())
                continue;
            QPointF first = TileMath::geo_to_pixel(ring[0].lon, ring[0].lat, vp);
            polyPath.moveTo(first);
            for (int i = 1; i < ring.size(); i++) {
                QPointF p = TileMath::geo_to_pixel(ring[i].lon, ring[i].lat, vp);
                polyPath.lineTo(p);
            }
            polyPath.closeSubpath();
        }

        /* Fill */
        QColor fill = poly->style.fillColor;
        fill.setAlphaF(poly->style.fillOpacity);
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        painter.drawPath(polyPath);

        /* Stroke */
        QColor stroke = poly->style.strokeColor;
        stroke.setAlphaF(poly->style.strokeOpacity);
        QPen strokePen(stroke, poly->style.strokeWidth, Qt::SolidLine);
        strokePen.setCapStyle(Qt::RoundCap);
        strokePen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(strokePen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(polyPath);
    }

    /* --- Lines --- */
    for (const auto *line : allLines) {
        if (line->points.size() < 2)
            continue;

        QPainterPath linePath;
        QPointF first = TileMath::geo_to_pixel(line->points[0].lon, line->points[0].lat, vp);
        linePath.moveTo(first);
        for (int i = 1; i < line->points.size(); i++) {
            QPointF p = TileMath::geo_to_pixel(line->points[i].lon, line->points[i].lat, vp);
            linePath.lineTo(p);
        }

        QColor stroke = line->style.strokeColor;
        stroke.setAlphaF(line->style.strokeOpacity);
        QPen pen(stroke, line->style.strokeWidth, Qt::SolidLine);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(linePath);
    }

    painter.end();
}
