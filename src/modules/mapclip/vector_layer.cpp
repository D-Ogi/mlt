/*
 * vector_layer.cpp -- Vector overlay engine: admin boundaries, labels, masks
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "vector_layer.h"
#include "natural_earth.h"

#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPen>
#include <QFont>
#include <QFontMetrics>
#include <QtMath>
#include <cmath>

/* ─── Style Presets ───────────────────────────────────────────── */

VectorStyle VectorLayerRenderer::resolvePreset(VectorStylePreset preset)
{
    VectorStyle s;
    switch (preset) {
    case VectorStylePreset::Clean:
        s.fillColor      = QColor(0, 0, 0, 0);       /* no fill */
        s.fillOpacity    = 0.0;
        s.strokeColor    = QColor(120, 120, 120);
        s.strokeWidth    = 0.8;
        s.strokeOpacity  = 0.7;
        s.glowColor      = QColor(255, 255, 255, 0);
        s.glowWidth      = 0.0;
        s.labelsEnabled  = true;
        s.labelColor     = QColor(60, 60, 60);
        s.labelSize      = 9.0;
        s.labelHaloColor = QColor(255, 255, 255, 180);
        s.labelHaloWidth = 1.5;
        s.labelBold      = false;
        s.useMapColors   = false;
        break;

    case VectorStylePreset::CIA:
        s.fillColor      = QColor(200, 200, 200, 60);
        s.fillOpacity    = 0.25;
        s.strokeColor    = QColor(50, 50, 50);
        s.strokeWidth    = 1.8;
        s.strokeOpacity  = 0.9;
        s.glowColor      = QColor(255, 255, 255, 80);
        s.glowWidth      = 1.0;
        s.labelsEnabled  = true;
        s.labelColor     = QColor(30, 30, 30);
        s.labelSize      = 12.0;
        s.labelHaloColor = QColor(255, 255, 255, 220);
        s.labelHaloWidth = 2.0;
        s.labelBold      = true;
        s.useMapColors   = true;   /* use MAPCOLOR7 palette */
        break;

    case VectorStylePreset::Minimal:
        s.fillColor      = QColor(0, 0, 0, 0);
        s.fillOpacity    = 0.0;
        s.strokeColor    = QColor(255, 255, 255);
        s.strokeWidth    = 0.5;
        s.strokeOpacity  = 0.6;
        s.glowColor      = QColor(0, 0, 0, 0);
        s.glowWidth      = 0.0;
        s.labelsEnabled  = true;
        s.labelColor     = QColor(220, 220, 220);
        s.labelSize      = 8.0;
        s.labelHaloColor = QColor(0, 0, 0, 150);
        s.labelHaloWidth = 1.0;
        s.labelBold      = false;
        s.useMapColors   = false;
        break;

    case VectorStylePreset::SatelliteOverlay:
        s.fillColor      = QColor(255, 255, 255, 20);
        s.fillOpacity    = 0.08;
        s.strokeColor    = QColor(255, 255, 255);
        s.strokeWidth    = 1.2;
        s.strokeOpacity  = 0.85;
        s.glowColor      = QColor(0, 0, 0, 100);
        s.glowWidth      = 2.0;
        s.labelsEnabled  = true;
        s.labelColor     = QColor(255, 255, 255);
        s.labelSize      = 10.0;
        s.labelHaloColor = QColor(0, 0, 0, 180);
        s.labelHaloWidth = 2.0;
        s.labelBold      = true;
        s.useMapColors   = false;
        break;
    }
    return s;
}

/* ─── MAPCOLOR7 palette (7 contrasting colors for CIA preset) ── */

QColor VectorLayerRenderer::mapColor7Palette(int colorIndex)
{
    /* Pastel palette that looks good as country fills */
    static const QColor palette[7] = {
        QColor(200, 220, 240),  /* 1: light blue */
        QColor(240, 220, 200),  /* 2: light peach */
        QColor(210, 240, 210),  /* 3: light green */
        QColor(240, 240, 200),  /* 4: light yellow */
        QColor(230, 210, 240),  /* 5: light purple */
        QColor(240, 210, 220),  /* 6: light pink */
        QColor(210, 230, 220),  /* 7: light teal */
    };
    int idx = qBound(0, colorIndex - 1, 6);
    return palette[idx];
}

/* ─── Parse helpers ───────────────────────────────────────────── */

