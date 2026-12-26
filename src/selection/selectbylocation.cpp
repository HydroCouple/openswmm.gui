/**
 * @file      selectbylocation.cpp
 * @brief     Select by Location: the geometry snapshot and the spatial tests.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "selection/selectbylocation.h"

#include "core/crsreproject.h"
#include "layers/gisobjectref.h"
#include "layers/gisvectorlayer.h"
#include "layers/meshspatialgrid.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/imapsurface.h"
#include "map/spatialreferencesystem.h"
#include "mesh/meshobjectref.h"
#include "mesh/meshresult.h"

#include <ogr_api.h>
#include <ogr_geometry.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <QCoreApplication>
#include <QPair>

#include <algorithm>
#include <cmath>
#include <limits>

namespace openswmmvis::selection
{

namespace
{

using Query = SelectByLocationQuery;
using Shape = SelectByLocationShape;
using Kind = Query::TargetKind;

constexpr int kProgressEvery = 256;

/*! Bounding box of @p points as closed intervals: a point or an axis-aligned segment gives a
 *  zero-width or zero-height box, which is still a box here (QRectF would call it null). */
QRectF bboxOf(const QVector<QPointF> &points)
{
    double minX = std::numeric_limits<double>::infinity(), minY = minX;
    double maxX = -std::numeric_limits<double>::infinity(), maxY = maxX;
    for (const QPointF &p : points) {
        if (!std::isfinite(p.x()) || !std::isfinite(p.y()))
            continue;
        minX = std::min(minX, p.x());
        maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y());
        maxY = std::max(maxY, p.y());
    }
    if (!(minX <= maxX && minY <= maxY))
        return QRectF(QPointF(std::nan(""), std::nan("")), QSizeF(0, 0));
    return QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
}

/*! Closed-interval overlap: unlike QRectF::intersects, a point or a segment on the edge of
 *  @p a overlaps it. */
bool overlaps(const QRectF &a, const QRectF &b)
{
    return a.left() <= b.right() && b.left() <= a.right() && a.top() <= b.bottom() &&
           b.top() <= a.bottom();
}

QRectF bboxOf(const OGRGeometry &g)
{
    OGREnvelope env;
    g.getEnvelope(&env);
    return QRectF(QPointF(env.MinX, env.MinY), QPointF(env.MaxX, env.MaxY));
}

std::shared_ptr<OGRGeometry> own(OGRGeometry *g)
{
    return std::shared_ptr<OGRGeometry>(g, [](OGRGeometry *p) {
        if (p)
            OGRGeometryFactory::destroyGeometry(p);
    });
}

/*! Build the OGR geometry of a point/line/polygon shape (a GIS shape returns its own). */
std::shared_ptr<OGRGeometry> toOgr(const Shape &s)
{
    switch (s.geometry) {
    case Shape::Geometry::Ogr:
        return s.ogr;
    case Shape::Geometry::Point: {
        if (s.points.isEmpty())
            return {};
        return own(new OGRPoint(s.points.first().x(), s.points.first().y()));
    }
    case Shape::Geometry::Line: {
        if (s.points.size() < 2)
            return {};
        auto *line = new OGRLineString;
        line->setNumPoints(int(s.points.size()));
        for (int i = 0; i < s.points.size(); ++i)
            line->setPoint(i, s.points[i].x(), s.points[i].y());
        return own(line);
    }
    case Shape::Geometry::Polygon: {
        if (s.points.size() < 3)
            return {};
        auto *ring = new OGRLinearRing;
        ring->setNumPoints(int(s.points.size()));
        for (int i = 0; i < s.points.size(); ++i)
            ring->setPoint(i, s.points[i].x(), s.points[i].y());
        ring->closeRings();
        auto *poly = new OGRPolygon;
        poly->addRingDirectly(ring);
        return own(poly);
    }
    }
    return {};
}

Shape pointShape(const SWMMObjectRef &ref, int kind, const QPointF &p)
{
    Shape s;
    s.ref = ref;
    s.kind = kind;
    s.geometry = Shape::Geometry::Point;
    s.points = {p};
    s.bbox = QRectF(p, QSizeF(0, 0));
    return s;
}

