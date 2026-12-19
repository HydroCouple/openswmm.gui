/**
 * @file      meshbed.cpp
 * @brief     3D globe viewer: a 2D mesh layer's bed as the HeightField's ground.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/meshbed.h"

#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "map/mapextent.h"
#include "scene/geoframe.h"

#include <algorithm>
#include <cmath>

namespace openswmmvis::scene
{

namespace
{

/*! \brief One cell's side from the layer's extent and cell count, as a march step: clamped. */
double cellSideOf(const MapExtent &extent, int cells, double metersPerUnit)
{
    const double area = std::max(extent.width(), 0.0) * std::max(extent.height(), 0.0);
    const double side = std::sqrt(area / std::max(cells, 1)) * metersPerUnit;
    return std::isfinite(side) ? std::clamp(side, 0.5, 10000.0) : 10.0;
}

} // namespace

void LayerMeshBed::setResults(const SWMM2DResultsLayer *layer, const GeoFrame *frame)
{
    // S5e (2026-12-14): the same layer's same geometry keeps the range it read (every vertex's
    // bed: 7-19 ms at 10M cells, on each view pass that waits for a geometry).
    if (layer && frame && m_results == layer && m_revision == layer->geomRevision()) {
        m_frame = frame;
        return;
    }
    clear();
    if (!layer || !frame || layer->cellCount() <= 0)
        return;
    ++m_rangeReads;
    const std::vector<double> &bed = layer->vertexBedElevations();
    for (const double z : bed)
        if (std::isfinite(z)) {
            m_min = std::min(m_min, z);
            m_max = std::max(m_max, z);
        }
    if (!(m_min <= m_max))
        return;
    m_results = layer;
    m_frame = frame;
    m_metersPerUnit = 1.0; // SI meters already
    m_cellMeters = cellSideOf(layer->extent(), layer->cellCount(), 1.0);
    m_revision = layer->geomRevision();
}

void LayerMeshBed::setMesh(const SWMM2DMeshLayer *layer, double metersPerUnit,
                           const GeoFrame *frame)
{
    clear();
    if (!layer || !frame || layer->vertexCount() <= 0 || layer->triangleCount() <= 0 ||
        !std::isfinite(metersPerUnit) || !(metersPerUnit > 0.0))
        return;
    m_min = layer->zMin() * metersPerUnit;
    m_max = layer->zMax() * metersPerUnit;
    if (!(m_min <= m_max)) {
        clear();
        return;
    }
    m_mesh = layer;
    m_frame = frame;
    m_metersPerUnit = metersPerUnit;
    m_cellMeters = cellSideOf(layer->extent(), layer->triangleCount(), metersPerUnit);
    m_revision = layer->geomRevision();
}

void LayerMeshBed::clear()
{
    m_results = nullptr;
    m_mesh = nullptr;
    m_frame = nullptr;
    m_metersPerUnit = 1.0;
    m_min = std::numeric_limits<double>::infinity();
    m_max = -std::numeric_limits<double>::infinity();
    m_cellMeters = 10.0;
    m_revision = 0;
}

const QObject *LayerMeshBed::source() const
{
    if (m_results)
        return m_results.data();
    return m_mesh.data();
}

std::optional<double> LayerMeshBed::bedAt(double lonDeg, double latDeg) const
{
    if (isEmpty() || !m_frame)
        return std::nullopt;
    double x = 0.0;
    double y = 0.0;
    if (!m_frame->geodeticToCanvas(lonDeg, latDeg, x, y))
        return std::nullopt;
    // The layers' scene coordinates are the canvas's with y down (meshpick.cpp does the same).
    const QPointF scene(x, -y);
    if (m_results) {
        const int cell = m_results->pickCellAt(scene);
        if (cell < 0)
            return std::nullopt;
        const auto &cells = m_results->cellVertexIndices();
        const std::vector<double> &bed = m_results->vertexBedElevations();
        if (std::size_t(cell) >= cells.size())
            return std::nullopt;
        double sum = 0.0;
        int n = 0;
        for (const int v : cells[std::size_t(cell)])
            if (v >= 0 && std::size_t(v) < bed.size() && std::isfinite(bed[std::size_t(v)])) {
                sum += bed[std::size_t(v)];
                ++n;
            }
        return n > 0 ? std::optional<double>(sum / n) : std::nullopt;
    }
    if (m_mesh) {
        const double z = m_mesh->sampleZAt(scene.x(), scene.y());
        return std::isfinite(z) ? std::optional<double>(z * m_metersPerUnit) : std::nullopt;
    }
    return std::nullopt;
}

} // namespace openswmmvis::scene