VectorStylePreset parseStylePreset(const char *str)
{
    if (!str || !*str)
        return VectorStylePreset::Clean;
    if (!strcmp(str, "cia"))       return VectorStylePreset::CIA;
    if (!strcmp(str, "minimal"))   return VectorStylePreset::Minimal;
    if (!strcmp(str, "satellite")) return VectorStylePreset::SatelliteOverlay;
    return VectorStylePreset::Clean;
}

FocusMode parseFocusMode(const char *str)
{
    if (!str || !*str)
        return FocusMode::None;
    if (!strcmp(str, "dim"))        return FocusMode::Dim;
    if (!strcmp(str, "grayscale"))  return FocusMode::Grayscale;
    if (!strcmp(str, "highlight"))  return FocusMode::Highlight;
    return FocusMode::None;
}

/* ═══════════════════════════════════════════════════════════════
 * VectorLayerRenderer
 * ═══════════════════════════════════════════════════════════════ */

VectorLayerRenderer::VectorLayerRenderer() {}
VectorLayerRenderer::~VectorLayerRenderer() {}

void VectorLayerRenderer::setIndex(NaturalEarthIndex *index)
{
    m_index = index;
}

/* ─── Full pipeline ───────────────────────────────────────────── */

void VectorLayerRenderer::draw(QImage &image,
                                const MapViewport &vp,
                                const VectorStyle &style,
                                const QString &focusFeatureIso)
{
    if (!m_index)
        return;

    /* 1. Focus mask (renders underneath everything, darkens/desaturates non-selected) */
    if (style.focusMode != FocusMode::None && !focusFeatureIso.isEmpty()) {
        drawFocusMask(image, vp, style, focusFeatureIso);
    }

    /* 2. Polygon fills */
    drawPolygons(image, vp, style);

    /* 3. Border strokes */
    drawLines(image, vp, style);

    /* 4. Labels */
    if (style.labelsEnabled) {
        drawLabels(image, vp, style);
    }
}

/* ─── Polygon renderer ────────────────────────────────────────── */

void VectorLayerRenderer::drawPolygons(QImage &image,
                                        const MapViewport &vp,
                                        const VectorStyle &style)
{
    if (!m_index || style.fillOpacity <= 0.001)
        return;

    NaturalEarthScale scale = m_index->bestScale(vp.zoom);
    const auto &ctrs = m_index->countries(scale);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    double effectiveOpacity = style.fillOpacity;
    /* Animation: fade */
    if (style.animMode == VectorAnimMode::Fade)
        effectiveOpacity *= style.animProgress;

    for (int i = 0; i < ctrs.size(); i++) {
        const auto &c = ctrs[i];
        if (!m_index->isVisible(c, vp))
            continue;

        QPainterPath path = m_index->screenPath(c, vp);
        if (path.isEmpty())
            continue;

        /* Animation: reveal — skip drawing fills beyond reveal progress */
        if (style.animMode == VectorAnimMode::Reveal && style.animProgress < 1.0) {
            /* For reveal, we draw fills at full or not at all per country.
             * Use country index as progress threshold. */
            double threshold = (double)(i + 1) / ctrs.size();
            if (threshold > style.animProgress)
                continue;
        }

        QColor fill = style.useMapColors ? mapColor7Palette(c.mapcolor7) : style.fillColor;
        fill.setAlphaF(effectiveOpacity);

        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        painter.drawPath(path);
    }

    painter.end();
}

/* ─── Line/border renderer ────────────────────────────────────── */

