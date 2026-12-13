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

/*! \brief \p d on a Ground of \p kind: a change of kind takes the kind's default placements. */
TerrainDisplayModel::Display onGround(TerrainDisplayModel::Display d, HeightSource kind)
{
    if (kind == d.heightSource)
        return d;
    d.heightSource = kind;
    d.networkPlacement = defaultNetworkPlacement(kind);
    d.meshPlacement = defaultMeshPlacement(kind);
    return d;
}

} // namespace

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
    setDisplay(onGround(m_display, source));
}

void TerrainDisplayModel::chooseTerrain(const QString &path)
{
    if (!path.isEmpty() && path != m_source.path)
        emit terrainRequested(path); // the document answers with setSource()
    setHeightSource(HeightSource::Terrain);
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
    if (d == m_display)
        return;
    m_display = d;
    emit displayChanged();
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
    if (available && !d.meshSeen && d.heightSource == HeightSource::ReferencePlane &&
        !hasTerrain()) {
        d = onGround(d, HeightSource::MeshBed); // the first mesh of a document on the plane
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
