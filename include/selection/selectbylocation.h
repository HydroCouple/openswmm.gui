/**
 * @file      selectbylocation.h
 * @brief     Select by Location: pick objects of some layers by their spatial relation to the
 *            features of another (the GIS "select by location" operation).
 *
 * The query names the target kinds (model nodes, links, subcatchments and rain gages; a mesh's
 * cells, vertices or edges; a feature layer's features), the relation (intersects, within,
 * contains, within a distance) and the source (a feature layer, model objects or mesh cells,
 * optionally only their selected ones). A target matches when ANY source feature satisfies the
 * relation, as in QGIS. Everything is compared in the canvas CRS.
 *
 * Two steps keep the layers on the GUI thread: snapshot() copies the geometries it needs into
 * plain data, run() tests them (on a worker thread if the caller wants) and returns the refs to
 * put on the SelectionManager with the query's mode.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SELECTION_SELECTBYLOCATION_H
#define OPENSWMMVIS_SELECTION_SELECTBYLOCATION_H

#include "selection/selectionmanager.h"

#include <QHash>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

class IMapSurface;
class OGRGeometry;

namespace openswmmvis::selection
{

struct SelectByLocationQuery {
    enum class TargetKind {
        Nodes,
        Links,
        Subcatchments,
        RainGages,
        MeshCells,
        MeshVertices,
        MeshEdges,
        Features
    };
    /*! One set of objects to choose from: a model kind, or a kind on the layer @p layerId. */
    struct Target {
        TargetKind kind = TargetKind::Nodes;
        QString layerId; ///< Mesh or feature layer id; empty for the model kinds.
    };
    enum class Predicate {
        Intersects,     ///< The target and a source feature share any point.
        Within,         ///< The target lies entirely inside a source feature.
        CentroidWithin, ///< The target's centroid lies inside a source feature.
        Contains,       ///< The target entirely contains a source feature.
        WithinDistance  ///< The target is within @ref distance of a source feature.
    };
    enum class SourceKind { FeatureLayer, ModelObjects, MeshCells };

    QList<Target> targets;
    Predicate predicate = Predicate::Intersects;
    double distance = 0.0; ///< Canvas CRS units; WithinDistance only.
    SourceKind sourceKind = SourceKind::FeatureLayer;
    QString sourceLayerId; ///< The feature/vector or mesh layer the source features come from.
    quint8 sourceModelKinds = 0x0F; ///< SWMMModelLayer kind bits (ModelObjects sources).
    bool selectedOnly = false;      ///< Only the source layer's selected features.
    SelectionManager::Mode mode = SelectionManager::Replace;
};

/*! \brief A geometry copied out of a layer, in the canvas CRS. */
struct SelectByLocationShape {
    enum class Geometry { Point, Line, Polygon, Ogr };
    SWMMObjectRef ref;
    int kind = 0; ///< int(SelectByLocationQuery::TargetKind) for targets.
    QRectF bbox;
    Geometry geometry = Geometry::Point;
    QVector<QPointF> points;          ///< Point, Line or Polygon (closed ring not required).
    std::shared_ptr<OGRGeometry> ogr; ///< Geometry::Ogr: a feature's own geometry, transformed.
};

/*! \brief Everything run() needs, built on the GUI thread. */
struct SelectByLocationSnapshot {
    SelectByLocationQuery query;
    QVector<SelectByLocationShape> sources;
    QVector<SelectByLocationShape> targets;
    QStringList notes; ///< Layers assumed to share the canvas CRS, kinds with nothing to test.
};

struct SelectByLocationResult {
    QSet<SWMMObjectRef> refs;
    QHash<int, int> countByKind; ///< int(TargetKind) → matched count.
    QStringList notes;
    int tested = 0; ///< Targets that reached an exact test.
    bool cancelled = false;
};

class SelectByLocationEngine
{
public:
    /*! @brief Copy the source and target geometries of @p query from @p canvas's layers (GUI
     *  thread). "Selected only" sources read each layer's own selection; mesh cells come from
     *  @p selection, which may be null. */
    static SelectByLocationSnapshot snapshot(const SelectByLocationQuery &query,
                                             IMapSurface *canvas, SelectionManager *selection);

    /*! @brief Test every target against the sources. Safe on any thread: the snapshot is plain
     *  data. @p progress, called every few hundred exact tests with (done, total), returns false
     *  to cancel. */
    static SelectByLocationResult run(const SelectByLocationSnapshot &snapshot,
                                      const std::function<bool(int, int)> &progress = {});
};

} // namespace openswmmvis::selection

#endif // OPENSWMMVIS_SELECTION_SELECTBYLOCATION_H