void VectorLayerRenderer::drawLines(QImage &image,
                                     const MapViewport &vp,
                                     const VectorStyle &style)
{
    if (!m_index || style.strokeOpacity <= 0.001 || style.strokeWidth <= 0.01)
        return;

    NaturalEarthScale scale = m_index->bestScale(vp.zoom);
    const auto &ctrs = m_index->countries(scale);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    double effectiveOpacity = style.strokeOpacity;
    if (style.animMode == VectorAnimMode::Fade)
        effectiveOpacity *= style.animProgress;

    for (int i = 0; i < ctrs.size(); i++) {
        const auto &c = ctrs[i];
        if (!m_index->isVisible(c, vp))
            continue;

        QPainterPath path = m_index->screenPath(c, vp);
        if (path.isEmpty())
            continue;

        /* Animation: reveal/drawon — trim the path */
        if ((style.animMode == VectorAnimMode::Reveal
             || style.animMode == VectorAnimMode::DrawOn)
            && style.animProgress < 1.0) {
            path = trimPath(path, style.animProgress);
        }

        /* Glow (halo behind border) */
        if (style.glowWidth > 0.0 && style.glowColor.alpha() > 0) {
            QPen glowPen(style.glowColor, style.strokeWidth + style.glowWidth * 2.0);
            glowPen.setCapStyle(Qt::RoundCap);
            glowPen.setJoinStyle(Qt::RoundJoin);
            painter.setPen(glowPen);
            painter.setBrush(Qt::NoBrush);
            painter.setOpacity(effectiveOpacity * 0.5); /* glow is always softer */
            painter.drawPath(path);
        }

        /* Main stroke */
        QColor stroke = style.strokeColor;
        stroke.setAlphaF(effectiveOpacity);

        QPen pen(stroke, style.strokeWidth);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        pen.setStyle(style.dashStyle);

        painter.setOpacity(1.0);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(path);
    }

    painter.end();
}

/* ─── Label renderer ──────────────────────────────────────────── */

void VectorLayerRenderer::drawLabels(QImage &image,
                                      const MapViewport &vp,
                                      const VectorStyle &style)
{
    if (!m_index || !style.labelsEnabled)
        return;

    NaturalEarthScale scale = m_index->bestScale(vp.zoom);
    const auto &ctrs = m_index->countries(scale);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    QFont font;
    font.setPointSizeF(style.labelSize);
    if (style.labelBold)
        font.setWeight(QFont::Bold);
    painter.setFont(font);

    QFontMetrics fm(font);

    /* Collect label positions and sizes for basic collision detection */
    struct LabelInfo {
        QRectF rect;
        QString text;
        QPointF pos;
    };
    QVector<LabelInfo> placed;
    placed.reserve(ctrs.size());

    double effectiveOpacity = 1.0;
    if (style.animMode == VectorAnimMode::Fade)
        effectiveOpacity = style.animProgress;

    for (int i = 0; i < ctrs.size(); i++) {
        const auto &c = ctrs[i];
        if (c.name.isEmpty())
            continue;

        /* Check if label position is in viewport */
        QPointF labelPt = TileMath::geo_to_pixel(c.labelX, c.labelY, vp);
        QRectF textRect = fm.boundingRect(c.name);
        textRect.moveCenter(labelPt);

        /* Skip if off-screen */
        if (textRect.right() < 0 || textRect.left() > vp.width
            || textRect.bottom() < 0 || textRect.top() > vp.height)
            continue;

        /* Basic collision: skip if overlapping a previously placed label */
        bool collision = false;
        QRectF padded = textRect.adjusted(-4, -2, 4, 2);
        for (const auto &prev : placed) {
            if (padded.intersects(prev.rect)) {
                collision = true;
                break;
            }
        }
        if (collision)
            continue;

        placed.append({padded, c.name, labelPt});

        /* Draw halo (text outline) */
        if (style.labelHaloWidth > 0.0 && style.labelHaloColor.alpha() > 0) {
            QPainterPath textPath;
            textPath.addText(labelPt.x() - textRect.width() / 2.0,
                             labelPt.y() + fm.ascent() / 2.0 - fm.descent() / 2.0,
                             font, c.name);

            QPen haloPen(style.labelHaloColor, style.labelHaloWidth * 2.0);
            haloPen.setJoinStyle(Qt::RoundJoin);
            haloPen.setCapStyle(Qt::RoundCap);

            painter.setOpacity(effectiveOpacity);
            painter.setPen(haloPen);
            painter.setBrush(style.labelHaloColor);
            painter.drawPath(textPath);

            /* Draw text fill on top */
            painter.setPen(Qt::NoPen);
            painter.setBrush(style.labelColor);
            painter.drawPath(textPath);
        } else {
            /* Simple text without halo */
            painter.setOpacity(effectiveOpacity);
            painter.setPen(style.labelColor);
            painter.drawText(textRect, Qt::AlignCenter, c.name);
        }
    }

    painter.end();
}

/* ─── Focus mask engine ───────────────────────────────────────── */

