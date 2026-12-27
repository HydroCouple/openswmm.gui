/**
 * @file      engineobjectdescriber.h
 * @brief     What the change views ask about an object, answered from the open model's engine.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef ENGINEOBJECTDESCRIBER_H
#define ENGINEOBJECTDESCRIBER_H

#include "history/changesetmodel.h"

#include <openswmm/engine/openswmm_engine.h>

#include <QPolygonF>
#include <QRectF>
#include <QStringList>
#include <QVector>

#include <functional>

namespace openswmmvis::history
{

/**
 * @brief Answer the change views from the working copy's engine.
 * @details The engine is asked at each call (GUI thread), so the answers follow edits; a null
 *   engine answers nothing. A removed object is no longer in the working copy, so
 *   removedSummary is left empty.
 * @param[in] engine Returns the open model's engine, or null.
 */
ObjectDescriber engineObjectDescriber(std::function<SWMM_Engine()> engine);

/// The model's network as plain shapes, for a small preview, in model coordinates.
struct NetworkSketch {
    QVector<QPolygonF> areas; ///< Subcatchment outlines.
    QVector<QPolygonF> lines; ///< Links, inlet to outlet through their vertices.
    QVector<QPointF> points;  ///< Nodes.

    QRectF extent() const;
};

/// Every subcatchment, link and node of @p engine's model that has a place on the map.
NetworkSketch engineNetworkSketch(SWMM_Engine engine);

/// "ft" or "m" from the model's MAP_UNITS; empty for degrees, none or no engine.
QString engineMapUnits(SWMM_Engine engine);

/// The engine's flow units (0 CFS ... 5 MLD); 0 without an engine.
int engineFlowUnits(SWMM_Engine engine);

/// The IDs of @p engine's nodes or links (@p kind "node" or "link"); empty for another kind.
QStringList engineObjectIds(SWMM_Engine engine, const QString &kind);

} // namespace openswmmvis::history

#endif // ENGINEOBJECTDESCRIBER_H
