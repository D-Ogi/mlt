/*
 * vector_layer.h -- Vector overlay engine: admin boundaries, labels, masks
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef VECTOR_LAYER_H
#define VECTOR_LAYER_H

#include "tile_math.h"

#include <QColor>
#include <QFont>
#include <QImage>
#include <QPainterPath>
#include <QRectF>
#include <QString>
#include <QVector>

class NaturalEarthIndex; /* forward declaration — see natural_earth.h */

/* ─── Style preset identifiers ────────────────────────────────── */

enum class VectorStylePreset {
    Clean,          /* thin gray borders, no fill, small labels */
    CIA,            /* thick dark borders, light country fill (MAPCOLOR7), bold labels */
    Minimal,        /* very thin white borders, no fill, tiny labels — for satellite */
    SatelliteOverlay /* white borders + glow, semi-transparent fill, white labels + shadow */
};

/* ─── Focus/mask modes ────────────────────────────────────────── */

enum class FocusMode {
    None,       /* no masking */
    Dim,        /* selected country full brightness, rest darkened */
    Grayscale,  /* selected country in color, rest desaturated */
    Highlight   /* selected country bright outline glow, rest slightly dimmed */
};

/* ─── Animation modes ─────────────────────────────────────────── */

enum class VectorAnimMode {
    None,       /* static display */
    Reveal,     /* trim path: draw first N% of border path */
    Fade,       /* opacity from 0 → target */
    DrawOn      /* borders appear progressively via dash offset */
};

/* ─── Resolved vector style (all values concrete) ─────────────── */

struct VectorStyle {
    /* Polygon fill */
    QColor fillColor       = QColor(200, 200, 200, 50);
    double fillOpacity     = 0.3;   /* 0.0-1.0 */

    /* Border/stroke */
    QColor strokeColor     = QColor(100, 100, 100);
    double strokeWidth     = 1.0;   /* pixels */
    double strokeOpacity   = 1.0;   /* 0.0-1.0 */
    Qt::PenStyle dashStyle = Qt::SolidLine;

    /* Glow (halo behind border for visibility) */
    QColor glowColor       = QColor(255, 255, 255, 0); /* alpha 0 = no glow */
    double glowWidth       = 0.0;   /* 0 = no glow; positive = extra outline behind stroke */

    /* Labels */
    bool labelsEnabled     = true;
    QColor labelColor      = QColor(40, 40, 40);
    double labelSize       = 11.0;  /* points */
    QColor labelHaloColor  = QColor(255, 255, 255, 200);
    double labelHaloWidth  = 2.0;   /* pixels of halo around text */
    bool labelBold         = false;

    /* Focus / mask */
    FocusMode focusMode    = FocusMode::None;
    double focusOpacity    = 0.6;   /* 0.0-1.0: how much to dim/desaturate non-selected */
    double focusFeather    = 0.0;   /* pixels of edge feathering on mask */

    /* Animation */
    VectorAnimMode animMode = VectorAnimMode::None;
    double animProgress     = 1.0;  /* 0.0-1.0: animation progress */

    /* Use MAPCOLOR7 for auto country fill coloring */
    bool useMapColors      = false;
};

/* ─── Per-feature data (from Natural Earth index) ─────────────── */

struct VectorFeatureInfo {
    QString name;
    QString isoA2;
    QString isoA3;
    QString continent;
    int mapcolor7      = 1;
    double labelX      = 0.0; /* suggested label longitude */
    double labelY      = 0.0; /* suggested label latitude */
    QRectF bbox;              /* bounding box in geo coords (lon/lat) */
    int featureIndex   = -1;  /* index into NaturalEarthIndex arrays */
};

/* ─── Main renderer class ─────────────────────────────────────── */

class VectorLayerRenderer
{
public:
    VectorLayerRenderer();
    ~VectorLayerRenderer();

    /* Set the Natural Earth data source. Ownership NOT transferred. */
    void setIndex(NaturalEarthIndex *index);

    /* Resolve a style preset into concrete VectorStyle values. */
    static VectorStyle resolvePreset(VectorStylePreset preset);

    /* ── Full rendering pipeline ──────────────────────────────── */

    /* Draw all vector layers onto the image in correct order:
     * 1. Focus mask (if enabled)
     * 2. Polygon fills
     * 3. Border strokes
     * 4. Labels
     * All drawing respects animation progress and focus settings. */
    void draw(QImage &image,
              const MapViewport &vp,
              const VectorStyle &style,
              const QString &focusFeatureIso = QString());

    /* ── Individual layer rendering (for advanced use) ────────── */

    void drawPolygons(QImage &image,
                      const MapViewport &vp,
                      const VectorStyle &style);

    void drawLines(QImage &image,
                   const MapViewport &vp,
                   const VectorStyle &style);

    void drawLabels(QImage &image,
                    const MapViewport &vp,
                    const VectorStyle &style);

    void drawFocusMask(QImage &image,
                       const MapViewport &vp,
                       const VectorStyle &style,
                       const QString &featureIso);

    /* ── Camera helpers ───────────────────────────────────────── */

    /* Compute center + zoom to fit a feature's bbox in the viewport.
     * Returns false if feature not found.
     * padding: fraction of viewport to leave as margin (e.g. 0.15 = 15%). */
    bool computeFeatureView(const QString &featureIso,
                            int vpWidth, int vpHeight,
                            double padding,
                            double &outLon, double &outLat, double &outZoom) const;

private:
    NaturalEarthIndex *m_index = nullptr;

    /* Map MAPCOLOR7 (1-7) to palette colors for CIA preset */
    static QColor mapColor7Palette(int colorIndex);

    /* Build a QPainterPath from geo coordinates for the current viewport */
    QPainterPath buildScreenPath(const QVector<QVector<QPointF>> &rings,
                                 const MapViewport &vp) const;

    /* Apply trim-path animation: return a sub-path representing first `progress` fraction */
    static QPainterPath trimPath(const QPainterPath &path, double progress);

    /* Apply feathered mask blur */
    static QImage blurMask(const QImage &mask, double radius);
};

/* ─── Style preset factory ────────────────────────────────────── */

VectorStylePreset parseStylePreset(const char *str);
FocusMode parseFocusMode(const char *str);

#endif /* VECTOR_LAYER_H */