void VectorLayerRenderer::drawFocusMask(QImage &image,
                                         const MapViewport &vp,
                                         const VectorStyle &style,
                                         const QString &featureIso)
{
    if (!m_index || style.focusMode == FocusMode::None)
        return;

    const NaturalEarthCountry *feature = m_index->findCountry(featureIso, vp.zoom);
    if (!feature)
        return;

    QPainterPath featurePath = m_index->screenPath(*feature, vp);
    if (featurePath.isEmpty())
        return;

    switch (style.focusMode) {
    case FocusMode::Dim: {
        /* Darken everything outside the selected country */
        QImage overlay(image.size(), QImage::Format_ARGB32_Premultiplied);
        overlay.fill(Qt::transparent);

        QPainter p(&overlay);
        p.setRenderHint(QPainter::Antialiasing, true);

        /* Fill entire image with dim color */
        QColor dimColor(0, 0, 0, (int)(255 * style.focusOpacity));
        p.fillRect(overlay.rect(), dimColor);

        /* Cut out the selected country (make it transparent) */
        p.setCompositionMode(QPainter::CompositionMode_Clear);
        p.fillPath(featurePath, Qt::transparent);
        p.end();

        /* Apply feather if requested */
        if (style.focusFeather > 0.5) {
            overlay = blurMask(overlay, style.focusFeather);
        }

        /* Composite dim overlay onto image */
        QPainter final_p(&image);
        final_p.drawImage(0, 0, overlay);
        final_p.end();
        break;
    }

    case FocusMode::Grayscale: {
        /* Desaturate everything outside the selected country */

        /* Create a mask: white = keep color, black = desaturate */
        QImage mask(image.size(), QImage::Format_Grayscale8);
        mask.fill(Qt::black);

        QPainter mp(&mask);
        mp.setRenderHint(QPainter::Antialiasing, true);
        mp.setPen(Qt::NoPen);
        mp.setBrush(Qt::white);
        mp.drawPath(featurePath);
        mp.end();

        /* Apply feather */
        if (style.focusFeather > 0.5) {
            mask = blurMask(mask, style.focusFeather);
        }

        /* Pixel-level grayscale blend */
        QImage colored = image.copy();
        QImage gray = image.convertToFormat(QImage::Format_Grayscale8)
                           .convertToFormat(QImage::Format_ARGB32_Premultiplied);

        for (int y = 0; y < image.height(); y++) {
            const uchar *maskLine = mask.constScanLine(y);
            const QRgb *colorLine = reinterpret_cast<const QRgb *>(colored.constScanLine(y));
            const QRgb *grayLine  = reinterpret_cast<const QRgb *>(gray.constScanLine(y));
            QRgb *outLine = reinterpret_cast<QRgb *>(image.scanLine(y));

            for (int x = 0; x < image.width(); x++) {
                double t = maskLine[x] / 255.0; /* 1.0 = color, 0.0 = gray */
                /* Also apply dim to grayscale area */
                double grayDim = 1.0 - style.focusOpacity * 0.3;

                int r = (int)(qRed(colorLine[x]) * t + qRed(grayLine[x]) * (1.0 - t) * grayDim);
                int g = (int)(qGreen(colorLine[x]) * t + qGreen(grayLine[x]) * (1.0 - t) * grayDim);
                int b = (int)(qBlue(colorLine[x]) * t + qBlue(grayLine[x]) * (1.0 - t) * grayDim);
                int a = qAlpha(colorLine[x]);

                outLine[x] = qRgba(qBound(0, r, 255), qBound(0, g, 255),
                                    qBound(0, b, 255), a);
            }
        }
        break;
    }

    case FocusMode::Highlight: {
        /* Slightly dim rest + bright outline glow around selected country */

        /* Dim the rest */
        QImage dimOverlay(image.size(), QImage::Format_ARGB32_Premultiplied);
        dimOverlay.fill(Qt::transparent);

        QPainter dp(&dimOverlay);
        dp.setRenderHint(QPainter::Antialiasing, true);
        QColor dimColor(0, 0, 0, (int)(255 * style.focusOpacity * 0.4));
        dp.fillRect(dimOverlay.rect(), dimColor);
        dp.setCompositionMode(QPainter::CompositionMode_Clear);
        dp.fillPath(featurePath, Qt::transparent);
        dp.end();

        QPainter ip(&image);
        ip.drawImage(0, 0, dimOverlay);

        /* Draw bright glow outline */
        ip.setRenderHint(QPainter::Antialiasing, true);
        double glowW = qMax(3.0, style.strokeWidth * 3.0);

        /* Outer glow (wide, semi-transparent) */
        QPen outerGlow(QColor(255, 220, 100, 120), glowW + 4.0);
        outerGlow.setJoinStyle(Qt::RoundJoin);
        ip.setPen(outerGlow);
        ip.setBrush(Qt::NoBrush);
        ip.drawPath(featurePath);

        /* Inner glow (narrower, brighter) */
        QPen innerGlow(QColor(255, 240, 180, 200), glowW);
        innerGlow.setJoinStyle(Qt::RoundJoin);
        ip.setPen(innerGlow);
        ip.drawPath(featurePath);

        ip.end();
        break;
    }

    default:
        break;
    }
}

