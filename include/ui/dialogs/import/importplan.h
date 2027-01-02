/**
 * @file      importplan.h
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — dry-run plan PODs shared by the planner (pure), the
 *            preview model, and the executor.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * FEATURE_LAYER_TO_SWMM_IMPORT — dry-run plan PODs shared by the
 * planner (pure), the preview model, and the executor. Pure Qt Core.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTPLAN_H
#define OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTPLAN_H

#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

namespace openswmmvis::import
{

/*! Per-feature planned outcome. */
struct PlannedItem {
    enum class Action { Create, Update, Skip, Error };

    long long fid = -1; ///< source OGR FID
    QString name;       ///< resolved unique identifier
    Action action = Action::Skip;
    QStringList messages; ///< human-readable notes/errors

    // Resolved payload, all coordinates in the MODEL layer CRS ---------
    double x = 0.0, y = 0.0;           ///< point kinds
    QString fromNode, toNode;          ///< link kinds
    QVector<QPointF> interiorVertices; ///< link kinds
    QVector<QPointF> autoNodePos;      ///< junctions to create first
    QStringList autoNodeNames;         ///< parallel to autoNodePos
    /// Parallel to autoNodePos: invert elevation and max depth from the terrain pass (model
    /// units); NaN (or a shorter vector) leaves the junction's creation default.
    QVector<double> autoNodeInverts, autoNodeMaxDepths;
    QVariantMap attributeValues; ///< targetKey → coerced value
    /// Create only: rows that take their value from the terrain. attributeValues holds the
    /// row's default value (if any) until applyTerrainDerivations replaces it.
    QStringList terrainKeys;

    // Update-only extras ----------------------------------------------
    bool geometryDiffers = false; ///< incoming geometry ≠ existing
    bool endpointsDiffer = false; ///< links: resolved from/to ≠ existing
};

struct ImportPlan {
    QVector<PlannedItem> items;
    int createCount = 0, updateCount = 0, skipCount = 0, errorCount = 0;

    /**
     * @brief Zero and recompute four action counters by iterating current items, preserving all
     *   item payloads/messages/order.
     * @note No target/source query or validation; invalid cast Action values match no switch case
     *   and do not count. Integer counters assume collection fits int.
     */
    void recount()
    {
        createCount = updateCount = skipCount = errorCount = 0;
        for (const PlannedItem &it : items) {
            switch (it.action) {
            case PlannedItem::Action::Create:
                ++createCount;
                break;
            case PlannedItem::Action::Update:
                ++updateCount;
                break;
            case PlannedItem::Action::Skip:
                ++skipCount;
                break;
            case PlannedItem::Action::Error:
                ++errorCount;
                break;
            }
        }
    }
};

} // namespace openswmmvis::import

#endif // OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTPLAN_H
