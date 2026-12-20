/**
 * @file      terraindisplaymodel.cpp
 * @brief     3D globe viewer P3: the terrain-display model (include/scene/terraindisplaymodel.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/terraindisplaymodel.h"

#include <algorithm>
#include <cmath>

namespace openswmmvis::scene
{

namespace
{

TerrainDisplayModel::Display clamped(TerrainDisplayModel::Display d)
{
    if (!std::isfinite(d.exaggeration))
        d.exaggeration = 1.0;
    if (!std::isfinite(d.opacity))
        d.opacity = TerrainDisplayModel::Display{}.opacity;
    d.exaggeration = std::clamp(d.exaggeration, TerrainDisplayModel::kMinExaggeration,
                                TerrainDisplayModel::kMaxExaggeration);
    d.opacity = std::clamp(d.opacity, 0.0, 1.0);
    if (d.surfaceColor.isValid())
        d.surfaceColor = d.surfaceColor.toRgb();
    if (d.surfaceColor.isValid())
        d.surfaceColor.setAlpha(255);
    return d;
}

QString &onlineAddressForTests()
{
    static QString address;
    return address;
}

/*! \brief \p d on a Ground of \p kind: a change of kind takes the kind's default placements. */
TerrainDisplayModel::Display onGround(TerrainDisplayModel::Display d, HeightSource kind)
{
    if (kind == d.heightSource)
        return d;
    d.heightSource = kind;
    d.networkPlacement = defaultNetworkPlacement(kind);
    d.meshPlacement = defaultMeshPlacement(kind);
    d.groundChosen = false;
    return d;
}

} // namespace

TerrainSource onlineTerrainSource()
{
    TerrainSource source;
    source.path = onlineAddressForTests().isEmpty()
                      ? QStringLiteral("https://tiles.mapterhorn.com/{z}/{x}/{y}.webp")
                      : onlineAddressForTests();
    source.name = QStringLiteral("Mapterhorn");
    source.online = true;
    return source;
}

void setOnlineTerrainAddressForTests(const QString &address)
{
    onlineAddressForTests() = address;
}

TerrainDisplayModel::TerrainDisplayModel(QObject *parent) : QObject(parent) {}

void TerrainDisplayModel::setExaggeration(double exaggeration)
{
    Display d = m_display;
    d.exaggeration = exaggeration;
    setDisplay(d);
}

void TerrainDisplayModel::setOpacity(double opacity)
{
    Display d = m_display;
    d.opacity = opacity;
    setDisplay(d);
}

void TerrainDisplayModel::setHillshade(bool on)
{
    Display d = m_display;
    d.hillshade = on;
    setDisplay(d);
}

void TerrainDisplayModel::setElevationTint(bool on)
{
    Display d = m_display;
    d.elevationTint = on;
    setDisplay(d);
}

void TerrainDisplayModel::setWorldBasemap(bool on)
{
    Display d = m_display;
    d.worldBasemap = on;
    setDisplay(d);
}

void TerrainDisplayModel::setSurfaceColor(const QColor &color)
{
    Display d = m_display;
    d.surfaceColor = color.isValid() ? color : QColor();
    setDisplay(d);
}

void TerrainDisplayModel::setNetworkPlacement(NetworkPlacement placement)
{
    Display d = m_display;
    d.networkPlacement = placement;
    setDisplay(d);
}

void TerrainDisplayModel::setHeightSource(HeightSource source)
{
    Display d = onGround(m_display, source);
    d.groundChosen = true;
    setDisplay(d);
}

void TerrainDisplayModel::chooseTerrain(const QString &path)
{
    if (!path.isEmpty() && path != m_source.path)
        emit terrainRequested(path); // the document answers with setSource()
    setHeightSource(HeightSource::Terrain);
}

void TerrainDisplayModel::setOnlineBeyond(bool on)
{
    Display d = m_display;
    d.onlineBeyond = on;
    setDisplay(d);
}

void TerrainDisplayModel::setMeshPlacement(MeshPlacement placement)
{
    Display d = m_display;
    d.meshPlacement = placement;
    setDisplay(d);
}