Shape pathShape(const SWMMObjectRef &ref, int kind, QVector<QPointF> points, bool polygon)
{
    Shape s;
    s.ref = ref;
    s.kind = kind;
    s.geometry = polygon ? Shape::Geometry::Polygon : Shape::Geometry::Line;
    s.bbox = bboxOf(points);
    s.points = std::move(points);
    return s;
}

bool finite(const QRectF &r)
{
    return std::isfinite(r.left()) && std::isfinite(r.top()) && std::isfinite(r.right()) &&
           std::isfinite(r.bottom());
}

// ---------------------------------------------------------------------------
// Model objects
// ---------------------------------------------------------------------------

SWMMObjectRef::ObjectType objectTypeForKindBit(quint8 bit)
{
    if (bit == SWMMModelLayer::kKindNode)
        return SWMMObjectRef::Node;
    if (bit == SWMMModelLayer::kKindLink)
        return SWMMObjectRef::Link;
    if (bit == SWMMModelLayer::kKindCatch)
        return SWMMObjectRef::Subcatchment;
    return SWMMObjectRef::RainGage;
}

int kindIndexForKindBit(quint8 bit)
{
    if (bit == SWMMModelLayer::kKindNode)
        return int(Kind::Nodes);
    if (bit == SWMMModelLayer::kKindLink)
        return int(Kind::Links);
    if (bit == SWMMModelLayer::kKindCatch)
        return int(Kind::Subcatchments);
    return int(Kind::RainGages);
}

quint8 kindBitForTarget(Kind kind)
{
    switch (kind) {
    case Kind::Nodes:
        return SWMMModelLayer::kKindNode;
    case Kind::Links:
        return SWMMModelLayer::kKindLink;
    case Kind::Subcatchments:
        return SWMMModelLayer::kKindCatch;
    case Kind::RainGages:
        return SWMMModelLayer::kKindGage;
    default:
        return 0;
    }
}

/*! Every model object of the kinds in @p kinds as a shape in the canvas CRS; with
 *  @p selectedOnly, only the layer's own selected elements of those kinds. */
