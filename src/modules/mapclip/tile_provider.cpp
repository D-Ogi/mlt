/*
 * tile_provider.cpp -- Built-in tile provider registry
 * Copyright (C) 2026 D-Ogi
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "tile_provider.h"

static QVector<TileProvider> initProviders()
{
    QVector<TileProvider> p;

    p.append({QStringLiteral("osm-standard"),
              QStringLiteral("OpenStreetMap"),
              QStringLiteral("https://tile.openstreetmap.org/{z}/{x}/{y}.png"),
              QString(),
              QStringLiteral("\xC2\xA9 OpenStreetMap contributors"),
              19,
              false});

    p.append({QStringLiteral("osm-topo"),
              QStringLiteral("OpenTopoMap"),
              QStringLiteral("https://{s}.tile.opentopomap.org/{z}/{x}/{y}.png"),
              QStringLiteral("a,b,c"),
              QStringLiteral("\xC2\xA9 OpenTopoMap, \xC2\xA9 OpenStreetMap contributors"),
              17,
              false});

    p.append({QStringLiteral("stamen-toner"),
              QStringLiteral("Stamen Toner"),
              QStringLiteral("https://tiles.stadiamaps.com/tiles/stamen_toner/{z}/{x}/{y}.png"),
              QString(),
              QStringLiteral(
                  "\xC2\xA9 Stadia Maps \xC2\xA9 Stamen Design \xC2\xA9 OpenMapTiles \xC2\xA9 "
                  "OpenStreetMap"),
              19,
              false});

    p.append({QStringLiteral("stamen-watercolor"),
              QStringLiteral("Stamen Watercolor"),
              QStringLiteral("https://tiles.stadiamaps.com/tiles/stamen_watercolor/{z}/{x}/{y}.jpg"),
              QString(),
              QStringLiteral(
                  "\xC2\xA9 Stadia Maps \xC2\xA9 Stamen Design \xC2\xA9 OpenStreetMap"),
              19,
              false});

    p.append({QStringLiteral("stamen-terrain"),
              QStringLiteral("Stamen Terrain"),
              QStringLiteral("https://tiles.stadiamaps.com/tiles/stamen_terrain/{z}/{x}/{y}.png"),
              QString(),
              QStringLiteral(
                  "\xC2\xA9 Stadia Maps \xC2\xA9 Stamen Design \xC2\xA9 OpenMapTiles \xC2\xA9 "
                  "OpenStreetMap"),
              19,
              false});

    p.append({QStringLiteral("carto-positron"),
              QStringLiteral("CartoDB Positron (Light)"),
              QStringLiteral("https://{s}.basemaps.cartocdn.com/light_all/{z}/{x}/{y}.png"),
              QStringLiteral("a,b,c,d"),
              QStringLiteral(
                  "\xC2\xA9 Carto, \xC2\xA9 OpenStreetMap contributors"),
              19,
              false});

    p.append({QStringLiteral("carto-darkmatter"),
              QStringLiteral("CartoDB Dark Matter"),
              QStringLiteral("https://{s}.basemaps.cartocdn.com/dark_all/{z}/{x}/{y}.png"),
              QStringLiteral("a,b,c,d"),
              QStringLiteral(
                  "\xC2\xA9 Carto, \xC2\xA9 OpenStreetMap contributors"),
              19,
              false});

    p.append({QStringLiteral("carto-voyager"),
              QStringLiteral("CartoDB Voyager"),
              QStringLiteral("https://{s}.basemaps.cartocdn.com/rastertiles/voyager/{z}/{x}/{y}.png"),
              QStringLiteral("a,b,c,d"),
              QStringLiteral(
                  "\xC2\xA9 Carto, \xC2\xA9 OpenStreetMap contributors"),
              19,
              false});

    p.append({QStringLiteral("esri-satellite"),
              QStringLiteral("ESRI Satellite"),
              QStringLiteral(
                  "https://services.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/"
                  "tile/{z}/{y}/{x}"),
              QString(),
              QStringLiteral("Source: Esri, Earthstar Geographics, GIS User Community"),
              19,
              false});

    p.append({QStringLiteral("esri-topo"),
              QStringLiteral("ESRI World Topo"),
              QStringLiteral(
                  "https://services.arcgisonline.com/ArcGIS/rest/services/World_Topo_Map/MapServer/"
                  "tile/{z}/{y}/{x}"),
              QString(),
              QStringLiteral("Sources: Esri, HERE, Garmin, Intermap, USGS, FAO, NPS, NRCAN"),
              19,
              false});

    return p;
}

const QVector<TileProvider> &TileProviderRegistry::providers()
{
    static const QVector<TileProvider> s_providers = initProviders();
    return s_providers;
}

const TileProvider *TileProviderRegistry::byId(const QString &id)
{
    const auto &list = providers();
    for (const auto &p : list) {
        if (p.id == id)
            return &p;
    }
    return nullptr;
}

QStringList TileProviderRegistry::providerIds()
{
    QStringList ids;
    for (const auto &p : providers())
        ids.append(p.id);
    return ids;
}

QStringList TileProviderRegistry::providerDisplayNames()
{
    QStringList names;
    for (const auto &p : providers())
        names.append(p.displayName);
    return names;
}

QString TileProviderRegistry::defaultProviderId()
{
    return QStringLiteral("osm-standard");
}