void TerrainDisplayModel::setSurfaceKind(SurfaceKind kind)
{
    if (kind == m_surfaceKind)
        return;
    m_surfaceKind = kind;
    emit surfaceKindChanged();
}

void TerrainDisplayModel::setDisplay(const Display &display)
{
    Display d = clamped(display);
    // What is on offer now was on offer when these choices were made.
    d.terrainSeen = d.terrainSeen || hasTerrain();
    d.meshSeen = d.meshSeen || m_meshAvailable;
    const bool bare = m_onlineAvailable && !hasTerrain() && !m_meshAvailable &&
                      d.heightSource == HeightSource::ReferencePlane && !d.groundChosen;
    if (bare && m_onlineUse == OnlineUse::Always)
        d = onGround(d, HeightSource::Online);
    const bool offered = bare && m_onlineUse == OnlineUse::Ask;
    const bool offeredChanged = offered != m_onlineOffered;
    m_onlineOffered = offered;
    if (d != m_display) {
        m_display = d;
        emit displayChanged();
    }
    if (offeredChanged)
        emit onlineOfferedChanged();
}

void TerrainDisplayModel::setOnlineAvailable(bool available)
{
    if (available == m_onlineAvailable)
        return;
    m_onlineAvailable = available;
    setDisplay(m_display);
    emit groundChoicesChanged();
}

void TerrainDisplayModel::setOnlineUse(OnlineUse use)
{
    if (use == m_onlineUse)
        return;
    m_onlineUse = use;
    Display d = m_display;
    if (use == OnlineUse::Never) {
        d.onlineBeyond = false;
        if (d.heightSource == HeightSource::Online)
            d = onGround(d, HeightSource::ReferencePlane);
    }
    setDisplay(d);
}

void TerrainDisplayModel::setSource(const TerrainSource &source)
{
    if (source == m_source)
        return;
    const bool had = hasTerrain();
    m_source = source;
    Display d = m_display;
    if (hasTerrain() && !d.terrainSeen)
        d = onGround(d, HeightSource::Terrain); // the document's first terrain is its Ground
    else if (had && !hasTerrain() && d.heightSource == HeightSource::Terrain)
        d = onGround(d, m_meshAvailable ? HeightSource::MeshBed : HeightSource::ReferencePlane);
    if (had || hasTerrain())
        d.terrainSeen = hasTerrain();
    setDisplay(d);
    emit sourceChanged();
}

void TerrainDisplayModel::setTerrainChoices(const QList<TerrainChoice> &choices)
{
    if (choices == m_terrainChoices)
        return;
    m_terrainChoices = choices;
    emit groundChoicesChanged();
}

void TerrainDisplayModel::setMeshAvailable(bool available)
{
    if (available == m_meshAvailable)
        return;
    m_meshAvailable = available;
    Display d = m_display;
    if (available && !d.meshSeen && !hasTerrain() &&
        (d.heightSource == HeightSource::ReferencePlane ||
         d.heightSource == HeightSource::Online)) {
        // The first mesh of a document on the plane, or on online terrain in its place.
        d = onGround(d, HeightSource::MeshBed);
        if (m_meshBedPlacements) { // Owner 2026-12-13: or the last one's back, as it was placed
            d.networkPlacement = m_meshBedPlacements->first;
            d.meshPlacement = m_meshBedPlacements->second;
        }
    } else if (!available && d.heightSource == HeightSource::MeshBed) {
        m_meshBedPlacements = std::pair(d.networkPlacement, d.meshPlacement);
        d = onGround(d, hasTerrain() ? HeightSource::Terrain : HeightSource::ReferencePlane);
    }
    if (available)
        m_meshBedPlacements.reset();
    d.meshSeen = available;
    setDisplay(d);
    emit groundChoicesChanged();
}

void TerrainDisplayModel::setBaseHeight(double height)
{
    if (!std::isfinite(height))
        height = 0.0;
    if (height == m_baseHeight)
        return;
    m_baseHeight = height;
    emit baseHeightChanged();
}

} // namespace openswmmvis::scene