void appendModelShapes(QVector<Shape> &out, const SWMMModelLayer *layer, quint8 kinds,
                       bool selectedOnly)
{
    if (!layer)
        return;
    QHash<QString, quint8> selected;
    if (selectedOnly)
        for (const SWMMModelLayer::SelectedElement &e : layer->selectedElements())
            selected[e.name] |= e.kinds;
    const QSet<QString> hidden = layer->hiddenObjects();
    const auto toCanvas = [layer](QVector<QPointF> pts) {
        for (QPointF &p : pts) {
            double cx = p.x(), cy = p.y();
            layer->transformLayerToCanvas(p.x(), p.y(), cx, cy);
            p = QPointF(cx, cy);
        }
        return pts;
    };
    for (int c = OpenSWMMVis::CatJunctions; c <= OpenSWMMVis::CatRainGages; ++c) {
        const auto cat = SWMMModelLayer::Category(c);
        const quint8 bit = SWMMModelLayer::kindBitForCategory(cat);
        if (!(bit & kinds))
            continue;
        const SWMMObjectRef::ObjectType type = objectTypeForKindBit(bit);
        const int kindIndex = kindIndexForKindBit(bit);
        const int n = layer->categoryCount(cat);
        for (int row = 0; row < n; ++row) {
            const QString name = layer->objectNameAt(cat, row);
            if (name.isEmpty() || hidden.contains(name))
                continue;
            if (selectedOnly && !(selected.value(name) & bit))
                continue;
            const int idx = layer->soaIndexAt(cat, row);
            const SWMMObjectRef ref(type, name);
            if (bit == SWMMModelLayer::kKindNode || bit == SWMMModelLayer::kKindGage) {
                double x = 0, y = 0;
                const bool ok = bit == SWMMModelLayer::kKindNode
                                    ? layer->cachedNodeCoord(idx, &x, &y)
                                    : layer->cachedGageCoord(idx, &x, &y);
                if (!ok)
                    continue;
                double cx = x, cy = y;
                layer->transformLayerToCanvas(x, y, cx, cy);
                out.append(pointShape(ref, kindIndex, QPointF(cx, cy)));
            } else if (bit == SWMMModelLayer::kKindLink) {
                QVector<QPointF> pts = toCanvas(layer->cachedLinkPolyline(idx));
                if (pts.size() < 2)
                    continue;
                out.append(pathShape(ref, kindIndex, std::move(pts), false));
            } else {
                QVector<QPointF> pts = toCanvas(layer->cachedSubcatchVertices(idx));
                if (pts.size() < 3)
                    continue;
                out.append(pathShape(ref, kindIndex, std::move(pts), true));
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 2D mesh
// ---------------------------------------------------------------------------

struct MeshFrame {
    QVector<QPointF> vertices; ///< Mesh vertices in the canvas CRS.
    QString layerKey;
    QString sourcePath;
};

MeshFrame meshFrame(const SWMM2DMeshLayer *layer, const SpatialReferenceSystem *canvasSRS,
                    QStringList *notes)
{
    MeshFrame frame;
    frame.sourcePath = layer->sourcePath();
    frame.layerKey = mesh::MeshObjectRef::layerKey(frame.sourcePath);
    const mesh::MeshResult &m = layer->mesh();
    frame.vertices.reserve(m.vertices.size());
    std::vector<double> xs, ys;
    xs.reserve(m.vertices.size());
    ys.reserve(m.vertices.size());
    for (const mesh::MeshVertex &v : m.vertices) {
        xs.push_back(v.xy.x());
        ys.push_back(v.xy.y());
    }
    OGRCoordinateTransformation *ct = nullptr;
    if (layer->srs() && canvasSRS)
        ct = layer->srs()->createTransformationTo(*canvasSRS);
    else if (!layer->srs() && canvasSRS && notes)
        notes->append(QCoreApplication::translate("SelectByLocation",
                                                  "%1 declares no CRS; its coordinates are "
                                                  "taken to be in the map's CRS.")
                          .arg(layer->name()));
    if (ct && !xs.empty())
        CRSReproject::transformPointsInPlace(ct, xs.data(), ys.data(), int(xs.size()));
    if (ct)
        OGRCoordinateTransformation::DestroyCT(ct);
    for (size_t i = 0; i < xs.size(); ++i)
        frame.vertices.append(QPointF(xs[i], ys[i]));
    return frame;
}

void appendMeshCells(QVector<Shape> &out, const SWMM2DMeshLayer *layer, const MeshFrame &frame,
                     const QSet<int> *onlyCells)
{
    const mesh::MeshResult &m = layer->mesh();
    for (int t = 0; t < m.triangles.size(); ++t) {
        if (onlyCells && !onlyCells->contains(t))
            continue;
        const mesh::MeshTriangle &tri = m.triangles[t];
        QVector<QPointF> pts;
        const int n = tri.vertexCount();
        for (int k = 0; k < n; ++k) {
            const int v = tri.vertex(k);
            if (v < 0 || v >= frame.vertices.size()) {
                pts.clear();
                break;
            }
            pts.append(frame.vertices[v]);
        }
        if (pts.size() < 3)
            continue;
        out.append(pathShape(mesh::MeshObjectRef::cell(frame.sourcePath, t), int(Kind::MeshCells),
                             std::move(pts), true));
    }
}

void appendMeshVertices(QVector<Shape> &out, const MeshFrame &frame)
{
    for (int v = 0; v < frame.vertices.size(); ++v)
        out.append(pointShape(mesh::MeshObjectRef::vertex(frame.sourcePath, v),
                              int(Kind::MeshVertices), frame.vertices[v]));
}

void appendMeshEdges(QVector<Shape> &out, const SWMM2DMeshLayer *layer, const MeshFrame &frame)
{
    const mesh::MeshResult &m = layer->mesh();
    QSet<QPair<int, int>> seen;
    for (int t = 0; t < m.triangles.size(); ++t) {
        const mesh::MeshTriangle &tri = m.triangles[t];
        const int n = tri.vertexCount();
        for (int k = 0; k < n; ++k) {
            const int a = tri.vertex(k), b = tri.vertex((k + 1) % n);
            if (a < 0 || b < 0 || a >= frame.vertices.size() || b >= frame.vertices.size())
                continue;
            const QPair<int, int> key(std::min(a, b), std::max(a, b));
            if (seen.contains(key))
                continue; // the shared edge belongs to the first cell that lists it
            seen.insert(key);
            out.append(pathShape(mesh::MeshObjectRef::edge(frame.sourcePath, t, k),
                                 int(Kind::MeshEdges), {frame.vertices[a], frame.vertices[b]},
                                 false));
        }
    }
}

// ---------------------------------------------------------------------------
// GIS / feature layers
// ---------------------------------------------------------------------------

void appendFeatureShapes(QVector<Shape> &out, GISVectorLayer *layer,
                         const SpatialReferenceSystem *canvasSRS, bool selectedOnly)
{
    OGRLayer *ol = layer ? layer->ogrLayer() : nullptr;
    if (!ol)
        return;
    const QSet<long long> selected = selectedOnly ? layer->selectedFeatureIds() : QSet<long long>();
    OGRCoordinateTransformation *ct = layer->layerToCanvasTransform(canvasSRS);
    const QString layerId = layer->layerId();
    // Leave the layer's spatial filter as the map set it.
    OGRGeometry *savedFilter = ol->GetSpatialFilter() ? ol->GetSpatialFilter()->clone() : nullptr;
    ol->SetSpatialFilter(nullptr);
    ol->ResetReading();
    while (OGRFeature *f = ol->GetNextFeature()) {
        const long long fid = static_cast<long long>(f->GetFID());
        const OGRGeometry *g = f->GetGeometryRef();
        if ((!selectedOnly || selected.contains(fid)) && g && !g->IsEmpty()) {
            OGRGeometry *copy = g->clone();
            if (ct)
                copy->transform(ct);
            Shape s;
            s.ref = GisObjectRef::feature(layerId, fid);
            s.kind = int(Kind::Features);
            s.geometry = Shape::Geometry::Ogr;
            s.bbox = bboxOf(*copy);
            s.ogr = own(copy);
            out.append(std::move(s));
        }
        OGRFeature::DestroyFeature(f);
    }
    ol->SetSpatialFilter(savedFilter);
    if (savedFilter)
        OGRGeometryFactory::destroyGeometry(savedFilter);
}

template <class T> T *layerById(IMapSurface *canvas, const QString &id)
{
    if (!canvas)
        return nullptr;
    for (OpenSWMMVisLayer *layer : canvas->layers())
        if (auto *typed = qobject_cast<T *>(layer); typed && typed->layerId() == id)
            return typed;
    return nullptr;
}

SWMMModelLayer *modelLayer(IMapSurface *canvas)
{
    if (!canvas)
        return nullptr;
    for (OpenSWMMVisLayer *layer : canvas->layers())
        if (auto *model = qobject_cast<SWMMModelLayer *>(layer))
            return model;
    return nullptr;
}

/*! A prepared GEOS geometry when GDAL offers one, else nothing. */
struct Prepared {
    OGRPreparedGeometryH handle = nullptr;
    explicit Prepared(OGRGeometry *g)
    {
        if (g && OGRHasPreparedGeometrySupport())
            handle = OGRCreatePreparedGeometry(OGRGeometry::ToHandle(g));
    }
    ~Prepared()
    {
        if (handle)
            OGRDestroyPreparedGeometry(handle);
    }
    Prepared(const Prepared &) = delete;
    Prepared &operator=(const Prepared &) = delete;
};

bool intersects(const Prepared &prep, OGRGeometry *source, OGRGeometry *target)
{
    return prep.handle ? OGRPreparedGeometryIntersects(prep.handle, OGRGeometry::ToHandle(target))
                       : source->Intersects(target);
}

bool contains(const Prepared &prep, OGRGeometry *source, OGRGeometry *target)
{
    return prep.handle ? OGRPreparedGeometryContains(prep.handle, OGRGeometry::ToHandle(target))
                       : source->Contains(target);
}

} // namespace

// ===========================================================================

SelectByLocationSnapshot SelectByLocationEngine::snapshot(const SelectByLocationQuery &query,
                                                          IMapSurface *canvas,
                                                          SelectionManager *selection)
{
    SelectByLocationSnapshot snap;
    snap.query = query;
    const SpatialReferenceSystem *canvasSRS = canvas ? canvas->canvasSRS() : nullptr;

    // ---- Sources ---------------------------------------------------------
    switch (query.sourceKind) {
    case Query::SourceKind::FeatureLayer:
        if (auto *layer = layerById<GISVectorLayer>(canvas, query.sourceLayerId))
            appendFeatureShapes(snap.sources, layer, canvasSRS, query.selectedOnly);
        else
            snap.notes.append(QCoreApplication::translate(
                "SelectByLocation", "The source layer is no longer on the map."));
        break;
    case Query::SourceKind::ModelObjects:
        appendModelShapes(snap.sources, modelLayer(canvas), query.sourceModelKinds,
                          query.selectedOnly);
        break;
    case Query::SourceKind::MeshCells:
        if (auto *layer = layerById<SWMM2DMeshLayer>(canvas, query.sourceLayerId)) {
            const MeshFrame frame = meshFrame(layer, canvasSRS, &snap.notes);
            QSet<int> onlyCells;
            if (query.selectedOnly && selection) {
                for (const SWMMObjectRef &ref : selection->selection()) {
                    QString key;
                    int tri = -1;
                    if (ref.objectType == SWMMObjectRef::MeshCell &&
                        mesh::MeshObjectRef::parseCell(ref, &key, &tri) && key == frame.layerKey)
                        onlyCells.insert(tri);
                }
            }
            appendMeshCells(snap.sources, layer, frame, query.selectedOnly ? &onlyCells : nullptr);
        } else {
            snap.notes.append(QCoreApplication::translate(
                "SelectByLocation", "The source mesh is no longer on the map."));
        }
        break;
    }

    // ---- Targets ---------------------------------------------------------
    quint8 modelKinds = 0;
    for (const Query::Target &t : query.targets)
        modelKinds |= kindBitForTarget(t.kind);
    if (modelKinds)
        appendModelShapes(snap.targets, modelLayer(canvas), modelKinds, false);
    QHash<QString, MeshFrame> frames;
    for (const Query::Target &t : query.targets) {
        if (t.kind == Kind::MeshCells || t.kind == Kind::MeshVertices ||
            t.kind == Kind::MeshEdges) {
            auto *layer = layerById<SWMM2DMeshLayer>(canvas, t.layerId);
            if (!layer)
                continue;
            if (!frames.contains(t.layerId))
                frames.insert(t.layerId, meshFrame(layer, canvasSRS, &snap.notes));
            const MeshFrame &frame = frames[t.layerId];
            if (t.kind == Kind::MeshCells)
                appendMeshCells(snap.targets, layer, frame, nullptr);
            else if (t.kind == Kind::MeshVertices)
                appendMeshVertices(snap.targets, frame);
            else
                appendMeshEdges(snap.targets, layer, frame);
        } else if (t.kind == Kind::Features) {
            appendFeatureShapes(snap.targets, layerById<GISVectorLayer>(canvas, t.layerId),
                                canvasSRS, false);
        }
    }
    return snap;
}

SelectByLocationResult SelectByLocationEngine::run(const SelectByLocationSnapshot &snap,
                                                   const std::function<bool(int, int)> &progress)
{
    SelectByLocationResult result;
    result.notes = snap.notes;
    const Query &q = snap.query;
    if (snap.sources.isEmpty() || snap.targets.isEmpty())
        return result;
    const bool byDistance = q.predicate == Query::Predicate::WithinDistance;
    const double grow = byDistance ? std::max(0.0, q.distance) : 0.0;

    // Broad phase: the targets' boxes in a grid, queried by each source's box. Points and
    // axis-aligned segments get a sliver of area so the grid keeps them; an index the grid
    // cannot build (every target a point) falls back to testing every target.
    QRectF extent;
    for (const Shape &t : snap.targets)
        if (finite(t.bbox))
            extent = extent.isValid() ? extent.united(t.bbox) : t.bbox;
    const double eps = std::max(1e-9, 1e-7 * std::max(extent.width(), extent.height()));
    QVector<QRectF> boxes;
    boxes.reserve(snap.targets.size());
    for (const Shape &t : snap.targets)
        boxes.append(finite(t.bbox) ? t.bbox.adjusted(-eps, -eps, eps, eps)
                                    : QRectF(0.0, 0.0, -1.0, -1.0)); // negative: the grid skips it
    MeshSpatialGrid grid;
    grid.rebuild(boxes);
    QVector<int> everyTarget;
    if (grid.isEmpty()) {
        everyTarget.resize(snap.targets.size());
        for (int i = 0; i < everyTarget.size(); ++i)
            everyTarget[i] = i;
    }

    QVector<std::shared_ptr<OGRGeometry>> targetGeoms(snap.targets.size());
    QVector<std::shared_ptr<OGRGeometry>> targetCentroids(snap.targets.size());
    QVector<bool> matched(snap.targets.size(), false);
    const int total = int(snap.targets.size());
    int tests = 0;
    for (const Shape &src : snap.sources) {
        std::shared_ptr<OGRGeometry> sourceGeom = toOgr(src);
        if (!sourceGeom || !finite(src.bbox))
            continue;
        Prepared prepared(sourceGeom.get());
        const QRectF window = src.bbox.adjusted(-grow - eps, -grow - eps, grow + eps, grow + eps);
        const QVector<int> candidates = grid.isEmpty() ? everyTarget : grid.query(window);
        for (int i : candidates) {
            if (i < 0 || i >= snap.targets.size() || matched[i])
                continue;
            const Shape &tgt = snap.targets[i];
            if (!finite(tgt.bbox) || !overlaps(window, tgt.bbox))
                continue;
            if (!targetGeoms[i])
                targetGeoms[i] = toOgr(tgt);
            OGRGeometry *tg = targetGeoms[i].get();
            if (!tg)
                continue;
            bool hit = false;
            switch (q.predicate) {
            case Query::Predicate::Intersects:
                hit = intersects(prepared, sourceGeom.get(), tg);
                break;
            case Query::Predicate::Within:
                hit = contains(prepared, sourceGeom.get(), tg);
                break;
            case Query::Predicate::CentroidWithin: {
                // A cell or link straddling the source's edge counts only when its
                // center is inside; a point target is its own centroid.
                if (!targetCentroids[i]) {
                    auto centroid = std::make_shared<OGRPoint>();
                    if (tg->Centroid(centroid.get()) == OGRERR_NONE && !centroid->IsEmpty())
                        targetCentroids[i] = centroid;
                }
                hit = targetCentroids[i] &&
                      contains(prepared, sourceGeom.get(), targetCentroids[i].get());
                break;
            }
            case Query::Predicate::Contains:
                hit = tg->Contains(sourceGeom.get());
                break;
            case Query::Predicate::WithinDistance:
                hit = sourceGeom->Distance(tg) <= q.distance;
                break;
            }
            if (hit) {
                matched[i] = true;
                result.refs.insert(tgt.ref);
                result.countByKind[tgt.kind] += 1;
            }
            if (++tests % kProgressEvery == 0 && progress && !progress(tests, total)) {
                result.cancelled = true;
                result.tested = tests;
                return result;
            }
        }
    }
    result.tested = tests;
    return result;
}

} // namespace openswmmvis::selection
