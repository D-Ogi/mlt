/*
 * map_compositor.cpp -- Composites map tiles into a single image via QPainter
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "map_compositor.h"

#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QTransform>
#include <QtMath>

#include <cmath>

MapCompositor::MapCompositor() {}

QImage MapCompositor::renderFlat(const MapViewport &vp, TileCache &cache)
{
    QImage image(vp.width, vp.height, QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(230, 230, 230)); /* light gray background for areas outside tiles */

    QVector<ViewportTile> tiles = TileMath::compute_visible_tiles(vp);

    /* Scale factor for fractional zoom */
    int base_zoom = qBound(0, (int) std::floor(vp.zoom), 20);
    double frac = vp.zoom - base_zoom;
    double scale = std::pow(2.0, frac);
    double scaled_tile = TileMath::TILE_SIZE * scale;

    QPainter painter(&image);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    for (const auto &vt : tiles) {
        QImage tile = cache.getTile(vt.coord);
        if (tile.isNull())
            tile = TileCache::placeholderTile();

        QRectF destRect(vt.pixel_x, vt.pixel_y, scaled_tile, scaled_tile);
        painter.drawImage(destRect, tile);
    }

    painter.end();
    return image;
}

QImage MapCompositor::applyPerspective(const QImage &flatMap, double bearing, double pitch)
{
    if (bearing == 0.0 && pitch == 0.0)
        return flatMap;

    int w = flatMap.width();
    int h = flatMap.height();

    QImage result(w, h, QImage::Format_ARGB32_Premultiplied);
    result.fill(Qt::transparent);

    QPainter painter(&result);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    QTransform transform;

    /* Move origin to center */
    transform.translate(w / 2.0, h / 2.0);

    /* Apply bearing (rotation around center) */
    if (bearing != 0.0) {
        transform.rotate(-bearing);
    }

    /* Apply pitch (perspective foreshortening).
     * We simulate pitch by applying a vertical perspective transform.
     * At pitch=0, no distortion. At pitch=60, strong foreshortening at top. */
    if (pitch > 0.0) {
        double pitch_rad = qDegreesToRadians(qBound(0.0, pitch, 60.0));

        /* Perspective coefficient: affects how much the top of the image
         * shrinks relative to the bottom. Higher pitch = more foreshortening. */
        double p = std::sin(pitch_rad) * 0.0012;

        QTransform perspective;
        perspective.setMatrix(1.0,     /* m11 */
                              0.0,     /* m12 */
                              0.0,     /* m13 */
                              0.0,     /* m21 */
                              1.0,     /* m22 */
                              p,       /* m23 — this creates the vertical perspective */
                              0.0,     /* m31 */
                              0.0,     /* m32 */
                              1.0);    /* m33 */

        transform = perspective * transform;

        /* Slight vertical shift to keep focus area centered */
        double shift = h * std::sin(pitch_rad) * 0.15;
        transform.translate(0, shift);
    }

    /* Move back from center */
    transform.translate(-w / 2.0, -h / 2.0);

    painter.setTransform(transform);
    painter.drawImage(0, 0, flatMap);
    painter.end();

    return result;
}

void MapCompositor::drawAttribution(QImage &image, const QString &text)
{
    if (text.isEmpty())
        return;

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QFont font;
    font.setPixelSize(11);
    painter.setFont(font);

    QFontMetrics fm(font);
    QRect textRect = fm.boundingRect(text);
    int padding = 4;
    int x = image.width() - textRect.width() - padding * 2 - 4;
    int y = image.height() - textRect.height() - padding * 2 - 4;

    /* Semi-transparent background */
    QRect bgRect(x, y, textRect.width() + padding * 2, textRect.height() + padding * 2);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 255, 255, 180));
    painter.drawRoundedRect(bgRect, 3, 3);

    /* Text */
    painter.setPen(QColor(0, 0, 0, 200));
    painter.drawText(bgRect, Qt::AlignCenter, text);

    painter.end();
}

