/**
 * @file      maptoolidentify.cpp
 * @brief     Holds identify results from a single layer.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/tools/maptoolidentify.h"
#include "core/preferencesmanager.h"
#include "map/imapsurface.h"
#include "map/mapextent.h"
#include "layers/openswmmvislayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <optional>

namespace
{
/**
 * @param[in] type An identify elementType: Node, Link, Subcatchment or RainGage.
 * @return The kind bit SWMMModelLayer::identifyByName takes, kKindAll for anything else (SWMM names
 *   are per-kind namespaces: a conduit may share its name with a node).
 */
quint8 kindOfElementType(const QString &type)
{
    if (type == QLatin1String("Node"))
        return SWMMModelLayer::kKindNode;
    if (type == QLatin1String("Link"))
        return SWMMModelLayer::kKindLink;
    if (type == QLatin1String("Subcatchment"))
        return SWMMModelLayer::kKindCatch;
    if (type == QLatin1String("RainGage"))
        return SWMMModelLayer::kKindGage;
    return SWMMModelLayer::kKindAll;
}
} // namespace

OpenSWMMVisMapToolIdentify::OpenSWMMVisMapToolIdentify(IMapSurface *canvas, QObject *parent)
    : OpenSWMMVisMapTool(QStringLiteral("Identify"), canvas, parent)
{
}

QCursor OpenSWMMVisMapToolIdentify::cursor() const
{
    return Qt::WhatsThisCursor;
}

double OpenSWMMVisMapToolIdentify::mapTolerance() const
{
    return m_tolerance;
}

void OpenSWMMVisMapToolIdentify::setMapTolerance(double tolerance)
{
    m_toleranceSet = true;
    if (!qFuzzyCompare(m_tolerance, tolerance)) {
        m_tolerance = tolerance;
        emit mapToleranceChanged(tolerance);
    }
}

bool OpenSWMMVisMapToolIdentify::queryAllLayers() const
{
    return m_queryAll;
}

void OpenSWMMVisMapToolIdentify::setQueryAllLayers(bool all)
{
    if (m_queryAll != all) {
        m_queryAll = all;
        emit queryAllLayersChanged(all);
    }
}

void OpenSWMMVisMapToolIdentify::activate()
{
    m_hasResult = false;
    OpenSWMMVisMapTool::activate();
}

void OpenSWMMVisMapToolIdentify::deactivate()
{
    m_hasResult = false;
    OpenSWMMVisMapTool::deactivate();
}