/* ─── Zoom-to-feature ─────────────────────────────────────────── */

bool VectorLayerRenderer::computeFeatureView(const QString &featureIso,
                                              int vpWidth, int vpHeight,
                                              double padding,
                                              double &outLon, double &outLat,
                                              double &outZoom) const
{
    if (!m_index || featureIso.isEmpty())
        return false;

    /* Search across all loaded scales (prefer highest detail) */
    const NaturalEarthCountry *feature = nullptr;
    for (auto s : {NaturalEarthScale::NE_10m, NaturalEarthScale::NE_50m, NaturalEarthScale::NE_110m}) {
        feature = m_index->findCountry(featureIso, s);
        if (feature)
            break;
    }
    if (!feature)
        return false;

    /* Compute center from bbox */
    outLon = (feature->bbox.left() + feature->bbox.right()) / 2.0;
    outLat = (feature->bbox.top() + feature->bbox.bottom()) / 2.0;

    /* Compute zoom to fit bbox with padding */
    double lonSpan = feature->bbox.width();
    double latSpan = feature->bbox.height();

    if (lonSpan <= 0 || latSpan <= 0) {
        outZoom = 10.0;
        return true;
    }

    double effectiveW = vpWidth * (1.0 - 2.0 * padding);
    double effectiveH = vpHeight * (1.0 - 2.0 * padding);

    double zoomLon = std::log2(360.0 / lonSpan * effectiveW / 256.0);
    double zoomLat = std::log2(180.0 / latSpan * effectiveH / 256.0);

    outZoom = qBound(1.0, qMin(zoomLon, zoomLat), 18.0);
    return true;
}

/* ─── Trim path animation ─────────────────────────────────────── */

QPainterPath VectorLayerRenderer::trimPath(const QPainterPath &path, double progress)
{
    if (progress >= 1.0)
        return path;
    if (progress <= 0.0)
        return QPainterPath();

    /* Compute total path length */
    double totalLen = path.length();
    double targetLen = totalLen * progress;

    QPainterPath result;
    double accumulated = 0.0;

    for (int i = 0; i < path.elementCount(); i++) {
        QPainterPath::Element e = path.elementAt(i);

        if (e.type == QPainterPath::MoveToElement) {
            result.moveTo(e.x, e.y);
        } else if (e.type == QPainterPath::LineToElement) {
            QPointF prev = (i > 0) ? QPointF(path.elementAt(i - 1).x, path.elementAt(i - 1).y)
                                   : QPointF(e.x, e.y);
            double segLen = QLineF(prev, QPointF(e.x, e.y)).length();

            if (accumulated + segLen <= targetLen) {
                result.lineTo(e.x, e.y);
                accumulated += segLen;
            } else {
                /* Partial segment */
                double remain = targetLen - accumulated;
                double t = remain / segLen;
                double nx = prev.x() + (e.x - prev.x()) * t;
                double ny = prev.y() + (e.y - prev.y()) * t;
                result.lineTo(nx, ny);
                return result;
            }
        }
    }

    return result;
}

/* ─── Mask blur ───────────────────────────────────────────────── */

QImage VectorLayerRenderer::blurMask(const QImage &mask, double radius)
{
    if (radius < 1.0)
        return mask;

    /* Simple box blur via downscale + upscale trick */
    int factor = qMax(1, (int)(radius / 2.0));
    int smallW = qMax(1, mask.width() / factor);
    int smallH = qMax(1, mask.height() / factor);

    QImage small = mask.scaled(smallW, smallH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return small.scaled(mask.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

/* ─── Build screen path helper ────────────────────────────────── */

QPainterPath VectorLayerRenderer::buildScreenPath(const QVector<QVector<QPointF>> &rings,
                                                   const MapViewport &vp) const
{
    QPainterPath path;
    for (const auto &ring : rings) {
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