void MapCompositor::drawScaleBar(QImage &image, const MapViewport &vp)
{
    /* 1. Calculate meters per pixel at viewport center latitude and zoom */
    double lat_rad = qDegreesToRadians(vp.center_lat);
    double meters_per_pixel = 156543.03392 * std::cos(lat_rad) / std::pow(2.0, vp.zoom);

    /* 2. Choose a "nice" round distance for the bar */
    const int target_bar_px = 120;
    double raw_distance = target_bar_px * meters_per_pixel;

    static const double nice_values[] = {
        1, 2, 5, 10, 20, 50, 100, 200, 500,
        1000, 2000, 5000, 10000, 20000, 50000, 100000
    };
    static const int nice_count = sizeof(nice_values) / sizeof(nice_values[0]);

    /* Find the closest nice value */
    double chosen_distance = nice_values[0];
    double best_diff = std::abs(raw_distance - nice_values[0]);
    for (int i = 1; i < nice_count; ++i) {
        double diff = std::abs(raw_distance - nice_values[i]);
        if (diff < best_diff) {
            best_diff = diff;
            chosen_distance = nice_values[i];
        }
    }

    /* Compute actual bar width in pixels */
    int bar_width = qRound(chosen_distance / meters_per_pixel);
    if (bar_width < 20)
        bar_width = 20; /* minimum visible width */

    /* 3. Build label text */
    QString label;
    if (chosen_distance >= 1000.0) {
        double km = chosen_distance / 1000.0;
        if (km == std::floor(km))
            label = QString("%1 km").arg((int) km);
        else
            label = QString("%1 km").arg(km, 0, 'g', 3);
    } else {
        label = QString("%1 m").arg((int) chosen_distance);
    }

    /* 4. Draw with QPainter */
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QFont font;
    font.setPixelSize(11);
    painter.setFont(font);
    QFontMetrics fm(font);

    int text_width = fm.horizontalAdvance(label);
    int text_height = fm.height();

    const int margin = 15;
    const int padding = 6;
    const int bar_height = 2;
    const int tick_height = 4;
    const int gap = 3; /* gap between bar and text */

    /* Total area dimensions */
    int content_width = qMax(bar_width, text_width);
    int content_height = tick_height + bar_height + gap + text_height;
    int bg_width = content_width + padding * 2;
    int bg_height = content_height + padding * 2;

    int bg_x = margin;
    int bg_y = image.height() - margin - bg_height;

    /* Semi-transparent dark background */
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 140));
    painter.drawRoundedRect(bg_x, bg_y, bg_width, bg_height, 3, 3);

    /* Bar position (left-aligned within padding) */
    int bar_x = bg_x + padding;
    int bar_y = bg_y + padding + tick_height; /* leave room for top tick */

    /* White bar */
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    painter.drawRect(bar_x, bar_y, bar_width, bar_height);

    /* Tick marks at start and end */
    painter.drawRect(bar_x, bar_y - tick_height, 1, tick_height + bar_height);
    painter.drawRect(bar_x + bar_width - 1, bar_y - tick_height, 1, tick_height + bar_height);

    /* Label text below the bar */
    int text_x = bar_x + (bar_width - text_width) / 2;
    int text_y = bar_y + bar_height + gap;
    painter.setPen(Qt::white);
    painter.drawText(text_x, text_y + fm.ascent(), label);

    painter.end();
}

void MapCompositor::drawHorizon(QImage &image, double pitch, const QColor &skyColor)
{
    if (pitch < 10.0)
        return;

    /* At higher pitch, the perspective warp stretches the top of the image,
     * revealing ugly tile artifacts. Fade them out with a gradient to sky. */
    double pitch_norm = qBound(0.0, (pitch - 10.0) / 50.0, 1.0); /* 0 at 10°, 1 at 60° */

    /* Gradient covers the top portion of the image.
     * At pitch=60° covers ~25% of height, at pitch=20° covers ~5%. */
    int fadeHeight = qMax(10, (int) (image.height() * 0.25 * pitch_norm));

    QPainter painter(&image);
    QLinearGradient gradient(0, 0, 0, fadeHeight);
    gradient.setColorAt(0.0, skyColor);
    gradient.setColorAt(0.4, QColor(skyColor.red(), skyColor.green(), skyColor.blue(),
                                     (int) (skyColor.alpha() * 0.6)));
    gradient.setColorAt(1.0, QColor(skyColor.red(), skyColor.green(), skyColor.blue(), 0));
    painter.fillRect(0, 0, image.width(), fadeHeight, gradient);
    painter.end();
}

void MapCompositor::drawCompassRose(QImage &image, double bearing)
{
    if (bearing == 0.0)
        return;

    const int margin = 20;
    const int diameter = 40;
    const int radius = diameter / 2;
    const int bgRadius = 24;

    /* Center of the compass rose in image coordinates (top-right corner) */
    int cx = image.width() - margin - bgRadius;
    int cy = margin + bgRadius;

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    /* --- Semi-transparent dark background circle --- */
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 140));
    painter.drawEllipse(QPointF(cx, cy), bgRadius, bgRadius);

    /* Thin circle outline for definition */
    painter.setPen(QPen(QColor(255, 255, 255, 100), 1.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(QPointF(cx, cy), bgRadius, bgRadius);

    /* --- Rotate painter so that north arrow points to true north ---
     * The bearing parameter is degrees clockwise from north that the map
     * is rotated. We rotate the arrow by -bearing so it compensates and
     * always points to geographic north. */
    painter.translate(cx, cy);
    painter.rotate(-bearing);

    /* --- North arrow (red triangle pointing up) --- */
    {
        QPolygonF northArrow;
        northArrow << QPointF(0, -radius)    /* tip (north) */
                   << QPointF(-6, 4)         /* bottom-left */
                   << QPointF(0, -2)         /* notch center */
                   << QPointF(6, 4);         /* bottom-right */

        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(220, 50, 50));
        painter.drawPolygon(northArrow);
    }

    /* --- South arrow (white/gray smaller triangle pointing down) --- */
    {
        QPolygonF southArrow;
        southArrow << QPointF(0, radius)     /* tip (south) */
                   << QPointF(-5, -2)        /* top-left */
                   << QPointF(0, 2)          /* notch center */
                   << QPointF(5, -2);        /* top-right */

        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(200, 200, 200, 200));
        painter.drawPolygon(southArrow);
    }

    /* --- "N" letter above the north arrow tip --- */
    {
        QFont font;
        font.setPixelSize(10);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(QColor(255, 255, 255, 230));

        /* Position the "N" just above the arrow tip.
         * Small rect centered horizontally at 0, above -radius. */
        QRectF textRect(-8, -radius - 12, 16, 12);
        painter.drawText(textRect, Qt::AlignCenter, QStringLiteral("N"));
    }

    painter.end();
}