void OpenSWMMVisMapToolIdentify::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_canvas)
        return;

    toMapCoords(event->pos().x(), event->pos().y(), m_lastX, m_lastY);
    m_hasResult = true;

    // 3D globe viewer P5.4 (R8): a surface that knows what it drew under the pixel names the
    // mesh cell there, where the map point under the pixel lies on the terrain over the bed.
    const std::optional<MapSurfacePick> picked = m_canvas->pickFeatureAt(event->pos());

    const QList<OpenSWMMVisLayer *> &layers = m_canvas->layers();

    // Owner 2026-12-09 (Identify on the ribbon): the Select tool's click tolerance, so a click on
    // a node's glyph names it; a set map tolerance keeps its meaning.
    double tolerance = m_tolerance;
    if (!m_toleranceSet) {
        double markerFloorPx = 0.0;
        for (OpenSWMMVisLayer *layer : layers)
            if (auto *model = qobject_cast<SWMMModelLayer *>(layer); model && model->isVisible())
                markerFloorPx = std::max(markerFloorPx, model->maxMarkerHalfBoundPx());
        const double px = std::max(double(PreferencesManager::instance()->clickTolerancePx()),
                                   markerFloorPx + 4.0);
        double x2 = 0.0, y2 = 0.0;
        toMapCoords(event->pos().x() + px, event->pos().y() + px, x2, y2);
        tolerance = std::max({tolerance, std::abs(x2 - m_lastX), std::abs(y2 - m_lastY)});
    }

    QList<IdentifyResult> results;

    // Iterate top-down (highest index = topmost visible layer first)
    for (int i = layers.size() - 1; i >= 0; --i) {
        OpenSWMMVisLayer *layer = layers.at(i);
        if (!layer->isVisible())
            continue;

        IdentifyResult result;
        result.layerName = layer->name();

        if (auto *vl = qobject_cast<GISVectorLayer *>(layer)) {
            result.features = vl->identifyAt(m_lastX, m_lastY, m_canvas->canvasSRS(), tolerance);
        } else if (auto *ml = qobject_cast<SWMMModelLayer *>(layer)) {
            // The object the surface drew under the pixel (3D), else the one the map search
            // finds; either way its full typed map, as a selection shows it in Properties.
            const bool pickedHere = picked && picked->layer == ml && !picked->name.isEmpty();
            const QVariantMap hit =
                pickedHere ? QVariantMap{} : ml->identifyAt(m_lastX, m_lastY, tolerance);
            const QString name =
                pickedHere ? picked->name : hit.value(QStringLiteral("elementName")).toString();
            const QString type = pickedHere ? picked->elementType
                                            : hit.value(QStringLiteral("elementType")).toString();
            QVariantMap feat =
                name.isEmpty() ? QVariantMap{} : ml->identifyByName(name, kindOfElementType(type));
            if (feat.isEmpty())
                feat = hit;
            if (!feat.isEmpty())
                result.features.append(feat);
        } else if (auto *results2D = qobject_cast<SWMM2DResultsLayer *>(layer)) {
            const bool pickedHere = picked && picked->layer == results2D &&
                                    picked->elementType == QLatin1String("Cell");
            // The layer's scene is the canvas CRS with y down.
            const int cell = pickedHere ? picked->name.toInt()
                                        : results2D->pickCellAt(QPointF(m_lastX, -m_lastY));
            const QVariantMap feat = results2D->identifyCell(cell);
            if (!feat.isEmpty())
                result.features.append(feat);
        } else if (auto *output = qobject_cast<SWMMResultsLayer *>(layer)) {
            // Owner 2026-12-10 (R3): with its model hidden, the results layer answers for it, as
            // it selects for it (R1, R2): the object the 3D surface drew under the pixel, else
            // the one its shown rows draw within the tolerance, with the result values at the
            // current step. A shown model answers itself, through its own branch above.
            SWMMModelLayer *model = output->modelLayer();
            if (model && !model->isVisible()) {
                const bool pickedHere = picked && picked->layer == model && !picked->name.isEmpty();
                const SWMMModelLayer::PickResult hit =
                    pickedHere ? SWMMModelLayer::PickResult{}
                               : output->pickAt(m_lastX, m_lastY, tolerance);
                const QString name = pickedHere ? picked->name : hit.valid ? hit.name : QString();
                const quint8 kind = pickedHere ? kindOfElementType(picked->elementType)
                                               : SWMMModelLayer::kindBitForCategory(hit.cat);
                const QVariantMap feat =
                    name.isEmpty() ? QVariantMap{} : output->identifyByName(name, kind);
                if (!feat.isEmpty())
                    result.features.append(feat);
            }
        }

        if (!result.features.isEmpty()) {
            results.append(result);
            if (!m_queryAll)
                break; // Only query topmost layer
        }
    }

    emit identifyResult(results);
    // Identify only paints an overlay marker on the picked location — no
    // raster reload or scene rebuild.
    m_canvas->invalidate(IMapSurface::Overlay, QStringLiteral("identify-tool"));
}

void OpenSWMMVisMapToolIdentify::paint(QPainter *painter, const MapExtent &,
                                       const SpatialReferenceSystem *)
{
    if (!m_hasResult || !m_canvas)
        return;

    int px, py;
    toPixelCoords(m_lastX, m_lastY, px, py);

    const int r = 8;
    painter->save();
    painter->setPen(QPen(Qt::red, 2));
    painter->drawLine(px - r, py, px + r, py);
    painter->drawLine(px, py - r, px, py + r);
    painter->drawEllipse(QPoint(px, py), r / 2, r / 2);
    painter->restore();
}
