/*
 * tile_provider.h -- Built-in tile provider registry
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef TILE_PROVIDER_H
#define TILE_PROVIDER_H

#include <QString>
#include <QVector>

struct TileProvider {
    QString id;            /* Machine name: "osm-standard" */
    QString displayName;   /* UI label: "OpenStreetMap Standard" */
    QString urlTemplate;   /* URL with {z},{x},{y},{s} placeholders */
    QString subdomains;    /* Comma-separated: "a,b,c" or empty */
    QString attribution;   /* Plain text attribution */
    int maxZoom;           /* Maximum zoom level (typically 18-20) */
    bool apiKeyRequired;   /* Whether provider needs api_key */
};

class TileProviderRegistry
{
public:
    static const QVector<TileProvider> &providers();
    static const TileProvider *byId(const QString &id);
    static QStringList providerIds();
    static QStringList providerDisplayNames();

    /* Returns "osm-standard" */
    static QString defaultProviderId();
};

#endif /* TILE_PROVIDER_H */
