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
        d.opacity = 1.0;
    d.exaggeration = std::clamp(d.exaggeration, TerrainDisplayModel::kMinExaggeration,
                                TerrainDisplayModel::kMaxExaggeration);
    d.opacity = std::clamp(d.opacity, 0.0, 1.0);
    if (d.surfaceColor.isValid())
        d.surfaceColor = d.surfaceColor.toRgb();
    if (d.surfaceColor.isValid())
        d.surfaceColor.setAlpha(255);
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
    Display d = m_display;
    d.heightSource = source;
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
    const Display d = clamped(display);
    if (d == m_display)
        return;
    m_display = d;
    emit displayChanged();
}

void TerrainDisplayModel::setSource(const TerrainSource &source)
{
    if (source == m_source)
        return;
    m_source = source;
    emit sourceChanged();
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
