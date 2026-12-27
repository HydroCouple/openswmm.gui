/**
 * @file      swmm2dresultslayer.cpp
 * @brief     renders 2D surface-routing depth as a color-mapped overlay on the canvas.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Slice CF.MVP — 2D inundation results layer implementation. The graphics
 * item closely mirrors `SWMM2DMeshGraphicsItem` from
 * [src/layers/swmm2dmeshlayer.cpp]; only the per-triangle color function
 * differs (depth → inundation ramp instead of elevation → terrain ramp).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "layers/swmm2dresultslayer.h"
#include "render/sublayers/resultscalarsublayer.h"
#include "render/sublayers/watersurfacesublayer.h"
#include "render/sublayers/groundwatertablesublayer.h"
#include "render/classificationcolorsampler.h"
#include "render/qsg2drenderstats.h"
#include <QScopeGuard>
#include "render/smoothfillraster.h"

#include "contour/contourchain.h"
#include "contour/marchingtriangles.h"
#include "core/crsreproject.h"
#include "core/swmmdatetime.h"
#include "io/mesh2dderivedvariables.h"
#include "io/mesh2dh5reader.h"
#include "layers/vertexdepthreconstruct.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "mesh/meshcellgeom.h"

#include "render/ifeaturerenderer.h"
#include "render/labelpainter.h"
#include "render/renderers/graduatedrenderer.h"
// Slice B.5b — Rule Model mirror for 2D results layers.
#include "render/rastersymbollayers.h"
#include "render/renderers/singlesymbolrenderer.h"
#include "render/rule.h"
#include "render/rulestylesync.h"
#include "render/rulelist.h"
#include "render/symbollayer.h"
#include "render/symbolstyle.h"
// Slice Z.14-paint — polygon clip mask.
#include "render/maskclipresolver.h"
#include "render/markershape.h"
#include "scene/edgewalk.h"
#include "scene/meshsnapshot.h"
#include "ui/dialogs/ilayerstylesubject.h"

#include <QScopedValueRollback>
#include <QtConcurrent>
#include <QFutureWatcher>
#include <QDateTime>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QMultiHash>
#include <QPainter>
#include <QPainterPath>
#include <QCoreApplication>
#include <QPointer>
#include <QStyleOptionGraphicsItem>
#include <QtMath>
#include <QSemaphore>
#include <QThreadPool>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

// ---------------------------------------------------------------------------
// Inundation color ramp (2026-09-01) — mirrors the "Water Depth" builtin
// (RasterColorRamp::waterDepth): translucent near-white blue at barely-wet
// deepening to a fully opaque navy at maximum depth (user direction: deeper
// water = dark blue, shallower = lighter shade; the shoreline fades into
// the terrain beneath). Keep the two in sync — this copy serves the CPU
// paint path and the legend swatches.
// ---------------------------------------------------------------------------

namespace
{

struct Stop {
    double t;
    int r, g, b, a;
};
constexpr Stop kInundationStops[] = {
    {0.00, 0xf7, 0xfb, 0xff, 100}, // near-white blue, translucent
    {0.25, 0xc6, 0xdb, 0xef, 160}, // pale blue
    {0.50, 0x6b, 0xae, 0xd6, 210}, // mid blue
    {0.75, 0x21, 0x71, 0xb5, 240}, // strong blue
    {1.00, 0x08, 0x30, 0x6b, 255}, // deep navy, fully opaque
};

/**
 * @brief Below-cutoff/nonpositive-range returns transparent black; otherwise clamps normalized
 *   depth and linearly interpolates the water-depth stop RGBA.
 * @param[in] depth Physical depth meters.
 * @param[in] dry_depth Transparent cutoff meters.
 * @param[in] max_depth Upper ramp endpoint meters.
 * @param[out] r,g,b Replaced8-bit RGB components.
 * @param[out] a Replaced8-bit opacity.
 */
void inundationColorRgba(double depth, double dry_depth, double max_depth, int &r, int &g, int &b,
                         int &a)
{
    if (depth < dry_depth || max_depth <= dry_depth) {
        r = g = b = 0;
        a = 0;
        return;
    }
    const double t = std::clamp((depth - dry_depth) / (max_depth - dry_depth), 0.0, 1.0);
    constexpr int N = int(sizeof(kInundationStops) / sizeof(*kInundationStops));
    int i = 0;
    while (i < N - 2 && kInundationStops[i + 1].t <= t)
        ++i;
    const Stop &lo = kInundationStops[i];
    const Stop &hi = kInundationStops[i + 1];
    const double f = (hi.t > lo.t) ? (t - lo.t) / (hi.t - lo.t) : 0.0;
    r = int(std::lround(lo.r + f * (hi.r - lo.r)));
    g = int(std::lround(lo.g + f * (hi.g - lo.g)));
    b = int(std::lround(lo.b + f * (hi.b - lo.b)));
    // Alpha rides the ramp too: the shallow end is translucent by design.
    a = int(std::lround(lo.a + f * (hi.a - lo.a)));
}

// CF.2 — sequential velocity-magnitude ramp (Viridis-inspired). Distinct
// hues from the depth ramp so arrows read clearly against the wet fill.
constexpr Stop kVelocityStops[] = {
    {0.00, 0x44, 0x01, 0x54}, // dark purple
    {0.30, 0x35, 0x60, 0x8d}, // teal-blue
    {0.60, 0x21, 0x90, 0x8c}, // teal
    {0.85, 0x5e, 0xc9, 0x62}, // lime
    {1.00, 0xfd, 0xe7, 0x25}, // yellow
};

/**
 * @brief Clamps normalized speed and interpolates sequential velocity ramp; no alpha component.
 * @param[in] vmag Nonnegative physical speed m/s.
 * @param[in] max_v Speed upper endpoint m/s; tiny/nonpositive uses first stop.
 * @param[out] r,g,b Replaced8-bit RGB components.
 */
void velocityColorRgb(double vmag, double max_v, int &r, int &g, int &b)
{
    const double tv = (max_v > 1e-9) ? std::clamp(vmag / max_v, 0.0, 1.0) : 0.0;
    constexpr int N = int(sizeof(kVelocityStops) / sizeof(*kVelocityStops));
    int i = 0;
    while (i < N - 2 && kVelocityStops[i + 1].t <= tv)
        ++i;
    const Stop &lo = kVelocityStops[i];
    const Stop &hi = kVelocityStops[i + 1];
    const double f = (hi.t > lo.t) ? (tv - lo.t) / (hi.t - lo.t) : 0.0;
    r = int(std::lround(lo.r + f * (hi.r - lo.r)));
    g = int(std::lround(lo.g + f * (hi.g - lo.g)));
    b = int(std::lround(lo.b + f * (hi.b - lo.b)));
}

/**
 * @param[in] cell Four-slot cyclic connectivity; fourth nonnegative denotes quad.
 * @return Three or four based solely on fourth-slot sign, without validating IDs.
 */
int cellVertexCount(const std::array<int, 4> &cell)
{
    return cell[3] >= 0 ? 4 : 3;
}

/**
 * @param[in] cells Mutable original-cell connectivity.
 * @param[in] nVerts Available vertex slot count.
 * @return One after decrementing active IDs only when global minimum 1 and maximum nVerts prove the
 *   heuristic; otherwise zero unchanged. Padding preserved, does not validate
 *   duplicate/intermediate IDs.
 */
int normalizeOneBasedConnectivity(std::vector<std::array<int, 4>> &cells, int nVerts)
{
    if (cells.empty() || nVerts <= 0)
        return 0;

    int minIdx = std::numeric_limits<int>::max();
    int maxIdx = std::numeric_limits<int>::lowest();
    for (const auto &cell : cells) {
        const int nv = cellVertexCount(cell);
        for (int k = 0; k < nv; ++k) {
            minIdx = std::min(minIdx, cell[k]);
            maxIdx = std::max(maxIdx, cell[k]);
        }
    }

    if (minIdx != 1 || maxIdx != nVerts)
        return 0;

    for (auto &cell : cells) {
        const int nv = cellVertexCount(cell);
        for (int k = 0; k < nv; ++k)
            --cell[k];
    }
    return 1;
}

/**
 * @param[in] tri Three zero-based candidate vertex IDs.
 * @param[in] nVerts Available vertex count.
 * @return True only for pairwise distinct IDs in[0,nVerts); no geometric nondegeneracy test.
 */
bool triIndicesInRange(const std::array<int, 3> &tri, int nVerts)
{
    return tri[0] >= 0 && tri[0] < nVerts && tri[1] >= 0 && tri[1] < nVerts && tri[2] >= 0 &&
           tri[2] < nVerts && tri[0] != tri[1] && tri[1] != tri[2] && tri[2] != tri[0];
}

/**
 * @param[in] cell Three/four-slot connectivity with optional minus-one fourth padding.
 * @param[in] nVerts Available vertex count.
 * @return True only for distinct active IDs in[0,nVerts); does not validate cyclic ordering or
 *   shape.
 */
bool cellIndicesInRange(const std::array<int, 4> &cell, int nVerts)
{
    const int nv = cellVertexCount(cell);
    for (int k = 0; k < nv; ++k) {
        if (cell[k] < 0 || cell[k] >= nVerts)
            return false;
        for (int j = 0; j < k; ++j)
            if (cell[j] == cell[k])
                return false;
    }
    return true;
}

/**
 * @brief D5-O3 (2026-12-24): run fn(begin, end) over [0, n) in fixed 65,536-element blocks on the
 *   calling thread, lending blocks to global pool threads free right now (tryStart never queues), so
 *   the caller never waits for a queued task: a pool thread calling it cannot stall behind other
 *   work or deadlock the pool (meshsnapshot.cpp's water placement does the same).
 * @param[in] n Element count.
 * @param[in] parallel False runs every block in order on the calling thread.
 * @param[in] fn Writes only to elements of its own block and reads shared data that is not
 *   modified meanwhile, so the result does not depend on scheduling or thread count.
 */
template <class Fn> void forBlocksHere(size_t n, bool parallel, Fn &&fn)
{
    constexpr size_t block = 65536;
    if (!parallel || n <= block) {
        fn(size_t(0), n);
        return;
    }
    const size_t blocks = (n + block - 1) / block;
    std::atomic<size_t> next{0};
    const auto work = [&] {
        for (size_t b = next.fetch_add(1); b < blocks; b = next.fetch_add(1))
            fn(b * block, std::min(n, (b + 1) * block));
    };
    QSemaphore done;
    int helpers = 0;
    const auto join = qScopeGuard([&] { done.acquire(helpers); }); // also when fn throws here
    while (size_t(helpers) + 1 < blocks && QThreadPool::globalInstance()->tryStart([&] {
        work();
        done.release();
    }))
        ++helpers;
    work();
}

/**
 * @brief D5-O3 (2026-12-24): a side task of the scene build, started now on a global pool thread
 *   if one is free (tryStart never queues), else run on the caller at join(). The destructor waits
 *   for a started task that was not joined (a throw on the caller).
 */
class SideTask
{
public:
    /**
     * @param[in] parallel False runs \p fn at join().
     * @param[in] fn The task; it must not touch what the caller writes before join().
     */
    SideTask(bool parallel, std::function<void()> fn) : fn_(std::move(fn))
    {
        started_ = parallel && QThreadPool::globalInstance()->tryStart([this] {
            fn_();
            done_.release();
        });
    }
    SideTask(const SideTask &) = delete;
    SideTask &operator=(const SideTask &) = delete;
    ~SideTask()
    {
        if (started_ && !joined_)
            done_.acquire();
    }
    /// Waits for the task, or runs it here when no pool thread took it; once.
    void join()
    {
        if (joined_)
            return;
        joined_ = true;
        if (started_)
            done_.acquire();
        else
            fn_();
    }

private:
    std::function<void()> fn_;
    QSemaphore done_;
    bool started_ = false;
    bool joined_ = false;
};

/*! Build the display fan of \p cells (one sub-triangle per triangle cell, two
 *  per quad on the engine's VFR diagonal — mesh::cellGeom decides the split,
 *  so map, mesh layer and solver agree) plus the fan→cell map and the CSR
 *  cell→fan ranges. A cell with out-of-range/duplicate vertex ids yields
 *  {-1,-1,-1} entries (its slot count is preserved so ranges stay valid).
 *  \p vz is consulted for the quad diagonal (elevation ordering).
 * @brief Builds VFR fan in original cell order, chooses quad diagonal from geometry/elevation and
 *   stores subareas m². No source/state ownership escapes.
 * @param[in] vx Source X meters; vy must have same length.
 * @param[in] vy Source Y meters.
 * @param[in] vz Source bed elevations meters; missing slots fall back0.
 * @param[in] cells Original triangle/quad cyclic connectivity.
 * @param[out] fan Replaced display triplets, preserving invalid-cell fan slots as all minus one.
 * @param[out] triCell Replaced display-to-original-cell map.
 * @param[out] cellTri0 Replaced CSR offsets, cellCount+1 entries.
 * @param[in] split Optional per-cell VFR split/area destination, replaced when nonnull.
 * @param[in] parallel D5-O3: with \p split, spread over the pool (forBlocksHere); the same arrays.
 */
void buildDisplayFan(const std::vector<double> &vx, const std::vector<double> &vy,
                     const std::vector<double> &vz, const std::vector<std::array<int, 4>> &cells,
                     std::vector<std::array<int, 3>> &fan, std::vector<int> &triCell,
                     std::vector<int> &cellTri0,
                     std::vector<VertexDepthReconstruct::CellSplit> *split, bool parallel = false)
{
    const int nVerts = static_cast<int>(vx.size());
    // mesh::cellGeom reads MeshVertex::xy / z only; the marker/tag fields
    // stay default. Built once per geometry rebuild.
    QVector<mesh::MeshVertex> mv(nVerts);
    mesh::MeshVertex *const mvAt = mv.data();
    forBlocksHere(size_t(nVerts), parallel, [&](size_t first, size_t last) {
        for (size_t i = first; i < last; ++i) {
            mvAt[i].xy = QPointF(vx[i], vy[i]);
            mvAt[i].z = (i < vz.size()) ? vz[i] : 0.0;
        }
    });
    const QVector<mesh::MeshVertex> &verts = mv; // read by several threads: const, never detached
    // One cell's split (its fan slots are its sub-triangles), the same for both loops below.
    const auto splitOf = [&](size_t c) {
        const auto &cell = cells[c];
        const int nv = cellVertexCount(cell);
        VertexDepthReconstruct::CellSplit cs;
        cs.v = cell;
        if (!cellIndicesInRange(cell, nVerts)) {
            cs.nSub = (nv == 4) ? 2 : 1;
            for (int s = 0; s < cs.nSub; ++s)
                cs.sub[s] = {-1, -1, -1};
        } else {
            mesh::MeshTriangle mt;
            mt.v0 = cell[0];
            mt.v1 = cell[1];
            mt.v2 = cell[2];
            mt.v3 = cell[3];
            const mesh::CellGeom g = mesh::cellGeom(verts, mt);
            cs.nSub = g.nSub;
            for (int s = 0; s < g.nSub; ++s) {
                cs.sub[s] = g.sub[s];
                const QPointF &A = verts[g.sub[s][0]].xy, &B = verts[g.sub[s][1]].xy,
                              &C = verts[g.sub[s][2]].xy;
                cs.area[s] = 0.5 * std::abs((B.x() - A.x()) * (C.y() - A.y()) -
                                            (C.x() - A.x()) * (B.y() - A.y()));
            }
        }
        return cs;
    };
    fan.clear();
    triCell.clear();
    cellTri0.assign(cells.size() + 1, 0);
    if (split)
        split->assign(cells.size(), {});
    if (!parallel || !split) {
        fan.reserve(cells.size() + cells.size() / 4);
        triCell.reserve(fan.capacity());
        for (size_t c = 0; c < cells.size(); ++c) {
            cellTri0[c] = static_cast<int>(fan.size());
            const VertexDepthReconstruct::CellSplit cs = splitOf(c);
            for (int s = 0; s < cs.nSub; ++s) {
                fan.push_back(cs.sub[s]);
                triCell.push_back(static_cast<int>(c));
            }
            if (split)
                (*split)[c] = cs;
        }
        cellTri0[cells.size()] = static_cast<int>(fan.size());
        return;
    }
    // D5-O3 (2026-12-24): every cell's split, then the offsets (a prefix sum of the sub-triangle
    // counts), then each cell's fan slots at its offset: the serial loop's arrays.
    forBlocksHere(cells.size(), true, [&](size_t first, size_t last) {
        for (size_t c = first; c < last; ++c)
            (*split)[c] = splitOf(c);
    });
    int total = 0;
    for (size_t c = 0; c < cells.size(); ++c) {
        cellTri0[c] = total;
        total += (*split)[c].nSub;
    }
    cellTri0[cells.size()] = total;
    fan.resize(size_t(total));
    triCell.resize(size_t(total));
    forBlocksHere(cells.size(), true, [&](size_t first, size_t last) {
        for (size_t c = first; c < last; ++c)
            for (int s = 0; s < (*split)[c].nSub; ++s) {
                fan[size_t(cellTri0[c] + s)] = (*split)[c].sub[s];
                triCell[size_t(cellTri0[c] + s)] = static_cast<int>(c);
            }
    });
}

/**
 * @param[in] a,b,c Planar points in a shared coordinate system.
 * @return Oriented triangle double-area in squared coordinate units; sign indicates winding, zero
 *   degeneracy.
 */
double twiceSignedArea(const QPointF &a, const QPointF &b, const QPointF &c)
{
    return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
}

/**
 * C-6 D1 (2026-12-24): the wireframe's edges at the size they hold. 3D 10M open (2026-12-22):
 * filed by the 3D view's walk (scene/edgewalk.h), not a hash of the edges (3.75 s of a 10M scene
 * build): each edge once, kept by its first writer in that writer's direction. The walk goes
 * round each CELL's boundary (the true quad outline: the VFR diagonal is a storage-model
 * artifact, not a mesh edge, so it is never stroked).
 * @param[in] cells Per-cell vertex ids, v3 = -1 for a triangle.
 * @param[in] points Scene position of every vertex; ids at or past its size file no side.
 * @param[in] vx,vy,vz Vertex coordinates and beds in model units, for the slopes.
 * @param[out] edges The edges, exactly sized.
 * @param[out] maxSlope The steepest of their slopes.
 */
void fileWireframe(const std::vector<std::array<int, 4>> &cells, const QVector<QPointF> &points,
                   const std::vector<double> &vx, const std::vector<double> &vy,
                   const std::vector<double> &vz, QVector<SWMM2DResultsLayer::SceneEdge> &edges,
                   float &maxSlope)
{
    const int nVerts = static_cast<int>(points.size());
    const auto forEachSide = [&](const auto &side) {
        for (const auto &cell : cells) {
            const int nv = cellVertexCount(cell);
            for (int k = 0; k < nv; ++k) {
                const int a = cell[k];
                const int b = cell[(k + 1) % nv];
                if (a >= 0 && b >= 0 && a < nVerts && b < nVerts)
                    side(a, b);
            }
        }
    };
    openswmmvis::scene::EdgeWalk walk(nVerts);
    std::size_t sides = 0;
    forEachSide([&](int a, int b) {
        walk.count(a, b);
        ++sides;
    });
    std::vector<bool> firstWriter(sides); // the count first, so the edges take what they hold
    std::size_t side = 0;
    quint32 filed = 0;
    forEachSide([&](int a, int b) {
        if (walk.add(a, b, filed)) {
            firstWriter[side] = true;
            ++filed;
        }
        ++side;
    });
    edges.clear();
    edges.reserve(qsizetype(filed));
    maxSlope = 0.0f;
    side = 0;
    forEachSide([&](int a, int b) {
        if (!firstWriter[side++])
            return;
        const double dx = vx[size_t(a)] - vx[size_t(b)];
        const double dy = vy[size_t(a)] - vy[size_t(b)];
        const double dist = std::sqrt(dx * dx + dy * dy);
        const double dz = std::abs(vz[size_t(a)] - vz[size_t(b)]);
        SWMM2DResultsLayer::SceneEdge e;
        e.a = points[a];
        e.b = points[b];
        e.slope = (dist > 1e-9) ? float(dz / dist) : 0.0f;
        maxSlope = std::max(maxSlope, e.slope);
        edges.append(e);
    });
}

} // namespace

// ---------------------------------------------------------------------------
// SWMM2DResultsGraphicsItem
// ---------------------------------------------------------------------------

class SWMM2DResultsGraphicsItem : public QGraphicsItem
{
public:
    /**
     * @param[in] layer Required nonnull borrowed layer, must outlive item.
     * @param[in] parent Optional QGraphicsItem owner.
     * @note Disables item caching, enables extended expose options, sets layer zand stores borrowed
     *   layer identity for tools. GUI thread only.
     */
    explicit SWMM2DResultsGraphicsItem(SWMM2DResultsLayer *layer, QGraphicsItem *parent = nullptr)
        : QGraphicsItem(parent), layer_(layer)
    {
        setFlag(QGraphicsItem::ItemUsesExtendedStyleOption, true);
        setCacheMode(QGraphicsItem::NoCache);
        setZValue(layer->layerZValue());
        setData(0, QVariant::fromValue(reinterpret_cast<quintptr>(layer)));
    }

    /**
     * @brief Notify scene of changed layer-derived bounding geometry and schedule item update; does
     *   not recompute hydraulic fields or emit canvas repaint.
     */
    void geometryChanged()
    {
        prepareGeometryChange();
        update();
    }

    /**
     * @return Borrowed layer cached scene bbox by value; includes full geometry even when water
     *   display uses a region.
     */
    QRectF boundingRect() const override { return layer_->m_sceneBBox; }

    /**
     * @param[in] p Required active painter, borrowed only for call.
     * @param[in] option Required exposed-region/style option.
     * @note GUI fallback paint; QWidget override argument unused. Hidden layer/QSG ownership/empty
     *   data short-circuit. Paints ordered visible scalar/depth/isoline/mesh/particle passes,
     *   hard-coded mean-depth labels and highlight fan IDs with mask clipping; updates hydraulic
     *   view for regional fitting. Saves/restores painter.
     */
    void paint(QPainter *p, const QStyleOptionGraphicsItem *option, QWidget *) override
    {
        if (!layer_->isVisible())
            return;
        // VS.8 — when the QSG renderer owns this layer's pixels the CPU
        // passes stand down (SWMMLayerItem §QSG-1 bypass pattern).
        if (layer_->qsgOwnsRendering())
            return;
        layer_->syncSceneTriangleDepths(); // the passes below read the triangle records
        const auto &tris = layer_->m_sceneTris;
        if (tris.isEmpty())
            return;

        QRectF exposed = option->exposedRect;
        if (p->hasClipping())
            exposed = exposed.intersected(p->clipBoundingRect());
        layer_->setHydraulicView(exposed,
                                 std::hypot(p->worldTransform().m11(), p->worldTransform().m12()));
        // Cell visibility is resolved before smoothing. Visible partial cells
        // reach their true zero-depth shoreline, independently of palette limits.
        const double dryDepth = 0.0;
        const double maxDepth = layer_->maxDepth();

        // Phase 9 (2026-05-25) — sublayer.isVisible() is the authoritative
        // gate for each paint pass, replacing the legacy `filledContours()`
        // / `isolines()` / `velocityVectorsVisible()` booleans as the
        // primary source of truth. Toggling a sublayer in the layer tree
        // immediately turns the corresponding paint pass on/off (MVC
        // principle: one model owns visibility; multiple views observe).
        // The legacy booleans are still consulted alongside so any UI
        // wiring that flips them via the old setters keeps working
        // (they default to true, except filledContours/isolines/velocity
        // which default to false — the same defaults the new sublayer
        // mix carries).
        auto *bandSub = layer_->contourBandSublayer();
        auto *isolineSub = layer_->isolineSublayer();

        const bool paintBands = (bandSub && bandSub->isVisible());
        const bool paintIsolines = (isolineSub && isolineSub->isVisible());

        p->save();
        p->setPen(Qt::NoPen);
        p->setOpacity(p->opacity() * layer_->opacity());

        // Slice Z.14-paint — install clip from the layer's MaskSpec.
        // resolveMaskClip returns ok=false on disabled/unresolvable, in
        // which case we paint unclipped. Wrapping save()/restore() bracket
        // ensures the clip vanishes on exit.
        {
            const auto clip = OpenSWMM::Render::resolveMaskClip(layer_, layer_->maskSpec());
            if (clip.ok && !clip.path.isEmpty()) {
                if (clip.mode == OpenSWMM::Render::MaskMode::ClipInside) {
                    p->setClipPath(clip.path, Qt::IntersectClip);
                } else {
                    QPainterPath all;
                    all.addRect(exposed.isNull() ? layer_->m_sceneBBox.adjusted(-1, -1, 1, 1)
                                                 : exposed);
                    p->setClipPath(all.subtracted(clip.path), Qt::IntersectClip);
                }
            }
        }

        // --- Pass 1 (depth fill): the depth color ramp heatmap was removed
        // (2026-06-21, redundant with contour bands). Contour bands (Pass 2
        // below) now provide the depth fill; dry cells stay unpainted so the
        // SWMM2DMeshLayer terrain shows through.

        auto paintBandPass = [&] {
            // --- Pass 2 (optional): filled isobands. Phase 9 — sublayer gate +
            // sublayer-style-driven band count. VS.8 — the ContourBandStyle bag
            // also drives the color source (named ramp / two-color gradient,
            // optionally inverted), the classification range (auto [dry, max]
            // or a fixed user range) and the smooth-vs-flat rendering mode.
            if (paintBands && maxDepth > dryDepth) {
                using namespace OpenSWMM::Contour;
                const OpenSWMM::Render::ContourBandStyle *bs =
                    (bandSub && bandSub->bandStyle()) ? bandSub->bandStyle() : nullptr;
                const int bandCount =
                    std::max(2, bs ? bs->bandCount() : layer_->filledContoursLevels());

                double bandLo = dryDepth, bandHi = maxDepth;
                if (bs && bs->useCustomRange() && bs->rangeMax() > bs->rangeMin()) {
                    bandLo = bs->rangeMin();
                    bandHi = bs->rangeMax();
                }

                const auto edges =
                    bs ? bs->scheme().levelEdges(dryDepth, maxDepth,
                                                 layer_->depthClassificationSamples(bs->scheme()))
                       : QVector<double>();
                const auto levels = bs ? std::vector<double>(edges.cbegin(), edges.cend())
                                       : evenlySpacedLevelsInclusive(bandLo, bandHi, bandCount + 1);
                if (levels.size() >= 2) {
                    const double alphaScalar = layer_->filledContoursOpacity();
                    const int nBands = int(levels.size()) - 1;
                    auto bandColor = [&](int idx) -> QColor {
                        QColor c = bs ? bs->colorForBand(idx, nBands)
                                      : viridisAt((double(idx) + 0.5) / double(nBands));
                        c.setAlphaF(c.alphaF() * alphaScalar);
                        return c;
                    };
                    // The scheme's below / above colors: outer bands from the dry depth to the
                    // first level and from the last level to the run's maximum (QSG parity).
                    QColor belowCol = bs ? bs->scheme().belowColor() : QColor();
                    QColor aboveCol = bs ? bs->scheme().aboveColor() : QColor();
                    const bool outerBelow = belowCol.isValid() && dryDepth < levels.front();
                    const bool outerAbove = aboveCol.isValid() && maxDepth > levels.back();
                    if (outerBelow)
                        belowCol.setAlphaF(belowCol.alphaF() * alphaScalar);
                    if (outerAbove)
                        aboveCol.setAlphaF(aboveCol.alphaF() * alphaScalar);
                    std::vector<double> marchLevels = levels;
                    if (outerBelow)
                        marchLevels.insert(marchLevels.begin(), dryDepth);
                    if (outerAbove)
                        marchLevels.push_back(maxDepth);
                    const int marchBands = int(marchLevels.size()) - 1;
                    auto marchColor = [&](int band) -> QColor {
                        if (outerBelow && band == 0)
                            return belowCol;
                        if (outerAbove && band == marchBands - 1)
                            return aboveCol;
                        return bandColor(std::clamp(band - (outerBelow ? 1 : 0), 0, nBands - 1));
                    };
                    p->setPen(Qt::NoPen);

                    if (!bs || bs->smoothBands()) {
                        // Smooth — marching-triangles isobands over the
                        // vertex-interpolated field (class boundaries cut
                        // through cells).
                        auto extract = [](const SWMM2DResultsLayer::SceneTri &t, QPointF &p0,
                                          QPointF &p1, QPointF &p2, double &v0, double &v1,
                                          double &v2) {
                            p0 = t.a;
                            p1 = t.b;
                            p2 = t.c;
                            v0 = double(t.dv0);
                            v1 = double(t.dv1);
                            v2 = double(t.dv2);
                        };
                        const auto bands =
                            marchingTrianglesIsobands(tris, marchLevels, extract, dryDepth);
                        for (const auto &bp : bands) {
                            if (bp.verts.size() < 3)
                                continue;
                            p->setBrush(marchColor(bp.bandIndex));
                            // Fan-triangulate the convex polygon by drawing it
                            // directly — QPainter handles convex polys efficiently.
                            p->drawConvexPolygon(bp.verts.data(), int(bp.verts.size()));
                        }
                    } else {
                        // Flat — classify each cell by its center depth and fill
                        // the whole triangle with the band color (the per-cell
                        // "stepped" look raster GIS users expect).
                        for (const auto &t : tris) {
                            if (!std::isfinite(t.depth) ||
                                (t.depth < levels.front() && !outerBelow))
                                continue;
                            const auto wet = CellWaterGeometry::clipTriangle(
                                t.a, t.b, t.c, t.dv0, t.dv1, t.dv2, dryDepth);
                            if (wet.size < 3)
                                continue;
                            const double minX = std::min({t.a.x(), t.b.x(), t.c.x()});
                            const double maxX = std::max({t.a.x(), t.b.x(), t.c.x()});
                            const double minY = std::min({t.a.y(), t.b.y(), t.c.y()});
                            const double maxY = std::max({t.a.y(), t.b.y(), t.c.y()});
                            if (!exposed.isNull() &&
                                (maxX < exposed.left() || minX > exposed.right() ||
                                 maxY < exposed.top() || minY > exposed.bottom()))
                                continue;
                            const int idx =
                                int(std::upper_bound(levels.begin() + 1, levels.end() - 1,
                                                     double(t.depth)) -
                                    (levels.begin() + 1));
                            p->setBrush(t.depth < levels.front()              ? belowCol
                                        : outerAbove && t.depth > levels.back() ? aboveCol
                                                                                : bandColor(idx));
                            QPointF pts[4];
                            for (int k = 0; k < wet.size; ++k)
                                pts[k] = wet.vertices[k].point;
                            p->drawConvexPolygon(pts, wet.size);
                        }
                    }
                }
            }
        };
        auto paintIsolinePass = [&] {
            // --- Pass 3 (optional): iso-line contour strokes. Phase 9 — sublayer
            // gate + sublayer-style-driven iso count + color + line width.
            // VS.8 — levels by count OR fixed interval + base, index contours
            // every Nth level, and along-line labels (decimals / font / halo).
            if (paintIsolines && maxDepth > dryDepth) {
                using namespace OpenSWMM::Contour;
                // Lines and labels draw at the pass's own opacity.
                p->save();
                p->setOpacity(p->opacity() * std::clamp<qreal>(isolineSub->opacity(), 0.0, 1.0));
                const auto *isoStyle = (isolineSub && isolineSub->isolineStyle())
                                           ? isolineSub->isolineStyle()
                                           : nullptr;
                // The classification method's samples (Quantile / Jenks / StdDev), as on QSG.
                std::vector<double> levels =
                    isoStyle ? isoStyle->levelsForRange(
                                   dryDepth, maxDepth,
                                   layer_->depthClassificationSamples(isoStyle->scheme()))
                             : evenlySpacedLevels(dryDepth, maxDepth, layer_->isolinesLevels());
                levels.erase(std::remove_if(levels.begin(), levels.end(),
                                            [dryDepth](double level) {
                                                return !std::isfinite(level) || level < dryDepth;
                                            }),
                             levels.end());
                if (!levels.empty()) {
                    auto extract = [](const SWMM2DResultsLayer::SceneTri &t, QPointF &p0,
                                      QPointF &p1, QPointF &p2, double &v0, double &v1,
                                      double &v2) {
                        p0 = t.a;
                        p1 = t.b;
                        p2 = t.c;
                        v0 = double(t.dv0);
                        v1 = double(t.dv1);
                        v2 = double(t.dv2);
                    };
                    const auto segs = marchingTriangles(tris, levels, extract);
                    if (!segs.empty()) {
                        const QColor isoColor =
                            isoStyle ? isoStyle->color() : layer_->isolinesColor();
                        const double isoWidthPx = isoStyle ? std::max(0.5, isoStyle->lineWidthPx())
                                                           : layer_->isolinesWidth();

                        // Index-contour predicate. FixedInterval mode follows
                        // the topographic-map convention (levels at multiples
                        // of indexEvery × interval from the base contour);
                        // Count mode emphasizes every Nth ordinal level.
                        const int idxEvery = isoStyle ? isoStyle->indexEvery() : 0;
                        QHash<double, int> ordinalOf;
                        for (int i = 0; i < int(levels.size()); ++i)
                            ordinalOf.insert(levels[i], i);
                        auto isIndexLevel = [&](double level) -> bool {
                            if (!isoStyle || idxEvery < 2)
                                return false;
                            if (isoStyle->levelMode() ==
                                OpenSWMM::Render::IsolineStyle::LevelMode::FixedInterval) {
                                const long k =
                                    std::lround((level - isoStyle->baseLevel()) /
                                                std::max(isoStyle->levelInterval(), 1e-12));
                                return (k % idxEvery) == 0;
                            }
                            return ((ordinalOf.value(level, 0) + 1) % idxEvery) == 0;
                        };

                        QPen linePen(isoColor);
                        linePen.setCosmetic(true); // constant pixel width across zoom
                        linePen.setWidthF(isoWidthPx);
                        if (isoStyle)
                            linePen.setStyle(isoStyle->dashPattern());
                        QPen indexPen = linePen;
                        if (isoStyle)
                            indexPen.setWidthF(std::max(0.5, isoStyle->indexWidthPx())); // as set
                        p->setPen(linePen);
                        p->setBrush(Qt::NoBrush);
                        for (const auto &s : segs)
                            if (!isIndexLevel(s.level))
                                p->drawLine(s.a, s.b);
                        if (idxEvery >= 2) {
                            p->setPen(indexPen);
                            for (const auto &s : segs)
                                if (isIndexLevel(s.level))
                                    p->drawLine(s.a, s.b);
                        }

                        // Optional labels (IsolineStyle::labels). VS.8 — GIS-style
                        // along-line placement: segments of each level are chained
                        // into polylines, then a label is dropped every ~250 screen
                        // px along each chain, rotated to the local line direction
                        // (flipped when it would read upside-down). Decimals, font
                        // size and halo come from the style bag. Density self-adapts
                        // to zoom because spacing is measured in screen pixels.
                        if (isoStyle && isoStyle->labels()) {
                            QHash<double, QVector<QLineF>> byLevel;
                            for (const auto &s : segs)
                                byLevel[s.level].append(QLineF(s.a, s.b));

                            QFont f;
                            f.setPointSizeF(isoStyle->labelFontPt());
                            f.setBold(true);
                            const QFontMetricsF fm(f);
                            const int decimals = isoStyle->labelDecimals();
                            const bool halo = isoStyle->labelHalo();
                            constexpr double kLabelSpacingPx = 250.0;

                            const QTransform wt = p->worldTransform();
                            const double quantum =
                                1e-9 * std::max({layer_->m_sceneBBox.width(),
                                                 layer_->m_sceneBBox.height(), 1.0});

                            p->save();
                            p->setRenderHint(QPainter::Antialiasing, true);
                            p->setRenderHint(QPainter::TextAntialiasing, true);
                            // Labels are laid out in screen space so the font
                            // size stays pixel-constant across zoom.
                            p->setWorldMatrixEnabled(false);

                            for (auto it = byLevel.constBegin(); it != byLevel.constEnd(); ++it) {
                                const QString text = QString::number(it.key(), 'f', decimals);
                                const QRectF br = fm.boundingRect(text);

                                const auto chains =
                                    OpenSWMM::Contour::chainIsoSegments(it.value(), quantum);
                                for (const QPolygonF &chain : chains) {
                                    if (chain.size() < 2)
                                        continue;
                                    QPolygonF sp;
                                    sp.reserve(chain.size());
                                    for (const QPointF &pt : chain)
                                        sp.append(wt.map(pt));
                                    double total = 0.0;
                                    for (int i = 1; i < sp.size(); ++i)
                                        total += QLineF(sp[i - 1], sp[i]).length();
                                    // Chains shorter than ~1.5 label widths get
                                    // no label — avoids clutter on fragments.
                                    if (total < br.width() * 1.5)
                                        continue;

                                    double acc = 0.0;
                                    double nextAt = std::max(kLabelSpacingPx * 0.5, br.width());
                                    for (int i = 1; i < sp.size(); ++i) {
                                        const QPointF a = sp[i - 1];
                                        const QPointF b = sp[i];
                                        const double segLen = QLineF(a, b).length();
                                        if (segLen <= 0.0)
                                            continue;
                                        while (acc + segLen >= nextAt) {
                                            const double tf = (nextAt - acc) / segLen;
                                            const QPointF pos = a + tf * (b - a);
                                            double angle = qRadiansToDegrees(
                                                std::atan2(b.y() - a.y(), b.x() - a.x()));
                                            if (angle > 90.0)
                                                angle -= 180.0;
                                            if (angle < -90.0)
                                                angle += 180.0;

                                            QPainterPath path;
                                            path.addText(
                                                QPointF(-br.width() * 0.5, br.height() * 0.25), f,
                                                text);
                                            QTransform tr;
                                            tr.translate(pos.x(), pos.y());
                                            tr.rotate(angle);
                                            const QPainterPath placed = tr.map(path);

                                            if (halo) {
                                                p->setPen(QPen(QColor(255, 255, 255, 230), 3.0,
                                                               Qt::SolidLine, Qt::RoundCap,
                                                               Qt::RoundJoin));
                                                p->setBrush(Qt::NoBrush);
                                                p->drawPath(placed);
                                            }
                                            p->setPen(Qt::NoPen);
                                            p->setBrush(isoColor);
                                            p->drawPath(placed);
                                            nextAt += kLabelSpacingPx;
                                        }
                                        acc += segLen;
                                    }
                                }
                            }
                            p->setWorldMatrixEnabled(true);
                            p->restore();
                        }
                    }
                }
                p->restore();
            }
        };
        auto paintEdgePass = [&] {
            // --- Pass 4 (optional): mesh wireframe overlay from MeshEdgeSublayer.
            // Issue 3 — iterate the DEDUPLICATED edge set (m_sceneEdges) so each
            // undirected edge is stroked exactly once. Previously every triangle
            // drew all three of its edges, stroking each shared edge twice; with a
            // translucent edge color the two strokes composited into a dark wash.
            if (auto *edgeSub = layer_->meshEdgeSublayer(); edgeSub && edgeSub->isVisible()) {
                const auto *es = edgeSub->edgeStyle();
                const QColor col = es ? es->color() : QColor(0, 0, 0, 130);
                const double w = es ? std::max(0.1, es->lineWidthPx()) : 0.5;
                const qreal subOp = std::clamp<qreal>(edgeSub->opacity(), 0.0, 1.0);

                QPen pen(col);
                pen.setCosmetic(true);
                pen.setWidthF(w);
                if (es)
                    pen.setStyle(es->dashPattern());
                // Slope emphasis (as on the mesh layer): edges steeper than the slope break,
                // as a fraction of the steepest edge, take the wide width and color.
                const float maxSlope = layer_->maxEdgeSlope();
                const bool slopeOn = es && es->useSlopeDrivenWidth() && maxSlope > 0.f;
                const float splitSlope = slopeOn ? float(es->slopeBreak()) * maxSlope : 0.f;
                QPen widePen(pen);
                if (slopeOn) {
                    widePen.setColor(es->wideColor());
                    widePen.setWidthF(std::max(0.1, es->wideWidthPx()));
                }
                p->save();
                p->setOpacity(p->opacity() * subOp);
                p->setPen(pen);
                p->setBrush(Qt::NoBrush);
                for (const auto &e : layer_->sceneEdges()) {
                    const double minX = std::min(e.a.x(), e.b.x());
                    const double maxX = std::max(e.a.x(), e.b.x());
                    const double minY = std::min(e.a.y(), e.b.y());
                    const double maxY = std::max(e.a.y(), e.b.y());
                    if (!exposed.isNull() && (maxX < exposed.left() || minX > exposed.right() ||
                                              maxY < exposed.top() || minY > exposed.bottom()))
                        continue;
                    if (slopeOn)
                        p->setPen(e.slope > splitSlope ? widePen : pen);
                    p->drawLine(e.a, e.b);
                }
                p->restore();
            }
        };
        auto paintNodePass = [&] {
            // --- Pass 5 (optional): mesh-vertex markers from MeshNodeSublayer.
            // Vertices appear duplicated across SceneTris; we just draw at each
            // corner. The QPainter cost is negligible at marker sizes <= 8 px.
            // The taggedColor/Size knobs are not consulted in the results layer
            // (we don't carry tagged-vertex info here — that's mesh-layer-only).
            if (auto *nodeSub = layer_->meshNodeSublayer(); nodeSub && nodeSub->isVisible()) {
                const auto *ns = nodeSub->nodeStyle();
                const QColor col = ns ? ns->color() : QColor(40, 40, 40, 220);
                const double szPx = ns ? std::max(0.5, ns->markerSizePx()) : 3.0;
                const QColor outC = ns ? ns->outlineColor() : QColor(255, 255, 255, 220);
                const double outPx = ns ? std::max(0.0, ns->outlineWidthPx()) : 0.5;
                const qreal subOp = std::clamp<qreal>(nodeSub->opacity(), 0.0, 1.0);
                const QTransform wt = p->worldTransform();
                const double scale = std::max(std::abs(wt.m11()), 1e-9);
                const double rScene = (szPx * 0.5) / scale;

                // The style's shape, as the QSG renderer and the mesh layer draw it.
                const auto shape = static_cast<OpenSWMM::Render::MarkerShape>(ns ? int(ns->shape()) : 0);
                QPen outline(Qt::NoPen);
                if (outPx > 0.0) {
                    outline = QPen(outC);
                    outline.setCosmetic(true);
                    outline.setWidthF(outPx);
                }
                p->save();
                p->setOpacity(p->opacity() * subOp);
                auto drawMarker = [&](const QPointF &pt) {
                    OpenSWMM::Render::drawMarkerShape(p, shape, pt, 2.0 * rScene, col, outline);
                };
                for (const auto &t : tris) {
                    const double minX = std::min({t.a.x(), t.b.x(), t.c.x()});
                    const double maxX = std::max({t.a.x(), t.b.x(), t.c.x()});
                    const double minY = std::min({t.a.y(), t.b.y(), t.c.y()});
                    const double maxY = std::max({t.a.y(), t.b.y(), t.c.y()});
                    if (!exposed.isNull() && (maxX < exposed.left() || minX > exposed.right() ||
                                              maxY < exposed.top() || minY > exposed.bottom()))
                        continue;
                    drawMarker(t.a);
                    drawMarker(t.b);
                    drawMarker(t.c);
                }
                p->restore();
            }
        };
        // Flat cell-depth fills must survive native/CPU ownership handoffs
        // (masks and ordered stacks). Use the same classification and wet
        // polygon as the native renderer, retaining the sublayer paint order.
        const auto paintCellFill = [&](OpenSWMM::Render::CellDepthFillSublayer *sub) {
            const auto *style = sub->fillStyle();
            // Custom range, the current frame (Per-frame auto-stretch) or the whole run.
            const auto [lo, hi] = layer_->depthFillRange(style, dryDepth);
            if (hi <= lo)
                return;
            QVector<double> levels;
            if (style->classified()) {
                const auto samples =
                    style->scheme().rangeMode() == OpenSWMM::Render::RangeMode::PerFrameAutoStretch
                        ? layer_->currentDepthSamples(true)
                        : layer_->depthClassificationSamples(style->scheme());
                levels = style->scheme().levelEdges(lo, hi, samples);
            }
            const int bands = std::max(1, int(levels.size()) - 1);
            const OpenSWMM::Render::ClassificationColorSampler colors(
                style->scheme(), lo, hi, style->classified() ? bands : 0);
            p->save();
            p->setPen(Qt::NoPen);
            p->setOpacity(p->opacity() * sub->opacity());
            for (const auto &t : tris) {
                // The scheme's log scale and below / above colors apply; below the range is
                // drawn only with a below color.
                const QColor fill = !std::isfinite(t.depth) ? QColor(Qt::transparent)
                                    : style->classified() ? colors.classifiedColor(t.depth, levels)
                                                          : colors.valueColor(t.depth);
                if (fill.alpha() == 0)
                    continue;
                const auto wet =
                    CellWaterGeometry::clipTriangle(t.a, t.b, t.c, t.dv0, t.dv1, t.dv2, dryDepth);
                if (wet.size < 3)
                    continue;
                QPolygonF polygon;
                for (int i = 0; i < wet.size; ++i)
                    polygon.append(wet.vertices[i].point);
                if (!exposed.isNull() && !polygon.boundingRect().intersects(exposed))
                    continue;
                p->setBrush(fill);
                p->drawConvexPolygon(polygon);
            }
            p->restore();
        };
        const auto paintSmoothFill = [&](OpenSWMM::Render::SmoothDepthFillSublayer *sub) {
            const auto *style = sub->fillStyle();
            // Custom range, the current frame (Per-frame auto-stretch) or the whole run.
            const auto [lo, hi] = layer_->depthFillRange(style, dryDepth);
            if (hi <= lo || sub->opacity() <= 0)
                return;
            const auto transform = p->deviceTransform();
            const QRect bounds =
                transform.mapRect(exposed.isNull() ? layer_->m_sceneBBox : exposed)
                    .toAlignedRect()
                    .intersected(QRect(0, 0, p->device()->width(), p->device()->height()));
            if (bounds.isEmpty())
                return;
            // Allocate only the exposed device rectangle, never a mesh-sized image.
            QImage image(bounds.size(), QImage::Format_ARGB32_Premultiplied);
            if (image.isNull())
                return;
            image.fill(Qt::transparent);
            QVector<double> levels;
            if (style->classified()) {
                const auto samples =
                    style->scheme().rangeMode() == OpenSWMM::Render::RangeMode::PerFrameAutoStretch
                        ? layer_->currentDepthSamples(true)
                        : layer_->depthClassificationSamples(style->scheme());
                levels = style->scheme().levelEdges(lo, hi, samples);
            }
            const int bands = std::max(1, int(levels.size()) - 1);
            const OpenSWMM::Render::ClassificationColorSampler colors(
                style->scheme(), lo, hi, style->classified() ? bands : 0);
            const auto colorAt = [&](double value) {
                // The scheme's log scale and below / above colors apply.
                QColor color = style->classified() ? colors.classifiedColor(value, levels)
                                                   : colors.valueColor(value);
                color.setAlphaF(color.alphaF() * sub->opacity());
                return qPremultiply(color.rgba());
            };
            std::vector<QPointF> points, clipped, part;
            std::vector<double> values, clippedValues, partValues;
            for (auto *buffer : {&points, &clipped, &part})
                buffer->reserve(6);
            for (auto *buffer : {&values, &clippedValues, &partValues})
                buffer->reserve(6);
            // Where the ramp starts (the log floor under a log scale); below it the scheme's
            // below color when set, otherwise nothing.
            const double lowCut = colors.lowerBound();
            const auto emitPolygon = [&](const auto &pts, const auto &vals) {
                for (size_t k = 1; k + 1 < pts.size(); ++k) {
                    std::array<OpenSWMM::Render::SmoothFillRaster::Vertex, 3> vertices;
                    int n = 0;
                    for (size_t j : {size_t(0), k, k + 1})
                        vertices[n++] = {transform.map(pts[j]) - bounds.topLeft(),
                                         colorAt(std::max(vals[j], lowCut))};
                    OpenSWMM::Render::SmoothFillRaster::triangle(image, vertices);
                }
            };
            const auto emitBelow = [&](const auto &pts) {
                QColor below = colors.belowColor();
                below.setAlphaF(below.alphaF() * sub->opacity());
                const QRgb rgb = qPremultiply(below.rgba());
                for (size_t k = 1; k + 1 < pts.size(); ++k) {
                    std::array<OpenSWMM::Render::SmoothFillRaster::Vertex, 3> vertices;
                    int n = 0;
                    for (size_t j : {size_t(0), k, k + 1})
                        vertices[n++] = {transform.map(pts[j]) - bounds.topLeft(), rgb};
                    OpenSWMM::Render::SmoothFillRaster::triangle(image, vertices);
                }
            };
            const auto visible =
                layer_->m_triGrid.query(exposed.isNull() ? layer_->m_sceneBBox : exposed);
            for (int id : visible) {
                const auto &t = tris[id];
                const auto wet =
                    CellWaterGeometry::clipTriangle(t.a, t.b, t.c, t.dv0, t.dv1, t.dv2, dryDepth);
                points.clear();
                values.clear();
                for (int j = 0; j < wet.size; ++j) {
                    points.push_back(wet.vertices[j].point);
                    values.push_back(wet.vertices[j].depth);
                }
                if (colors.belowColor().isValid()) {
                    OpenSWMM::Contour::detail::clipHalfplane(points, values, lowCut, false, part,
                                                             partValues);
                    emitBelow(part);
                }
                OpenSWMM::Contour::detail::clipHalfplane(points, values, lowCut, true, clipped,
                                                         clippedValues);
                if (clipped.empty())
                    continue;
                const auto range = std::minmax_element(clippedValues.begin(), clippedValues.end());
                if (*range.first < hi && *range.second > hi) {
                    OpenSWMM::Contour::detail::clipHalfplane(clipped, clippedValues, hi, false,
                                                             part, partValues);
                    emitPolygon(part, partValues);
                    OpenSWMM::Contour::detail::clipHalfplane(clipped, clippedValues, hi, true, part,
                                                             partValues);
                    emitPolygon(part, partValues);
                } else
                    emitPolygon(clipped, clippedValues);
            }
            p->save();
            p->resetTransform();
            const double dpr = p->device()->devicePixelRatioF();
            image.setDevicePixelRatio(dpr);
            p->drawImage(QPointF(bounds.topLeft()) / dpr, image);
            p->restore();
        };
        // Contour lines and value labels of one scalar row (contours = true for
        // isolines, false for cell value labels).
        const auto paintScalarLines = [&](const OpenSWMM::Render::ResultScalarSublayer *scalar,
                                          const std::shared_ptr<
                                              const openswmmvis::io::Mesh2DScalarFrame> &frame,
                                          bool contours) {
            const auto *style = scalar->fillStyle();
            const auto *lineStyle = style->contourStyle();
            const auto levels =
                contours ? style->contourLevels(frame->minimum, frame->maximum, frame->samples)
                         : std::vector<double>();
            const auto geometry = layer_->resultScalarGeometry(frame, levels, !contours);
            p->save();
            p->setOpacity(p->opacity() * scalar->opacity());
            p->setBrush(Qt::NoBrush);
            QPen pen(lineStyle->color());
            pen.setCosmetic(true);
            pen.setStyle(lineStyle->dashPattern());
            for (const auto &line : geometry->contours) {
                const auto index =
                    std::lower_bound(levels.begin(), levels.end(), line.level) - levels.begin();
                pen.setWidthF(lineStyle->indexEvery() > 0 &&
                                      (index + 1) % lineStyle->indexEvery() == 0
                                  ? lineStyle->indexWidthPx()
                                  : lineStyle->lineWidthPx());
                p->setPen(pen);
                p->drawLine(line.a, line.b);
            }
            if (!contours || lineStyle->labels()) {
                QFont font;
                font.setPointSizeF(lineStyle->labelFontPt());
                font.setBold(true);
                const auto transform = p->worldTransform();
                const auto viewport =
                    transform.mapRect(exposed.isNull() ? layer_->m_sceneBBox : exposed);
                const auto placed = OpenSWMM::Render::placeResultScalarLabels(
                    *geometry, transform, viewport, font, lineStyle->labelDecimals(),
                    frame->descriptor.unitsKnown ? frame->descriptor.units : QString(), contours);
                OpenSWMM::Render::LabelConfig config;
                config.font = font;
                config.fontSizePt = lineStyle->labelFontPt();
                config.color = lineStyle->color();
                config.haloEnabled = lineStyle->labelHalo();
                config.haloColor = QColor(255, 255, 255, 230);
                p->setWorldMatrixEnabled(false);
                for (const auto &label : placed)
                    OpenSWMM::Render::LabelPainter::drawLabel(*p, label.rect.topLeft(),
                                                              label.text, config);
            }
            p->restore();
        };
        // Every display a scalar row has switched on, bottom-up: cell fill
        // (flat or smooth), filled contours, isolines, cell value labels. The
        // depth row's fills, contours and isolines are the depth passes below.
        const auto paintScalarRow = [&](const OpenSWMM::Render::ResultScalarSublayer *scalar,
                                        bool depthPasses) {
            const auto *style = scalar->fillStyle();
            // Isolines read their own frame (paintScalarLines below), so a
            // whole-run isoline range neither blanks nor rescales the fills.
            const auto frame = layer_->resultFrame(style->attribute(), layer_->currentTimeIndex(),
                                                   !depthPasses && style->fillNeedsWholeRunRange());
            const auto &map = layer_->triCellMap();
            const auto visibleTri = [&](const SWMM2DResultsLayer::SceneTri &t) {
                return exposed.isNull() ||
                       QRectF(QPointF(std::min({t.a.x(), t.b.x(), t.c.x()}),
                                      std::min({t.a.y(), t.b.y(), t.c.y()})),
                              QPointF(std::max({t.a.x(), t.b.x(), t.c.x()}),
                                      std::max({t.a.y(), t.b.y(), t.c.y()})))
                           .intersects(exposed);
            };
            if (!depthPasses && style->cellFill() && !style->smoothFill()) {
                const auto colors = scalar->cellColors(*frame);
                p->save();
                p->setPen(Qt::NoPen);
                for (int i = 0; i < tris.size(); ++i) {
                    const int cell = i < int(map.size()) ? map[size_t(i)] : i;
                    if (cell < 0 || cell >= colors.size() || colors[cell].alpha() == 0)
                        continue;
                    const auto &t = tris[i];
                    if (!visibleTri(t))
                        continue;
                    const QPointF pts[] = {t.a, t.b, t.c};
                    p->setBrush(colors[cell]);
                    p->drawConvexPolygon(pts, 3);
                }
                p->restore();
            }
            if (!depthPasses && style->cellFill() && style->smoothFill() && frame->error.isEmpty()) {
                const auto geometry = layer_->resultScalarGeometry(frame, {}, false, {}, true);
                const auto colors = scalar->valueColors(*frame, geometry->vertexValues);
                const auto &verts = layer_->triVertexIndices();
                const auto transform = p->deviceTransform();
                const QRect bounds =
                    transform.mapRect(exposed.isNull() ? layer_->m_sceneBBox : exposed)
                        .toAlignedRect()
                        .intersected(QRect(0, 0, p->device()->width(), p->device()->height()));
                QImage image(bounds.size(), QImage::Format_ARGB32_Premultiplied);
                if (!bounds.isEmpty() && !image.isNull() && colors.size() == layer_->m_sceneVerts.size()) {
                    image.fill(Qt::transparent);
                    for (int i = 0; i < tris.size() && size_t(i) < verts.size(); ++i) {
                        const int cell = i < int(map.size()) ? map[size_t(i)] : i;
                        if (cell < 0 || size_t(cell) >= frame->status.size() ||
                            frame->status[size_t(cell)] !=
                                openswmmvis::io::Mesh2DValueStatus::Valid ||
                            !visibleTri(tris[i]))
                            continue;
                        std::array<OpenSWMM::Render::SmoothFillRaster::Vertex, 3> vertices;
                        bool ok = true;
                        const QPointF corners[] = {tris[i].a, tris[i].b, tris[i].c};
                        for (int k = 0; k < 3 && ok; ++k) {
                            const int v = verts[size_t(i)][size_t(k)];
                            ok = v >= 0 && v < colors.size() && colors[v].alpha() > 0;
                            if (ok)
                                vertices[size_t(k)] = {transform.map(corners[k]) - bounds.topLeft(),
                                                       qPremultiply(colors[v].rgba())};
                        }
                        if (ok)
                            OpenSWMM::Render::SmoothFillRaster::triangle(image, vertices);
                    }
                    p->save();
                    p->resetTransform();
                    const double dpr = p->device()->devicePixelRatioF();
                    image.setDevicePixelRatio(dpr);
                    p->drawImage(QPointF(bounds.topLeft()) / dpr, image);
                    p->restore();
                }
            }
            if (!depthPasses && style->filledContours()) {
                std::vector<double> levels;
                QVector<QColor> colors;
                // Bands for the triangles in view; zoomed far out, each cell
                // takes its band's color instead (as the scene graph does).
                size_t inView = 0;
                if (scalar->bandStyling(*frame, levels, colors))
                    for (int i = 0; i < tris.size(); ++i)
                        inView += visibleTri(tris[i]);
                if (inView > OpenSWMM::Render::kMaxContouredBandTriangles) {
                    p->save();
                    p->setPen(Qt::NoPen);
                    for (int i = 0; i < tris.size(); ++i) {
                        const int cell = i < int(map.size()) ? map[size_t(i)] : i;
                        if (cell < 0 || size_t(cell) >= frame->status.size() ||
                            frame->status[size_t(cell)] !=
                                openswmmvis::io::Mesh2DValueStatus::Valid ||
                            !visibleTri(tris[i]))
                            continue;
                        const int band = OpenSWMM::Render::resultBandIndex(
                            levels, frame->values[size_t(cell)]);
                        if (band < 0 || band >= colors.size() || colors[band].alpha() == 0)
                            continue;
                        const QPointF pts[] = {tris[i].a, tris[i].b, tris[i].c};
                        p->setBrush(colors[band]);
                        p->drawConvexPolygon(pts, 3);
                    }
                    p->restore();
                } else if (inView > 0) {
                    const auto geometry = layer_->resultScalarGeometry(
                        frame, {}, false, levels, false, exposed.isNull() ? QRectF() : exposed);
                    p->save();
                    p->setPen(Qt::NoPen);
                    for (const auto &band : geometry->bands) {
                        if (band.verts.size() < 3 || band.bandIndex < 0 ||
                            band.bandIndex >= colors.size() || colors[band.bandIndex].alpha() == 0)
                            continue;
                        p->setBrush(colors[band.bandIndex]);
                        p->drawConvexPolygon(band.verts.data(), int(band.verts.size()));
                    }
                    p->restore();
                }
            }
            if (!depthPasses && style->isolines())
                if (const auto lines = layer_->resultFrame(style->attribute(),
                                                           layer_->currentTimeIndex(),
                                                           style->isolinesNeedWholeRunRange());
                    lines->error.isEmpty())
                    paintScalarLines(scalar, lines, true);
            if (style->cellLabels() && frame->error.isEmpty())
                paintScalarLines(scalar, frame, false);
        };
        const auto paintVectorRow = [&](const OpenSWMM::Render::ResultVectorSublayer *vector) {
            const QTransform wt = p->worldTransform();
            const double scale = std::hypot(wt.m11(), wt.m12());
            const auto geometry = layer_->resultVectorGeometry(
                vector, exposed.isNull() ? layer_->m_sceneBBox : exposed, scale);
            const auto *style = vector->vectorStyle();
            // The row's animated streaks (the surface velocity row's are the native pass).
            layer_->paintRowFlowStreaks(
                p, exposed, const_cast<OpenSWMM::Render::ResultVectorSublayer *>(vector));
            p->save();
            p->setRenderHint(QPainter::Antialiasing, true);
            const double head = scale > 0 ? style->headSizePx() / scale : 0;
            for (const auto &arrow : geometry.arrows) {
                const QLineF axis(arrow.tail, arrow.tip);
                const double length = axis.length();
                if (length <= 0)
                    continue;
                const QPointF unit = (arrow.tip - arrow.tail) / length;
                const double headLength = std::min(head, 0.6 * length);
                const QPointF base = arrow.tip - unit * headLength;
                const QPointF normal(-unit.y(), unit.x());
                QPen pen(arrow.color, style->shaftWidthPx());
                pen.setCosmetic(true);
                p->setPen(pen);
                p->drawLine(arrow.tail, base);
                p->setPen(Qt::NoPen);
                p->setBrush(arrow.color);
                const QPointF headPoints[] = {arrow.tip, base + normal * (0.55 * headLength),
                                              base - normal * (0.55 * headLength)};
                p->drawConvexPolygon(headPoints, 3);
            }
            p->restore();
        };
        auto *depthRow = layer_->depthResultSublayer();
        auto *velocityRow = layer_->velocityResultSublayer();
        const auto paintDepthPasses = [&] {
            if (auto *cell = layer_->cellDepthFillSublayer(); cell && cell->isVisible())
                paintCellFill(cell);
            if (auto *smooth = layer_->smoothDepthFillSublayer(); smooth && smooth->isVisible())
                paintSmoothFill(smooth);
            paintBandPass();
            paintIsolinePass();
        };
        for (auto *sub : layer_->sublayers()) {
            if (!sub)
                continue;
            // The depth and velocity rows paint the internal passes at their
            // own place in the stack; without those rows the passes keep theirs.
            const bool depthPass = sub == layer_->cellDepthFillSublayer() ||
                                   sub == layer_->smoothDepthFillSublayer() || sub == bandSub ||
                                   sub == isolineSub;
            if ((depthPass && depthRow) || (sub == layer_->flowStreakSublayer() && velocityRow))
                continue;
            if (sub == depthRow) {
                paintDepthPasses();
                // The passes draw its fills and contours; the row adds only cell labels.
                if (sub->isVisible() && depthRow->fillStyle()->cellLabels())
                    paintScalarRow(depthRow, true);
                continue;
            }
            if (sub == velocityRow && layer_->flowStreakSublayer()->isVisible())
                layer_->paintFlowStreaks(p, exposed);
            if (!sub->isVisible())
                continue;
            if (auto *scalar = qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(sub))
                paintScalarRow(scalar, false);
            else if (auto *vector = qobject_cast<OpenSWMM::Render::ResultVectorSublayer *>(sub))
                paintVectorRow(vector);
            else if (sub == layer_->cellDepthFillSublayer())
                paintCellFill(layer_->cellDepthFillSublayer());
            else if (sub == layer_->smoothDepthFillSublayer())
                paintSmoothFill(layer_->smoothDepthFillSublayer());
            else if (sub == layer_->flowStreakSublayer())
                layer_->paintFlowStreaks(p, exposed);
            else if (sub == bandSub)
                paintBandPass();
            else if (sub == isolineSub)
                paintIsolinePass();
            else if (sub == layer_->meshEdgeSublayer())
                paintEdgePass();
            else if (sub == layer_->meshNodeSublayer())
                paintNodePass();
        }

        // --- VS.10: optional per-cell value labels. Driven by the base
        // OpenSWMMVisLayer::labelConfig(). Wet cells are labeled with their
        // current scalar value (depth) on a coarse screen-pixel grid so the
        // labels don't overdraw; drawn in screen space so the font size is
        // constant across zoom. Mirrors the isoline-label halo treatment.
        // NOTE for finishing pass: the labeled quantity is hard-coded to
        // depth; wire it to the active result variable + add proper
        // collision avoidance when the labeling engine is generalized.
        {
            const auto &lc = layer_->labelConfig();
            if (lc.enabled) {
                const QTransform wt = p->worldTransform();
                const double scale = std::max(std::abs(wt.m11()), 1e-9);
                const QFont f = lc.effectiveFont();
                const double spacingPx = std::max(40.0, lc.fontSizePt * 6.0);
                const double gridStep = spacingPx / scale;
                const QRectF area = exposed.isNull() ? layer_->m_sceneBBox : exposed;
                if (gridStep > 0.0 && area.isValid() && !tris.isEmpty()) {
                    const int nCols = std::max(1, int(area.width() / gridStep));
                    const int nRows = std::max(1, int(area.height() / gridStep));
                    const double cellW = area.width() / double(nCols);
                    const double cellH = area.height() / double(nRows);
                    QHash<qint64, int> bucket;
                    for (int i = 0; i < tris.size(); ++i) {
                        const auto &t = tris[i];
                        if (!std::isfinite(t.dv0) || !std::isfinite(t.dv1) || !std::isfinite(t.dv2))
                            continue;
                        const QPointF centroid = t.centroid();
                        const double rx = centroid.x() - area.left();
                        const double ry = centroid.y() - area.top();
                        if (rx < 0 || ry < 0 || rx > area.width() || ry > area.height())
                            continue;
                        const int cx = std::min(nCols - 1, int(rx / cellW));
                        const int cy = std::min(nRows - 1, int(ry / cellH));
                        const qint64 key = qint64(cy) * nCols + cx;
                        if (!bucket.contains(key))
                            bucket.insert(key, i);
                    }
                    // Slice US.B3 — render through the shared LabelPainter so
                    // halo + the (new) optional background frame match every
                    // other label path. Drawn in screen space at a constant
                    // point size. The baseline sat at the centroid screen
                    // point before, so offset top-left up by the font ascent.
                    const double ascent = QFontMetricsF(f).ascent();
                    p->save();
                    p->setWorldMatrixEnabled(false); // screen space
                    for (auto it = bucket.constBegin(); it != bucket.constEnd(); ++it) {
                        const auto &t = tris[it.value()];
                        const QString text = QString::number(t.depth, 'f', 2);
                        const QPointF px = wt.map(t.centroid());
                        OpenSWMM::Render::LabelPainter::drawLabel(
                            *p, QPointF(px.x(), px.y() - ascent), text, lc);
                    }
                    p->setWorldMatrixEnabled(true);
                    p->restore();
                }
            }
        }

        // CF.3 — second pass: outline highlighted cells (box / lasso picks).
        // Drawn AFTER the depth fill so the outline sits visibly on top, even
        // over dry cells. Width compensated for current zoom so the outline
        // stays a constant ~2px regardless of zoom level.
        const QSet<int> &hi = layer_->highlightedCells();
        if (!hi.isEmpty()) {
            const QTransform wt = p->worldTransform();
            const double scale = wt.m11();
            const double penWidthScene = (scale > 0.0) ? (2.0 / scale) : 1.0;

            QPen outlinePen(QColor(255, 215, 0, 235)); // gold outline
            outlinePen.setWidthF(penWidthScene);
            outlinePen.setJoinStyle(Qt::RoundJoin);
            p->setPen(outlinePen);
            // Translucent cyan fill so the selection reads as a filled patch,
            // not just a thin outline that's easy to miss over the depth ramp.
            p->setBrush(QColor(0, 200, 255, 110));

            const int nTris = tris.size();
            for (int idx : hi) {
                if (idx < 0 || idx >= nTris)
                    continue;
                const auto &t = tris[idx];
                // Skip cells outside the exposed rect (cheap cull).
                const double tx0 = std::min({t.a.x(), t.b.x(), t.c.x()});
                const double tx1 = std::max({t.a.x(), t.b.x(), t.c.x()});
                const double ty0 = std::min({t.a.y(), t.b.y(), t.c.y()});
                const double ty1 = std::max({t.a.y(), t.b.y(), t.c.y()});
                if (!exposed.isNull() && (tx1 < exposed.left() || tx0 > exposed.right() ||
                                          ty1 < exposed.top() || ty0 > exposed.bottom()))
                    continue;
                const QPointF pts[3] = {t.a, t.b, t.c};
                p->drawConvexPolygon(pts, 3);
            }
        }

        p->restore();
    }

private:
    SWMM2DResultsLayer *layer_;
};

// ---------------------------------------------------------------------------
// SWMM2DVelocityArrowsItem — centroid arrow overlay (CF.2.3)
// ---------------------------------------------------------------------------
//
// Draws one arrow per wet triangle: anchored at the cached scene-space
// centroid, length log-scaled by |v|, color = magnitude on the velocity
// ramp. Renders above the depth fill via z-ordering (layerZValue + 0.5).
// Arrow length is kept constant in pixels by dividing by the painter's
// world-transform scale, so glyphs don't blow up at zoom-in or vanish at
// zoom-out.

class SWMM2DVelocityArrowsItem : public QGraphicsItem
{
public:
    /**
     * @param[in] layer Required nonnull borrowed layer, must outlive item.
     * @param[in] parent Optional QGraphicsItem owner.
     * @note Disables item caching, enables extended expose options, sets layer zplus0.5 and stores
     *   borrowed layer identity for tools. GUI thread only.
     */
    explicit SWMM2DVelocityArrowsItem(SWMM2DResultsLayer *layer, QGraphicsItem *parent = nullptr)
        : QGraphicsItem(parent), layer_(layer)
    {
        setFlag(QGraphicsItem::ItemUsesExtendedStyleOption, true);
        setCacheMode(QGraphicsItem::NoCache);
        // Render above the depth fill (which uses layerZValue()).
        setZValue(layer->layerZValue() + 0.5);
        setData(0, QVariant::fromValue(reinterpret_cast<quintptr>(layer)));
    }

    /**
     * @brief Notify scene of changed layer-derived bounding geometry and schedule item update; does
     *   not recompute hydraulic fields or emit canvas repaint.
     */
    void geometryChanged()
    {
        prepareGeometryChange();
        update();
    }

    /**
     * @return Borrowed layer cached scene bbox by value; includes full geometry even when water
     *   display uses a region.
     */
    QRectF boundingRect() const override { return layer_->m_sceneBBox; }

    /**
     * @param[in] p Required active painter, borrowed only for call.
     * @param[in] option Required exposed-region/style option.
     * @note GUI fallback paint; QWidget override argument unused. Hidden layer/QSG ownership/empty
     *   data short-circuit. Requires positive current velocity and delegates style-driven arrows;
     *   physical vectors use scene Y sign. Saves/restores inside glyph pass.
     */
    void paint(QPainter *p, const QStyleOptionGraphicsItem *option, QWidget *) override
    {
        if (!layer_->isVisible())
            return;
        // VS.8 — QSG ownership bypass (see SWMM2DResultsGraphicsItem).
        if (layer_->qsgOwnsRendering())
            return;
        if (!layer_->hasVelocityData())
            return;
        layer_->syncSceneTriangleDepths(); // the glyphs read the cell depths
        if (layer_->m_sceneTris.isEmpty())
            return;
        // Velocity glyphs convey both magnitude and flow direction. The
        // separate direction-only flow-arrow pass was removed (2026-06-21,
        // redundant with velocity vectors).
        paintVelocityGlyphs(p, option);
    }

private:
    /**
     * @param[in] p Required active GUI painter.
     * @param[in] option Unused exposed option; placement is anchored to whole mesh bounds to avoid
     *   tile-dependent glyph popping.
     * @note Gates velocity sublayer, clips by physical/style dry cutoff and small running-speed
     *   fraction; grid retains strongest triangle per screen bucket. Uses style length/color/heads
     *   or legacy fallback, cosmetic width and layer/sublayer alpha; saves/restores painter.
     */
    void paintVelocityGlyphs(QPainter *p, const QStyleOptionGraphicsItem *option)
    {
        // Phase 9 (2026-05-25) — sublayer.isVisible() is the authoritative
        // gate (MVC). Falls back to the legacy velocityVectorsVisible()
        // when no sublayer is bound, preserving back-compat with UI code
        // that flips the boolean directly.
        auto *velSub = layer_->velocityVectorSublayer();
        const bool wantArrows = velSub ? velSub->isVisible() : layer_->velocityVectorsVisible();
        if (!wantArrows)
            return;

        Q_UNUSED(option); // V0 (Issue 5) — no longer cull glyphs to the
                          // repainted tile (option->exposedRect); the view
                          // clips painting, so the placement domain is stable.
        const auto &tris = layer_->m_sceneTris;
        const qreal alpha = std::clamp<qreal>(layer_->velocityOpacity(), 0.0, 1.0);

        // VS.8 — the VelocityVectorStyle bag is the single source of truth
        // for sizing / color / placement. The legacy layer fields survive
        // only for the (never-hit) no-sublayer case.
        const OpenSWMM::Render::VelocityVectorStyle *vs = velSub ? velSub->vectorStyle() : nullptr;

        const double dryCut =
            vs ? std::max(vs->dryDepthCutoff(), layer_->dryDepth()) : layer_->dryDepth();
        const double maxVel = std::max(layer_->maxVelocity(), 1e-6);

        // Convert pixel-space arrow length to scene units so glyphs render
        // at a constant on-screen size regardless of zoom.
        const QTransform xf = p->worldTransform();
        const double scale = std::max(std::abs(xf.m11()), 1e-9); // assume uniform scale
        const double pxToScene = 1.0 / scale;

        // Pen width also kept constant in pixels.
        QPen pen;
        pen.setCosmetic(true);
        pen.setWidthF(vs ? vs->shaftWidthPx() : 1.5);
        pen.setCapStyle(Qt::RoundCap);

        p->save();
        p->setOpacity(p->opacity() * layer_->opacity() * alpha);

        // Skip cells whose magnitude is below 0.01% of the running peak —
        // numerical noise without clipping real flow on slow shallow runs.
        const double vmagSkip = std::max(static_cast<double>(maxVel) * 1e-4, 1e-9);

        auto drawGlyph = [&](const SWMM2DResultsLayer::SceneTri &t) {
            // Glyph length: style-driven scaling (linear / sqrt / log with
            // min/max pixel clamps); legacy normalized-log fallback when no
            // style bag is bound.
            double lenPx = 0.0;
            if (vs) {
                lenPx = vs->glyphLengthPxForSpeed(t.vmag);
            } else {
                const double mag_norm = std::clamp(t.vmag / maxVel, 0.0, 1.0);
                lenPx = layer_->velocityArrowScale() * std::log1p(mag_norm) / std::log1p(1.0);
            }
            const double len_scene = pxToScene * lenPx;
            if (len_scene <= 0.0)
                return;

            const double inv_vmag = 1.0 / t.vmag;
            const double dx = t.vx * inv_vmag * len_scene;
            const double dy = t.vy * inv_vmag * len_scene;

            if (vs) {
                pen.setColor(vs->colorForSpeed(t.vmag));
            } else {
                int r, g, b;
                velocityColorRgb(t.vmag, maxVel, r, g, b);
                pen.setColor(QColor(r, g, b));
            }
            p->setPen(pen);

            const QPointF tail = t.centroid();
            const QPointF head(tail.x() + dx, tail.y() + dy);
            p->drawLine(tail, head);

            // Chevron arrowhead — two short legs at ±25° from the back-facing direction.
            const double headLen = vs ? vs->headSizePx() * pxToScene : len_scene * 0.32;
            const double cosA = std::cos(0.43); // ≈25°
            const double sinA = std::sin(0.43);
            const double ux = -dx / len_scene; // unit vector head → tail
            const double uy = -dy / len_scene;
            const QPointF left(head.x() + headLen * (ux * cosA - uy * sinA),
                               head.y() + headLen * (ux * sinA + uy * cosA));
            const QPointF right(head.x() + headLen * (ux * cosA + uy * sinA),
                                head.y() + headLen * (-ux * sinA + uy * cosA));
            p->drawLine(head, left);
            p->drawLine(head, right);
        };

        // VS.8 — screen-grid placement: one glyph per glyphSpacingPx-sized
        // cell, keyed to the strongest |v| triangle whose centroid lands in
        // it. Spacing <= 1 px degenerates to per-cell glyphs (legacy look).
        const double spacingPx = vs ? vs->glyphSpacingPx() : 0.0;
        if (spacingPx > 1.0) {
            // V0 (Issue 5) — key the placement grid to the WHOLE mesh bbox, not
            // option->exposedRect. exposedRect is only the repainted tile during
            // a partial QGraphicsView update, so keying the grid to it made
            // arrows appear/disappear with whatever sub-rectangle Qt happened to
            // invalidate ("renders only portions sometimes"). The view still
            // clips the actual painting to the exposed region, so this is correct
            // and only re-buckets over a stable domain.
            const QRectF area = layer_->m_sceneBBox;
            const double gridStep = spacingPx * pxToScene;
            if (gridStep > 0.0 && area.isValid()) {
                const int nCols = std::max(1, int(area.width() / gridStep));
                const int nRows = std::max(1, int(area.height() / gridStep));
                const double cellW = area.width() / double(nCols);
                const double cellH = area.height() / double(nRows);
                QHash<qint64, int> bucket;
                for (int i = 0; i < tris.size(); ++i) {
                    const auto &t = tris[i];
                    if (t.depth < dryCut)
                        continue;
                    if (t.vmag < vmagSkip)
                        continue;
                    const QPointF centroid = t.centroid();
                    const double rx = centroid.x() - area.left();
                    const double ry = centroid.y() - area.top();
                    if (rx < 0 || ry < 0 || rx > area.width() || ry > area.height())
                        continue;
                    const int cx = std::min(nCols - 1, int(rx / cellW));
                    const int cy = std::min(nRows - 1, int(ry / cellH));
                    const qint64 key = qint64(cy) * nCols + cx;
                    const auto it = bucket.constFind(key);
                    if (it == bucket.constEnd() || tris[it.value()].vmag < t.vmag)
                        bucket.insert(key, i);
                }
                for (auto it = bucket.constBegin(); it != bucket.constEnd(); ++it)
                    drawGlyph(tris[it.value()]);
            }
        } else {
            // V0 (Issue 5) — no per-centroid exposedRect cull; the view already
            // clips to the dirty region, and culling to the tile dropped arrows
            // outside whatever sub-rectangle was repainted.
            for (const auto &t : tris) {
                if (t.depth < dryCut)
                    continue;
                if (t.vmag < vmagSkip)
                    continue; // sub-threshold cell
                drawGlyph(t);
            }
        }

        p->restore();
    }

private:
    SWMM2DResultsLayer *layer_;
};

// ===========================================================================
// EngineMesh2DSource
// ===========================================================================

EngineMesh2DSource::EngineMesh2DSource(std::vector<double> vx, std::vector<double> vy,
                                       std::vector<double> vz, std::vector<std::array<int, 3>> tris)
    : vx_(std::move(vx)), vy_(std::move(vy)), vz_(std::move(vz))
{
    cells_.resize(tris.size());
    for (size_t i = 0; i < tris.size(); ++i)
        cells_[i] = {tris[i][0], tris[i][1], tris[i][2], -1};
}

EngineMesh2DSource::EngineMesh2DSource(std::vector<double> vx, std::vector<double> vy,
                                       std::vector<double> vz,
                                       std::vector<std::array<int, 4>> cells)
    : vx_(std::move(vx)), vy_(std::move(vy)), vz_(std::move(vz)), cells_(std::move(cells))
{
}

std::vector<float> EngineMesh2DSource::toEdgeSlots_(std::vector<float> a) const
{
    // Transitional: an all-triangle engine may still hand the runner
    // stride-3 bulk edge arrays (swmm_2d_edge_stride() == 3). Spread them
    // into the padded stride-4 layout the layer indexes with mesh::edgeSlot;
    // arrays already in that layout (or of any other size) pass through
    // untouched so the layer's size checks decide.
    const size_t nCells = cells_.size();
    if (mesh::kEdgeStride == 3 || a.size() != nCells * 3 || nCells == 0)
        return a;
    for (const auto &c : cells_)
        if (c[3] >= 0)
            return a; // quads present: stride 3 cannot be right
    std::vector<float> out(mesh::edgeSlotCount(static_cast<int>(nCells)), 0.0f);
    for (size_t c = 0; c < nCells; ++c)
        for (int e = 0; e < 3; ++e)
            out[size_t(mesh::edgeSlot(static_cast<int>(c), e))] = a[c * 3 + size_t(e)];
    return out;
}

void EngineMesh2DSource::pushDepths(std::vector<float> depths, QDateTime simTime, double elapsedSec)
{
    // Native velocity or flux may arrive before depth for the same tick.
    // Merge into that tick so its first depth publication has matching fields.
    if (!history_.empty() && history_.back().depths.empty() &&
        std::abs(history_.back().elapsed_sec - elapsedSec) < 1e-6) {
        history_.back().depths = std::move(depths);
        history_.back().sim_time = simTime;
        ++history_.back().revision;
        enforceCap_();
        return;
    }
    Tick t;
    t.depths = std::move(depths);
    t.sim_time = simTime;
    t.elapsed_sec = elapsedSec;
    history_.emplace_back(std::move(t));
    enforceCap_();
}

void EngineMesh2DSource::pushFlux(std::vector<float> flux, QDateTime simTime, double elapsedSec)
{
    // Pair with the most recently pushed depths frame when the elapsed times
    // match; otherwise (depths came earlier and a new tick has begun, or
    // depths haven't arrived yet) append a tick with empty depths so that
    // readEdgeFluxAt at this index still works.
    if (!flux.empty()) {
        flux = toEdgeSlots_(std::move(flux));
        has_flux_ = true;
    }
    if (!history_.empty() && std::abs(history_.back().elapsed_sec - elapsedSec) < 1e-6) {
        history_.back().flux = std::move(flux);
        ++history_.back().revision;
        return;
    }
    Tick t;
    t.flux = std::move(flux);
    t.sim_time = simTime;
    t.elapsed_sec = elapsedSec;
    history_.emplace_back(std::move(t));
    enforceCap_();
}

bool EngineMesh2DSource::pushVelocities(std::vector<float> vx, std::vector<float> vy,
                                       QDateTime simTime, double elapsedSec)
{
    if (vx.size() != cells_.size() || vy.size() != cells_.size() ||
        !std::isfinite(elapsedSec))
        return false;
    has_velocity_ = true;
    if (!history_.empty() && std::abs(history_.back().elapsed_sec - elapsedSec) < 1e-6) {
        history_.back().velocity_x = std::move(vx);
        history_.back().velocity_y = std::move(vy);
        ++history_.back().revision;
    } else {
        Tick t;
        t.velocity_x = std::move(vx);
        t.velocity_y = std::move(vy);
        t.sim_time = simTime;
        t.elapsed_sec = elapsedSec;
        history_.emplace_back(std::move(t));
    }
    enforceCap_();
    return true;
}

void EngineMesh2DSource::pushVertexSignedDepths(std::vector<double> depths, QDateTime simTime,
                                                double elapsedSec)
{
    // SIGNED render depths (η_v − z_v) from the engine's wet-masked
    // reconstruction — the datum subtraction already happened engine-side in
    // double, so compact floats lose nothing. NO clamping: negatives over the
    // dry side of partially wet cells are the sub-cell shoreline signal the
    // barycentric blend needs.
    std::vector<float> vdepths(depths.size(), 0.0f);
    for (size_t v = 0; v < depths.size(); ++v)
        vdepths[v] = float(depths[v]);

    // Pair with the tick whose elapsed time matches (same convention as
    // pushFlux); otherwise open a new tick with empty depths so a late
    // depths push folds in.
    if (!history_.empty() && std::abs(history_.back().elapsed_sec - elapsedSec) < 1e-6) {
        history_.back().vertex_depths = std::move(vdepths);
        return;
    }
    Tick t;
    t.vertex_depths = std::move(vdepths);
    t.sim_time = simTime;
    t.elapsed_sec = elapsedSec;
    history_.emplace_back(std::move(t));
    enforceCap_();
}

void EngineMesh2DSource::pushRainfall(std::vector<float> rainfall, std::vector<float> rainCum,
                                      QDateTime simTime, double elapsedSec)
{
    // Same tick-pairing convention as pushFlux.
    if (!history_.empty() && std::abs(history_.back().elapsed_sec - elapsedSec) < 1e-6) {
        history_.back().rainfall = std::move(rainfall);
        history_.back().rain_cum = std::move(rainCum);
        has_rainfall_ = true;
        return;
    }
    Tick t;
    t.rainfall = std::move(rainfall);
    t.rain_cum = std::move(rainCum);
    t.sim_time = simTime;
    t.elapsed_sec = elapsedSec;
    history_.emplace_back(std::move(t));
    has_rainfall_ = true;
    enforceCap_();
}

void EngineMesh2DSource::pushHeads(std::vector<float> heads, QDateTime simTime, double elapsedSec)
{
    // Same tick-pairing convention as pushFlux.
    if (!history_.empty() && std::abs(history_.back().elapsed_sec - elapsedSec) < 1e-6) {
        history_.back().heads = std::move(heads);
        has_heads_ = true;
        return;
    }
    Tick t;
    t.heads = std::move(heads);
    t.sim_time = simTime;
    t.elapsed_sec = elapsedSec;
    history_.emplace_back(std::move(t));
    has_heads_ = true;
    enforceCap_();
}

void EngineMesh2DSource::pushBlownOutLids(QStringList blown, QDateTime simTime, double elapsedSec)
{
    has_lids_ = true;
    // Same tick-pairing convention as pushHeads.
    if (!history_.empty() && std::abs(history_.back().elapsed_sec - elapsedSec) < 1e-6) {
        history_.back().blown_lids = std::move(blown);
        return;
    }
    Tick t;
    t.blown_lids = std::move(blown);
    t.sim_time = simTime;
    t.elapsed_sec = elapsedSec;
    history_.emplace_back(std::move(t));
    enforceCap_();
}

bool EngineMesh2DSource::readBlownOutLidsAt(int timeIdx, QStringList &blown)
{
    blown.clear();
    if (timeIdx >= 0 && timeIdx < int(history_.size()))
        blown = history_[std::size_t(timeIdx)].blown_lids;
    return has_lids_;
}

void EngineMesh2DSource::setEnvelopes(std::vector<float> maxDepth, std::vector<float> maxVel)
{
    env_max_depth_ = std::move(maxDepth);
    env_max_vel_ = std::move(maxVel);
}

void EngineMesh2DSource::setHistoryPinned(bool pinned)
{
    pinned_ = pinned;
    if (!pinned_)
        enforceCap_();
}

bool EngineMesh2DSource::pushFaceVariables(openswmmvis::io::Mesh2DLiveVariablesPtr frame,
                                           QDateTime simTime, double elapsedSec)
{
    if (!frame || frame->cellCount != triangleCount() || !std::isfinite(elapsedSec) ||
        frame->variables.isEmpty())
        return false;
    QSet<QString> keys;
    for (const auto &v : frame->variables) {
        const QString key = v.descriptor.key();
        if (key.isEmpty() || keys.contains(key) || v.values.size() != cells_.size() ||
            v.status.size() != cells_.size())
            return false;
        keys.insert(key);
        for (const auto &known : live_variables_)
            if (known.key() == key &&
                (known.units != v.descriptor.units || known.unitsKnown != v.descriptor.unitsKnown ||
                 known.zone != v.descriptor.zone || known.temporal != v.descriptor.temporal))
                return false; // never relabel old numerical values with new units
    }
    for (const auto &v : frame->variables) {
        bool known = false;
        for (const auto &d : live_variables_)
            if (d.key() == v.descriptor.key()) {
                known = true;
                break;
            }
        if (!known)
            live_variables_.append(v.descriptor);
    }
    for (const auto &warning : frame->warnings)
        if (!live_variable_warnings_.contains(warning))
            live_variable_warnings_.append(warning);
    if (!history_.empty() && std::abs(history_.back().elapsed_sec - elapsedSec) < 1e-6)
        history_.back().variables = std::move(frame);
    else {
        Tick tick;
        tick.variables = std::move(frame);
        tick.sim_time = simTime;
        tick.elapsed_sec = elapsedSec;
        history_.push_back(std::move(tick));
    }
    // A queued chemical payload can complete an already-observed hydraulic
    // frame without changing timeCount; invalidate generic frame/catalog caches.
    ++variable_generation_;
    enforceCap_();
    return true;
}

namespace
{
/**
 * @param[in] dataset Saved-file dataset name.
 * @param[in] label Saved-file long_name.
 * @param[in] units Saved-file units.
 * @return Surface descriptor matching what Mesh2DH5Reader reports for the saved dataset.
 */
openswmmvis::io::Mesh2DResultVariable liveHydraulicVariable(const char *dataset, const char *label,
                                                            const char *units)
{
    openswmmvis::io::Mesh2DResultVariable v;
    v.dataset = QString::fromLatin1(dataset);
    v.label = QStringLiteral("Surface — ") + QString::fromLatin1(label);
    v.units = QString::fromLatin1(units);
    v.unitsKnown = true;
    return v;
}
/** @return True for the hydraulic datasets the live feed serves outside live_variables_. */
bool liveHydraulicDataset(const QString &dataset)
{
    return dataset == QLatin1String("Mesh2_face_depth") ||
           dataset == QLatin1String("Mesh2_face_head") ||
           dataset == QLatin1String("Mesh2_face_vx") || dataset == QLatin1String("Mesh2_face_vy");
}
} // namespace

QVector<openswmmvis::io::Mesh2DResultVariable>
EngineMesh2DSource::faceVariables(QStringList *warnings) const
{
    if (warnings)
        *warnings = live_variable_warnings_;
    QVector<openswmmvis::io::Mesh2DResultVariable> variables;
    for (const auto &v : live_variables_)
        if (!liveHydraulicDataset(v.dataset) ||
            v.domain != openswmmvis::io::Mesh2DResultVariable::Domain::Surface)
            variables.append(v);
    // The hydraulic fields the live feed carries, under the saved file's names,
    // so depth and velocity rows exist (and keep their styles) while running.
    if (!history_.empty()) {
        variables.append(liveHydraulicVariable("Mesh2_face_depth", "overland flow depth", "m"));
        if (has_heads_)
            variables.append(liveHydraulicVariable("Mesh2_face_head", "total hydraulic head", "m"));
        if (hasFaceField("Mesh2_face_vx")) {
            variables.append(liveHydraulicVariable("Mesh2_face_vx", "cell velocity X", "m s-1"));
            variables.append(liveHydraulicVariable("Mesh2_face_vy", "cell velocity Y", "m s-1"));
        }
    }
    for (auto &v : variables)
        v.frameCount =
            v.temporal == openswmmvis::io::Mesh2DResultVariable::Temporal::Static ? 0 : timeCount();
    variables += openswmmvis::io::derivedResultVariables(variables, warnings);
    return variables;
}

bool EngineMesh2DSource::readFaceVariableAt(const openswmmvis::io::Mesh2DResultVariable &variable,
                                            int timeIdx, std::vector<float> &values,
                                            std::vector<openswmmvis::io::Mesh2DValueStatus> &status)
{
    using Status = openswmmvis::io::Mesh2DValueStatus;
    values.clear();
    status.clear();
    if (variable.derived)
        return openswmmvis::io::readDerivedVariableAt(
            variable, timeIdx,
            [this](const openswmmvis::io::Mesh2DResultVariable &input, int time,
                   std::vector<float> &out, std::vector<Status> &flags) {
                return readFaceVariableAt(input, time, out, flags);
            },
            values, status);
    if (variable.domain == openswmmvis::io::Mesh2DResultVariable::Domain::Surface &&
        variable.species.isEmpty() && variable.layer < 0 &&
        liveHydraulicDataset(variable.dataset)) {
        const QByteArray name = variable.dataset.toLatin1();
        const bool ok = variable.dataset == QLatin1String("Mesh2_face_depth")
                            ? readDepthsAt(timeIdx, values)
                            : readFaceFieldAt(name.constData(), timeIdx, values);
        if (!ok || values.size() != cells_.size()) {
            values.clear();
            return false;
        }
        status.assign(values.size(), Status::Valid);
        for (size_t c = 0; c < values.size(); ++c)
            if (!std::isfinite(values[c]))
                status[c] = Status::Missing;
        return true;
    }
    const openswmmvis::io::Mesh2DResultVariable *known = nullptr;
    for (const auto &v : live_variables_)
        if (v.key() == variable.key() && v.zone == variable.zone) {
            known = &v;
            break;
        }
    if (!known)
        return false;
    const bool independent =
        known->temporal == openswmmvis::io::Mesh2DResultVariable::Temporal::Static;
    if (!independent && (timeIdx < 0 || timeIdx >= timeCount()))
        return false;
    // Static base elevation remains available even if frame zero predates the
    // first chemical/GW snapshot. It has no requested report index.
    const int begin = independent ? 0 : timeIdx, end = independent ? timeCount() : timeIdx + 1;
    for (int i = begin; i < end; ++i) {
        const auto &frame = history_[size_t(i)].variables;
        if (frame)
            for (const auto &v : frame->variables)
                if (v.descriptor.key() == variable.key() && v.descriptor.zone == variable.zone) {
                    values = v.values;
                    status = v.status;
                    return true;
                }
    }
    // The species exists in this run but this retained tick did not carry it.
    // Preserve the gap instead of borrowing values from another time/row.
    values.assign(cells_.size(), std::numeric_limits<float>::quiet_NaN());
    status.assign(cells_.size(), Status::Missing);
    return true;
}

size_t EngineMesh2DSource::historyBytes() const
{
    size_t n = 0;
    for (const Tick &t : history_)
        n += t.depths.size() + t.flux.size() + t.vertex_depths.size() + t.rainfall.size() +
             t.rain_cum.size() + t.heads.size() + t.velocity_x.size() + t.velocity_y.size();
    size_t bytes = n * sizeof(float);
    for (const Tick &t : history_)
        if (t.variables)
            bytes += t.variables->payloadBytes();
    return bytes;
}

void EngineMesh2DSource::enforceCap_()
{
    if (pinned_)
        return; // an export holds frame indices; thin on unpin
    const bool overFrames = max_frames_ >= 8 && static_cast<int>(history_.size()) > max_frames_;
    const bool overBytes = max_bytes_ > 0 && historyBytes() > max_bytes_;
    if (!overFrames && !overBytes)
        return;

    // Thin the OLDER half 2:1 (keep every other frame), keep the newer half
    // whole: recent frames stay at full cadence, the far past coarsens
    // geometrically. Sim times travel with the frames. Repeat until under
    // both bounds; the byte target sits at 75 % of the budget so the next
    // ticks do not land straight back on it.
    const size_t byteTarget = max_bytes_ - max_bytes_ / 4;
    while (history_.size() >= 8) {
        const size_t n = history_.size(), half = n / 2;
        std::vector<Tick> kept;
        kept.reserve(n - half / 2);
        for (size_t i = 0; i < half; i += 2)
            kept.emplace_back(std::move(history_[i]));
        for (size_t i = half; i < n; ++i)
            kept.emplace_back(std::move(history_[i]));
        history_ = std::move(kept);

        const bool framesOk = max_frames_ < 8 || static_cast<int>(history_.size()) <= max_frames_;
        const bool bytesOk = max_bytes_ == 0 || historyBytes() <= byteTarget;
        if (framesOk && bytesOk)
            break;
    }
    ++generation_;
}

bool EngineMesh2DSource::readDepthAt(int timeIdx, int cell, float &out)
{
    if (timeIdx < 0 || timeIdx >= static_cast<int>(history_.size()))
        return false;
    const auto &d = history_[static_cast<size_t>(timeIdx)].depths;
    if (cell < 0 || cell >= static_cast<int>(d.size()))
        return false;
    out = d[static_cast<size_t>(cell)];
    return true;
}

bool EngineMesh2DSource::hasFaceField(const char *dataset) const
{
    if (!dataset)
        return false;
    if (std::strcmp(dataset, "Mesh2_face_rainfall") == 0 ||
        std::strcmp(dataset, "Mesh2_face_rain_cum") == 0)
        return has_rainfall_;
    if (std::strcmp(dataset, "Mesh2_face_head") == 0)
        return has_heads_;
    if (std::strcmp(dataset, "Mesh2_face_vx") == 0 || std::strcmp(dataset, "Mesh2_face_vy") == 0)
        return has_velocity_ || (has_flux_ && !edge_length_.empty());
    return false;
}

bool EngineMesh2DSource::readFaceFieldAt(const char *dataset, int timeIdx,
                                         std::vector<float> &values)
{
    if (!hasFaceField(dataset))
        return false;
    if (timeIdx < 0 || timeIdx >= static_cast<int>(history_.size())) {
        values.assign(cells_.size(), 0.0f);
        return false;
    }
    const bool wantVx = std::strcmp(dataset, "Mesh2_face_vx") == 0;
    const bool wantVy = std::strcmp(dataset, "Mesh2_face_vy") == 0;
    if (wantVx || wantVy) {
        const auto& tick = history_[static_cast<size_t>(timeIdx)];
        if (tick.velocity_x.size() == cells_.size() && tick.velocity_y.size() == cells_.size()) {
            values = wantVx ? tick.velocity_x : tick.velocity_y;
            return true;
        }
        std::vector<float> vx, vy;
        if (!reconstructVelocity_(timeIdx, vx, vy)) {
            values.assign(cells_.size(), 0.0f);
            return false;
        }
        values = wantVx ? std::move(vx) : std::move(vy);
        return true;
    }
    const Tick &t = history_[timeIdx];
    const auto &src = (std::strcmp(dataset, "Mesh2_face_rainfall") == 0)   ? t.rainfall
                      : (std::strcmp(dataset, "Mesh2_face_rain_cum") == 0) ? t.rain_cum
                                                                           : t.heads;
    if (src.empty()) {
        // Tick pushed before this field's message landed — caller skips it.
        values.assign(cells_.size(), 0.0f);
        return false;
    }
    values = src;
    return true;
}

bool EngineMesh2DSource::readFaceFieldCellsAt(const char *dataset, int timeIdx,
                                             const std::vector<int> &cells,
                                             std::vector<float> &values)
{
    const bool wantVx = dataset && std::strcmp(dataset, "Mesh2_face_vx") == 0;
    const bool wantVy = dataset && std::strcmp(dataset, "Mesh2_face_vy") == 0;
    if ((wantVx || wantVy) && timeIdx >= 0 && timeIdx < int(history_.size())) {
        const auto& tick = history_[size_t(timeIdx)];
        if (tick.velocity_x.size() == cells_.size() && tick.velocity_y.size() == cells_.size()) {
            if (!openswmmvis::io::validHydraulicCells(cells, int(cells_.size())))
                return false;
            const auto& src = wantVx ? tick.velocity_x : tick.velocity_y;
            values.resize(cells.size());
            for (size_t i = 0; i < cells.size(); ++i)
                values[i] = src[size_t(cells[i])];
            return true;
        }
    }
    return IMesh2DSource::readFaceFieldCellsAt(dataset, timeIdx, cells, values);
}

bool EngineMesh2DSource::reconstructVelocity_(int timeIdx, std::vector<float> &vx,
                                              std::vector<float> &vy) const
{
    const Tick &t = history_[static_cast<size_t>(timeIdx)];
    const size_t nCell = cells_.size();
    const size_t nSlots = size_t(mesh::edgeSlotCount(static_cast<int>(nCell)));
    if (t.flux.size() != nSlots || t.depths.size() != nCell || edge_length_.size() != nSlots)
        return false;

    // The engine's computeFaceVelocity: RT0 specific discharge from the
    // outward-positive edge fluxes, ÷ depth for velocity, zero below the
    // dry threshold. The API flux already carries the outward sign, so this
    // is the physical (down-gradient) velocity the HDF5 Mesh2_face_vx/vy hold.
    vx.assign(nCell, 0.0f);
    vy.assign(nCell, 0.0f);
    for (size_t c = 0; c < nCell; ++c) {
        const double depth = t.depths[c];
        if (depth < dry_depth_)
            continue;
        double qx = 0.0, qy = 0.0;
        if (!mesh::cellVelocity(static_cast<int>(c), cellVertexCount(cells_[c]), t.flux.data(),
                                edge_length_.data(), edge_nx_.data(), edge_ny_.data(), depth,
                                dry_depth_, qx, qy))
            continue;
        vx[c] = static_cast<float>(qx);
        vy[c] = static_cast<float>(qy);
    }
    return true;
}

bool EngineMesh2DSource::readFaceEnvelope(const char *dataset, std::vector<float> &values)
{
    if (!dataset)
        return false;
    const std::vector<float> *src = nullptr;
    if (std::strcmp(dataset, "Mesh2_face_max_depth") == 0)
        src = &env_max_depth_;
    else if (std::strcmp(dataset, "Mesh2_face_max_velocity") == 0)
        src = &env_max_vel_;
    if (!src || src->empty())
        return false;
    values = *src;
    return true;
}

void EngineMesh2DSource::setEdgeGeometry(std::vector<float> length, std::vector<float> nx,
                                         std::vector<float> ny)
{
    edge_length_ = toEdgeSlots_(std::move(length));
    edge_nx_ = toEdgeSlots_(std::move(nx));
    edge_ny_ = toEdgeSlots_(std::move(ny));
}

bool EngineMesh2DSource::readMeshGeometry(std::vector<double> &vx, std::vector<double> &vy,
                                          std::vector<double> &vz,
                                          std::vector<std::array<int, 3>> &tris)
{
    vx = vx_;
    vy = vy_;
    vz = vz_;
    std::vector<int> triCell, cellTri0;
    buildDisplayFan(vx_, vy_, vz_, cells_, tris, triCell, cellTri0, nullptr);
    return true;
}

bool EngineMesh2DSource::readCells(std::vector<double> &vx, std::vector<double> &vy,
                                   std::vector<double> &vz, std::vector<std::array<int, 4>> &cells)
{
    vx = vx_;
    vy = vy_;
    vz = vz_;
    cells = cells_;
    return true;
}

bool EngineMesh2DSource::readDepthsAt(int timeIdx, std::vector<float> &depths)
{
    if (timeIdx < 0 || timeIdx >= static_cast<int>(history_.size())) {
        depths.assign(cells_.size(), 0.0f);
        return false;
    }
    depths = history_[timeIdx].depths;
    return true;
}

QDateTime EngineMesh2DSource::simTimeAt(int i) const
{
    if (i < 0 || i >= static_cast<int>(history_.size()))
        return {};
    return history_[i].sim_time;
}

std::shared_ptr<const openswmmvis::io::Mesh2DHydraulicFrame>
EngineMesh2DSource::readHydraulicCellsAt(int time, const std::vector<int> &ids)
{
    using namespace openswmmvis::io;
    if (time < 0 || time >= int(history_.size()) || !validHydraulicCells(ids, int(cells_.size())))
        return {};
    const auto &tick = history_[size_t(time)];
    if (tick.depths.size() != cells_.size())
        return {};
    auto out = std::make_shared<Mesh2DHydraulicFrame>();
    out->time = time;
    out->generation = generation_;
    out->revision = tick.revision;
    out->cells = ids;
    out->depths.reserve(ids.size());
    const bool flux = tick.flux.size() == cells_.size() * 4;
    if (flux)
        out->flux.reserve(ids.size() * 4);
    for (int cell : ids) {
        out->depths.push_back(tick.depths[size_t(cell)]);
        if (flux)
            out->flux.insert(out->flux.end(), tick.flux.begin() + 4 * size_t(cell),
                             tick.flux.begin() + 4 * size_t(cell) + 4);
    }
    return out;
}

bool EngineMesh2DSource::readEdgeFluxAt(int timeIdx, std::vector<float> &flux)
{
    const size_t n3 = size_t(mesh::edgeSlotCount(static_cast<int>(cells_.size())));
    if (timeIdx < 0 || timeIdx >= static_cast<int>(history_.size())) {
        flux.assign(n3, 0.0f);
        return false;
    }
    const auto &src = history_[timeIdx].flux;
    if (src.empty()) {
        // Tick was pushed via pushDepths only — engine lacks the flux API.
        flux.assign(n3, 0.0f);
        return false;
    }
    flux = src;
    return true;
}

bool EngineMesh2DSource::readEdgeGeometry(std::vector<float> &length, std::vector<float> &nx,
                                          std::vector<float> &ny)
{
    if (edge_length_.empty())
        return false;
    length = edge_length_;
    nx = edge_nx_;
    ny = edge_ny_;
    return true;
}

bool EngineMesh2DSource::readVertexDepthsAt(int timeIdx, std::vector<float> &vdepths)
{
    if (timeIdx < 0 || timeIdx >= static_cast<int>(history_.size()))
        return false;
    const auto &src = history_[timeIdx].vertex_depths;
    if (src.empty()) {
        // Tick was pushed without heads — engine lacks the vertex API (or
        // the heads message hasn't landed yet); caller falls back.
        return false;
    }
    vdepths = src;
    return true;
}

// ===========================================================================
// HDF5Mesh2DSource
// ===========================================================================

HDF5Mesh2DSource::HDF5Mesh2DSource() : reader_(std::make_unique<openswmmvis::io::Mesh2DH5Reader>())
{
}

HDF5Mesh2DSource::~HDF5Mesh2DSource() = default;

bool HDF5Mesh2DSource::open(const QString &path)
{
    ++open_generation_;
    cached_times_.clear();
    path_ = path;
    const bool opened = reader_->open(path);
    // 3D 10M open (2026-12-23): what the GUI asks while a worker reads the mesh (the time axis,
    // the result catalog, whether edge fluxes were written, the coupling nodes with lid states),
    // read now, before any worker exists.
    if (!opened || !reader_->readTimes(cached_times_))
        cached_times_.clear();
    readVariables_();
    edge_flux_present_ = opened && reader_->hasEdgeFlux();
    lid_nodes_read_ = open_generation_;
    int lidFrames = 0;
    if (!opened || !reader_->readCouplingNodeLidNodes(lid_nodes_, lidFrames))
        lid_nodes_.clear();
    return opened;
}

int HDF5Mesh2DSource::vertexCount() const
{
    return reader_->vertexCount();
}
// Cells (faces), not display triangles — per-face datasets are [nTime, nFace].
int HDF5Mesh2DSource::triangleCount() const
{
    return reader_->cellCount();
}
int HDF5Mesh2DSource::timeCount() const
{
    return reader_->timeCount();
}

bool HDF5Mesh2DSource::readMeshGeometry(std::vector<double> &vx, std::vector<double> &vy,
                                        std::vector<double> &vz,
                                        std::vector<std::array<int, 3>> &tris)
{
    // The reader's readTriangles is the DISPLAY fan (G0/G1 contract).
    if (!reader_->readMeshGeometry(vx, vy, vz))
        return false;
    return reader_->readTriangles(tris);
}

bool HDF5Mesh2DSource::readCells(std::vector<double> &vx, std::vector<double> &vy,
                                 std::vector<double> &vz, std::vector<std::array<int, 4>> &cells)
{
    if (!reader_->readMeshGeometry(vx, vy, vz))
        return false;
    return reader_->readCells(cells);
}

openswmmvis::io::CoordinateReference HDF5Mesh2DSource::coordinateReference() const
{
    openswmmvis::io::CoordinateReference ref;
    if (reader_)
        reader_->readCoordinateReference(ref); // leaves ref undeclared on old files
    return ref;
}

QString HDF5Mesh2DSource::rootStringAttribute(const char *name) const
{
    QString value;
    if (reader_)
        reader_->readRootStringAttribute(name, value);
    return value;
}

bool HDF5Mesh2DSource::readDepthsAt(int timeIdx, std::vector<float> &depths)
{
    return reader_->readDepthsAt(timeIdx, depths);
}

bool HDF5Mesh2DSource::readDepthAt(int time, int cell, float &out)
{
    return reader_->readDepthAt(time, cell, out);
}

std::shared_ptr<const openswmmvis::io::Mesh2DHydraulicFrame>
HDF5Mesh2DSource::readHydraulicCellsAt(int time, const std::vector<int> &ids)
{
    auto out = std::make_shared<openswmmvis::io::Mesh2DHydraulicFrame>();
    if (!reader_->readHydraulicCellsAt(time, ids, out->depths, out->flux))
        return {};
    out->time = time;
    out->generation = historyGeneration();
    out->revision = frameContentRevision(time);
    out->cells = ids;
    return out;
}

bool HDF5Mesh2DSource::readEdgeFluxAt(int timeIdx, std::vector<float> &flux)
{
    return reader_->readEdgeFluxAt(timeIdx, flux);
}

std::optional<bool> HDF5Mesh2DSource::edgeFluxPresent() const
{
    return edge_flux_present_;
}

bool HDF5Mesh2DSource::hasFaceField(const char *dataset) const
{
    return reader_ && reader_->hasFaceField(dataset);
}

bool HDF5Mesh2DSource::readBlownOutLidsAt(int timeIdx, QStringList &blown)
{
    blown.clear();
    if (!reader_)
        return false;
    if (lid_nodes_read_ != open_generation_) {
        lid_nodes_read_ = open_generation_;
        int frames = 0;
        if (!reader_->readCouplingNodeLidNodes(lid_nodes_, frames))
            lid_nodes_.clear();
    }
    if (lid_nodes_.isEmpty())
        return false;
    if (timeIdx < 0) // no frame shown: none blown, and no read (it would wait for the HDF5 lock)
        return true;
    std::vector<int> codes;
    if (reader_->readCouplingNodeLidStatesAt(timeIdx, codes) &&
        int(codes.size()) == lid_nodes_.size())
        for (int i = 0; i < lid_nodes_.size(); ++i)
            if (codes[std::size_t(i)] == 2)
                blown.append(lid_nodes_[i]);
    return true;
}

bool HDF5Mesh2DSource::readFaceFieldAt(const char *dataset, int timeIdx, std::vector<float> &values)
{
    return reader_->readFaceFieldAt(dataset, timeIdx, values);
}
bool HDF5Mesh2DSource::readFaceFieldCellsAt(const char *dataset, int time,
                                            const std::vector<int> &cells,
                                            std::vector<float> &values)
{
    return reader_->readFaceFieldCellsAt(dataset, time, cells, values);
}

bool HDF5Mesh2DSource::readFaceEnvelope(const char *dataset, std::vector<float> &values)
{
    return reader_ && reader_->readFaceEnvelope(dataset, values);
}

bool HDF5Mesh2DSource::readEdgeGeometry(std::vector<float> &length, std::vector<float> &nx,
                                        std::vector<float> &ny)
{
    return reader_->readEdgeGeometry(length, nx, ny);
}

bool HDF5Mesh2DSource::readVertexDepthsAt(int timeIdx, std::vector<float> &vdepths)
{
    // Only the SIGNED wet-masked render field (/Mesh2_node_depth) is consumed.
    // The legacy /Mesh2_node_head solver field is deliberately ignored: its
    // stencil blends DRY-cell bed elevations into shoreline vertices, which
    // rendered water climbing adverse slopes/bed steps with no driving head.
    // Files that predate the new dataset fall back (return false) to the
    // GUI-side wet-only reconstruction, which is free of that artifact.
    if (!reader_->readVertexSignedDepthsAt(timeIdx, depth_buf_))
        return false;
    vdepths = depth_buf_;
    return true;
}

QDateTime HDF5Mesh2DSource::simTimeAt(int timeIdx) const
{
    if (!reader_)
        return {};
    // The /time dataset stores the SWMM **absolute** DateTime (days since
    // 1899-12-30), NOT days-since-start: the engine writes
    // SimulationSnapshot::sim_time (= ctx.current_date) verbatim
    // (Default2DOutputPlugin.cpp), and only the HDF5 units *attribute* is
    // mislabeled "days since simulation start". Treating it as relative and
    // adding sim_start_ double-counted the epoch and shifted every 2D frame
    // ~126 years into the future (2152 vs 2026), so the animation controller's
    // causal compare (ti <= cursor) was always false and 2D playback froze on
    // frame 0. Convert as an absolute SWMM DateTime via the canonical
    // engine-native converter so the 2D axis shares the 1D results clock's
    // basis (SWMMResultsLayer uses the same openswmmvis::core converter).
    // Reading all T timestamps for each of T plot samples was O(T²).
    // Refill only when the file grows (or open() invalidates the cache).
    const int count = reader_->timeCount();
    if (timeIdx < 0 || timeIdx >= count)
        return {};
    if (static_cast<int>(cached_times_.size()) != count) {
        if (!reader_->readTimes(cached_times_)) {
            cached_times_.clear();
            return {};
        }
    }
    if (timeIdx >= static_cast<int>(cached_times_.size()))
        return {};
    // A recorded report date: drop SWMM's +1 ms like the 1D results clock.
    return openswmmvis::core::swmmReportDateTimeToQDateTime(cached_times_[timeIdx]);
}

// ===========================================================================
// SWMM2DResultsLayer
// ===========================================================================

SWMM2DResultsLayer::SWMM2DResultsLayer(const QString &name, OpenSWMMVisWorkspace *parent)
    : OpenSWMMVisLayer(name, parent)
{
    setLayerType(OpenSWMMVisLayer::SWMM2DResultsLayer);

    // Slice BI Phase 8.13.6.6 — renderer plumbing.  Default to a
    // GraduatedRenderer because this layer's primary visual axis is a
    // continuous depth attribute.  Paint loop still uses dry_depth_ /
    // max_depth_ directly; refactor deferred to 8.13.6.4.
    m_renderer = std::make_unique<OpenSWMM::Render::GraduatedRenderer>();

    // Slice S5.6 — populate the 2D default sublayer mix per plan §3.
    // QObject parent-child ownership keeps each sublayer alive for the
    // layer's lifetime. Stable IDs namespaced under "results2d." so the
    // 1D layer's "results." IDs never collide. The existing CF.MVP
    // SceneTri pipeline keeps painting; sublayers are dormant.
    m_meshFillSublayer =
        new OpenSWMM::Render::MeshFillSublayer(QStringLiteral("results2d.mesh"), this);
    m_meshEdgeSublayer =
        new OpenSWMM::Render::MeshEdgeSublayer(QStringLiteral("results2d.meshEdges"), this);
    m_meshNodeSublayer =
        new OpenSWMM::Render::MeshNodeSublayer(QStringLiteral("results2d.meshVertices"), this);
    m_contourBandSublayer =
        new OpenSWMM::Render::ContourBandSublayer(QStringLiteral("results2d.bands"), this);
    m_isolineSublayer =
        new OpenSWMM::Render::IsolineSublayer(QStringLiteral("results2d.isolines"), this);
    m_velocityVectorSublayer =
        new OpenSWMM::Render::VelocityVectorSublayer(QStringLiteral("results2d.velocity"), this);
    // Direct mesh-fill depth visualizations (alternatives to the
    // marching-squares contour bands): flat per-cell color, and per-vertex
    // Gouraud (smooth seam-free gradient). Continuous color mapping by default.
    m_cellDepthFillSublayer = new OpenSWMM::Render::CellDepthFillSublayer(
        QStringLiteral("results2d.cellDepthFill"), this);
    m_smoothDepthFillSublayer = new OpenSWMM::Render::SmoothDepthFillSublayer(
        QStringLiteral("results2d.smoothDepthFill"), this);
    // 3D globe viewer P5.7: the water surface the 3D view draws over the wet cells (static; the
    // 2D renderers draw nothing for it). Its edits repaint, so a shown 3D view hears them.
    m_waterSurfaceSublayer =
        new OpenSWMM::Render::WaterSurfaceSublayer(QStringLiteral("results2d.waterSurface"), this);
    connect(m_waterSurfaceSublayer, &OpenSWMM::Render::ISublayer::invalidated, this,
            &SWMM2DResultsLayer::repaintRequested);
    // The aquifer's water table at its elevations in the 3D view (3D only, like the water).
    m_groundwaterTableSublayer = new OpenSWMM::Render::GroundwaterTableSublayer(
        QStringLiteral("results2d.groundwaterTable"), this);
    connect(m_groundwaterTableSublayer, &OpenSWMM::Render::ISublayer::invalidated, this,
            &SWMM2DResultsLayer::repaintRequested);

    // 2026-07-31 — default the depth fill to CONTOUR BANDS rather than the
    // per-vertex Gouraud smooth fill (user decision; reverses 2026-07-24,
    // whose band seam/transparency artifacts were since fixed by the
    // gray-wash fix). Discrete depth classes read better over a basemap,
    // and both fills now default to 60 % opacity so inundated areas show
    // the basemap underneath. Users can still switch from the layer tree.
    if (m_smoothDepthFillSublayer)
        m_smoothDepthFillSublayer->setVisible(false);
    if (m_contourBandSublayer)
        m_contourBandSublayer->setVisible(true);

    // 2026-09-01 — the depth contour bands default to the "Water Depth" ramp
    // (translucent near-white blue → opaque deep navy). Overridden HERE, not
    // in the ContourBandStyle constructor, because that style bag is shared
    // with the mesh layer's ELEVATION bands, which must keep viridis. A
    // project-saved style loads after construction and still wins.
    if (m_contourBandSublayer)
        if (auto *bs = m_contourBandSublayer->bandStyle())
            bs->setColorRampName(QStringLiteral("Water Depth"));

    // Phase 9 (2026-05-25) — sublayer.invalidated() routes to the existing
    // graphics-item update path. This is what makes the layer-tree
    // checkbox + sublayer style edits actually show/hide / re-render the
    // 2D overlays live. Heatmap / bands / isolines all share the same
    // graphics_item_; velocity has its own arrows_item_ so route those
    // separately. Lambda captures `this` so we always observe the
    // current item pointers (they're recreated on every populateScene).
    // NOTE: the item's geometryChanged()/update() alone does NOT refresh
    // MapCanvas's cached scene buffer — the canvas only re-renders on
    // repaintRequested/invalidate (same trap documented in highlightCells).
    // Without the emit, toggling a sublayer or editing its style shows
    // nothing until some other event repaints the canvas (pan/zoom/tick).
    auto wireMeshRepaint = [this](OpenSWMM::Render::ISublayer *s) {
        if (!s)
            return;
        QObject::connect(s, &OpenSWMM::Render::ISublayer::invalidated, this, [this]() {
            if (graphics_item_)
                graphics_item_->geometryChanged();
            emit repaintRequested();
        });
    };
    auto wireArrowRepaint = [this](OpenSWMM::Render::ISublayer *s) {
        if (!s)
            return;
        QObject::connect(s, &OpenSWMM::Render::ISublayer::invalidated, this, [this]() {
            if (arrows_item_)
                arrows_item_->geometryChanged();
            emit repaintRequested();
        });
    };
    wireMeshRepaint(m_meshFillSublayer);
    wireMeshRepaint(m_meshEdgeSublayer);
    wireMeshRepaint(m_meshNodeSublayer);
    wireMeshRepaint(m_contourBandSublayer);
    wireMeshRepaint(m_cellDepthFillSublayer);
    wireMeshRepaint(m_smoothDepthFillSublayer);
    wireMeshRepaint(m_isolineSublayer);
    // The depth row's style is the depth passes' style. A pass style edited outside the row
    // (legacy setters, a legend color edit) is taken back into the row, so there is one model.
    for (OpenSWMM::Render::SublayerStyle *passStyle :
         {static_cast<OpenSWMM::Render::SublayerStyle *>(m_cellDepthFillSublayer->fillStyle()),
          static_cast<OpenSWMM::Render::SublayerStyle *>(m_smoothDepthFillSublayer->fillStyle()),
          static_cast<OpenSWMM::Render::SublayerStyle *>(m_contourBandSublayer->bandStyle()),
          static_cast<OpenSWMM::Render::SublayerStyle *>(m_isolineSublayer->isolineStyle())})
        if (passStyle)
            connect(passStyle, &OpenSWMM::Render::SublayerStyle::styleChanged, this, [this] {
                if (!m_syncingDepthStyle && !m_engineMigrationPending)
                    adoptPassStyles_(depthResultSublayer());
            });
    wireArrowRepaint(m_velocityVectorSublayer);
    m_flowStreakSublayer = new OpenSWMM::Render::FlowStreakSublayer(this);
    m_particleController = new OpenSWMM::Render::FlowParticleLayerController(this);
    // Streaks are styled on the velocity row; settings changed on the pass (the layer tree's
    // Animate action, older code paths) come back into the row.
    connect(m_flowStreakSublayer->streakStyle(), &OpenSWMM::Render::SublayerStyle::styleChanged,
            this, [this] {
                if (!m_syncingStreakStyle && !m_engineMigrationPending)
                    adoptStreakPassStyle_(velocityResultSublayer());
            });
    connect(m_flowStreakSublayer, &OpenSWMM::Render::ISublayer::invalidated, this, [this] {
        // Keep the ordinary UI/CPU repaint signal, but let the separate
        // particle presentation preserve hydraulic geometry and scene caches.
        const QScopedValueRollback<bool> flowOnly(m_flowOnlyRepaint, true);
        if (!m_qsgOwnsRendering && graphics_item_)
            graphics_item_->geometryChanged();
        emit repaintRequested();
    });
    // The default fields get rows of their own. A new source (saved file, live
    // run, live -> saved switch) and live catalog growth all announce
    // themselves through timeRangeChanged.
    connect(this, &SWMM2DResultsLayer::timeRangeChanged, this, [this] { syncResultSublayers_(); });
    surface_pool_.setMaxThreadCount(1);
}

SWMM2DResultsLayer::~SWMM2DResultsLayer()
{
    dropSceneBuild_();    // 3D 10M open: a scene still building closes its file first
    cancelSurfaceJobs_(); // the worker reads this layer's geometry
    OGRCoordinateTransformation::DestroyCT(m_transform);
    m_transform = nullptr;
}

QList<OpenSWMM::Render::ISublayer *> SWMM2DResultsLayer::sublayers() const
{
    // Paint order = list order (bottom-up):
    //   mesh fill (static)      → terrain hillshade base
    //   contour bands (dynamic) → marching-squares filled bands (depth fill)
    //   mesh edges (static)     → wireframe over results
    //   isolines (dynamic)      → contour lines + labels
    //   mesh vertices (static)  → coupled-vertex markers
    //   velocity vectors (top)  → magnitude-scaled glyphs (also show direction)
    // 2026-06-21 — the depth color ramp and direction-only flow arrows were
    // removed: contour bands now serve as the depth fill, and velocity
    // vectors already convey flow direction.
    // Slice GUI-2026-05-30 §2 — order is user-customizable and cached in
    // m_sublayerOrder; seeded once from the defaults above.
    if (m_sublayerOrder.isEmpty()) {
        OpenSWMM::Render::ISublayer *defaults[] = {
            m_meshFillSublayer,
            m_cellDepthFillSublayer,   // flat per-cell depth fill (base)
            m_smoothDepthFillSublayer, // Gouraud smooth depth fill (base)
            m_waterSurfaceSublayer,    // 3D only (P5.7): nothing in 2D
            m_groundwaterTableSublayer, // 3D only: the aquifer's water table
            m_contourBandSublayer,     m_meshEdgeSublayer,       m_isolineSublayer,
            m_meshNodeSublayer,        m_velocityVectorSublayer, m_flowStreakSublayer,
        };
        for (auto *s : defaults)
            if (s)
                m_sublayerOrder.append(s);
    }
    return m_sublayerOrder;
}

bool SWMM2DResultsLayer::moveSublayer(int from, int to)
{
    (void)sublayers(); // force lazy seed
    if (from < 0 || from >= m_sublayerOrder.size() || to < 0 || to >= m_sublayerOrder.size() ||
        from == to)
        return false;
    const auto *depth = depthResultSublayer();
    const auto *velocity = velocityResultSublayer();
    m_sublayerOrder.move(from, to);
    // Without the catalog row, the first depth (velocity) row in paint order drives the passes:
    // they follow a reorder that changes it (not while a snapshot loads: it restores them).
    if (!m_engineMigrationPending &&
        (depth != depthResultSublayer() || velocity != velocityResultSublayer()))
        syncEngineVisibility_();
    emit resultSublayersChanged();
    emit repaintRequested();
    return true;
}

void SWMM2DResultsLayer::dispatchAnimationTick(int period)
{
    Q_UNUSED(period);
    for (auto *s : sublayers())
        if (s && s->isDynamic() &&
            (s->isVisible() || (!qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(s) &&
                                !qobject_cast<OpenSWMM::Render::ResultVectorSublayer *>(s))))
            s->invalidate();
}

// ---------------------------------------------------------------------------
// Renderer (Slice BI Phase 8.13.6.6)
// ---------------------------------------------------------------------------

bool SWMM2DResultsLayer::legendNumberFormat(OpenSWMM::Render::NumberLabelFormat *out) const
{
    // The sublayers draw this layer's legend; the layer-level renderer comes last.
    if (OpenSWMMVisLayer::legendNumberFormat(out))
        return true;
    const auto *r = renderer();
    return r && r->legendNumberFormat(out);
}

bool SWMM2DResultsLayer::setLegendNumberFormat(const OpenSWMM::Render::NumberLabelFormat &f)
{
    return setLegendNumberFormatOn({renderer()}, f);
}

OpenSWMM::Render::IFeatureRenderer *SWMM2DResultsLayer::renderer() const
{
    return m_renderer.get();
}

void SWMM2DResultsLayer::setRenderer(std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> r)
{
    if (!r)
        return;
    if (r.get() == m_renderer.get())
        return;
    m_renderer = std::move(r);
    emit rendererChanged();
}

bool SWMM2DResultsLayer::hasEdgeFluxData() const
{
    // Frame-independent capability probe, cached as a tri-state. Unlike
    // have_velocity_ (recomputed per tick from the shown frame's reconstructed
    // velocity, hence false on dry frames), this answers "does the run carry a
    // per-edge flux feed at all" — the correct gate for whole-series plotting.
    if (edge_flux_probe_ != 0)
        return edge_flux_probe_ > 0;
    if (!source_)
        return false;
    const int nTri = source_->triangleCount();
    if (nTri <= 0 || source_->timeCount() <= 0)
        return false; // not yet knowable (e.g. live source with no frames); don't cache
    // 3D 10M open (2026-12-23): a source that knows from its file's layout answers without the
    // frame read (a whole frame's edge fluxes at 10M cells: about a second).
    if (const std::optional<bool> present = source_->edgeFluxPresent()) {
        edge_flux_probe_ = *present ? 1 : -1;
        return *present;
    }
    std::vector<float> probe;
    const bool ok = source_->readEdgeFluxAt(0, probe) &&
                    probe.size() == static_cast<std::size_t>(mesh::edgeSlotCount(nTri));
    edge_flux_probe_ = ok ? 1 : -1;
    return ok;
}

void SWMM2DResultsLayer::setStaleReason(const QString &reason)
{
    if (reason == stale_reason_)
        return;
    stale_reason_ = reason;
    emit staleReasonChanged();
}

void SWMM2DResultsLayer::setSource(std::unique_ptr<IMesh2DSource> source)
{
    const QPointer<SWMM2DResultsLayer> owner(this);
    dropSceneBuild_(); // 3D 10M open: a scene still building for the previous source
    const auto generation = ++source_revision_;
    source_adopting_ = true;
    m_scalarGeometryCache.clear();
    source_ = std::move(source);
    current_time_idx_ = -1;
    requested_time_idx_ = -1;
    envelope_wanted_ = false;
    last_range_hi_ = -1;
    live_range_dirty_ = live_frame_dirty_ = false;
    cellMaxSource_ = nullptr; // envelope cache belongs to the old source
    current_depths_.clear();
    current_flux_.clear();
    have_velocity_ = false;
    edge_flux_probe_ = 0; // re-probe edge-flux availability for the new source
    m_velocityFloorSI = 0;
    m_edgeFluxAvailable = false;
    if (async_open_ && source_ && !source_->isLive() && !source_->sourcePath().isEmpty()) {
        // 3D 10M open (2026-12-22): the scene is built on a worker and adopted later
        // (adoptSceneBuild_); the layer is empty and loading until then. The velocity envelope
        // needs only the file's cell count, and the open's log line reads what it seeds.
        scene_build_pending_ = true;
        // Before the launch: the worker's read would hold hdf5Mutex() while this one waits.
        scene_build_envelope_ = seedVelocityFromEnvelope_(size_t(source_->triangleCount()));
        rebuildSceneGeometry_();
        return;
    }
    rebuildSceneGeometry_();
    if (!owner || generation != source_revision_)
        return;
    // 3D 10M open (2026-12-23): the open's peak scan, here for an open without a worker.
    if (tune_to_peak_ && !cells_.empty())
        open_tune_ = scanPeak_(source_->timeCount(), [this](int t, std::vector<float> &depths) {
            return source_->readDepthsAt(t, depths);
        });
    finishSource_(generation, false, false);
}

bool SWMM2DResultsLayer::seedVelocityFromEnvelope_(size_t cellCount)
{
    // Prefer the run's velocity envelope. A whole-series scan is retained
    // only for small legacy outputs; large files grow the arrow range lazily.
    std::vector<float> velocityEnvelope;
    const bool haveEnvelope =
        source_ && source_->readFaceEnvelope("Mesh2_face_max_velocity", velocityEnvelope) &&
        velocityEnvelope.size() == cellCount;
    if (haveEnvelope) {
        double peak = 0;
        for (float v : velocityEnvelope)
            if (std::isfinite(v))
                peak = std::max(peak, double(v));
        m_velocityFloorSI =
            OpenSWMM::Render::flowParticleStagnationFloor(std::move(velocityEnvelope));
        if (peak > 0 && !max_velocity_user_set_)
            max_velocity_ = peak;
    }
    return haveEnvelope;
}

// setSource's tail once the scene is built (in setSource, or at a worker build's adoption).
void SWMM2DResultsLayer::finishSource_(quint64 generation, bool envelopeRead, bool haveEnvelope)
{
    const QPointer<SWMM2DResultsLayer> owner(this);
    const int n = source_ ? source_->timeCount() : 0;
    emit timeRangeChanged(0, std::max(0, n - 1));
    if (!owner || generation != source_revision_)
        return;

    if (!envelopeRead)
        haveEnvelope = seedVelocityFromEnvelope_(cells_.size());
    // Auto-seed max_velocity_ from stored velocities or a bounded RT0 scan so the color
    // ramp + arrow-length log scaling are anchored to the run's peak speed.
    // The layer's per-frame applyCurrentFlux_() only auto-GROWS max_velocity_;
    // without this seed it starts at the default (1 m/s) and shallow-flow
    // demos (snoopy peak ≈ 0.14 mm/s) end up with sub-pixel arrows.
    // Cheap: 480 frames × 128 cells × nv edges + 2×2 inverse per cell.
    if (source_ && (source_->hasStoredVelocity() || have_edge_geom_) && !cells_.empty() &&
        n > 0 && !max_velocity_user_set_ &&
        !haveEnvelope && quint64(n) * cells_.size() <= 500000) {
        constexpr float kQMax = 10.0f;
        const int nCell = static_cast<int>(cells_.size());
        float scanned_max = 0.0f;
        std::vector<float> fluxBuf, vxBuf, vyBuf, depthBuf;
        for (int t = 0; t < n; ++t) {
            if (source_->hasStoredVelocity() &&
                source_->readFaceFieldAt("Mesh2_face_vx", t, vxBuf) &&
                source_->readFaceFieldAt("Mesh2_face_vy", t, vyBuf) &&
                source_->readDepthsAt(t, depthBuf) && vxBuf.size() == cells_.size() &&
                vyBuf.size() == cells_.size() && depthBuf.size() == cells_.size()) {
                for (int i = 0; i < nCell; ++i)
                    if (std::isfinite(depthBuf[i]) && depthBuf[i] > 0 &&
                        depthBuf[i] >= dry_depth_ && std::isfinite(vxBuf[i]) &&
                        std::isfinite(vyBuf[i]))
                        scanned_max = std::max(scanned_max, std::hypot(vxBuf[i], vyBuf[i]));
                continue;
            }
            if (!have_edge_geom_)
                continue;
            if (!source_->readEdgeFluxAt(t, fluxBuf))
                continue;
            if (static_cast<int>(fluxBuf.size()) != mesh::edgeSlotCount(nCell))
                continue;
            for (int i = 0; i < nCell; ++i) {
                double a00 = 0, a01 = 0, a11 = 0, b0 = 0, b1 = 0;
                const int nv = cellVertexCount(cells_[size_t(i)]);
                for (int e = 0; e < nv; ++e) {
                    const int idx = mesh::edgeSlot(i, e);
                    const double len = edge_length_[idx];
                    if (len <= 1e-12)
                        continue;
                    double q = fluxBuf[idx] / len;
                    if (q > kQMax)
                        q = kQMax;
                    if (q < -kQMax)
                        q = -kQMax;
                    const double nx = edge_nx_[idx];
                    const double ny = edge_ny_[idx];
                    a00 += nx * nx;
                    a01 += nx * ny;
                    a11 += ny * ny;
                    b0 += nx * q;
                    b1 += ny * q;
                }
                const double det = a00 * a11 - a01 * a01;
                if (std::abs(det) < 1e-12)
                    continue;
                const double inv_det = 1.0 / det;
                const double vx = (a11 * b0 - a01 * b1) * inv_det;
                const double vy = (-a01 * b0 + a00 * b1) * inv_det;
                const float vmag = static_cast<float>(std::sqrt(vx * vx + vy * vy));
                if (vmag > scanned_max)
                    scanned_max = vmag;
            }
        }
        if (scanned_max > 0.0f) {
            max_velocity_ = scanned_max;
            have_velocity_ = true;
        }
    }

    // 3D 10M open (2026-12-23): the open's tune (setTuneToPeakOnOpen) sets the ramp's top and the
    // frame shown, unless a maximum depth or a frame was set while the scene was built.
    const std::optional<PeakTune> tune = std::exchange(open_tune_, std::nullopt);
    tune_to_peak_ = false; // this open only: a later live run or reload is not tuned
    if (tune && tune->peakDepth > 0.0f) {
        if (!max_depth_user_set_)
            setMaxDepth(tune->rampMax);
        if (scene_build_frame_ < 0)
            scene_build_frame_ = tune->peakFrame;
    }

    // A cell's temporal peak mean depth bounds its VFR stage. The maximum
    // stage above that cell's lowest corner also bounds any wet-fan average.
    // Seed this bound before playback: scanning mean depths alone lets the
    // color range grow when a shallow, partially wet slope is first visited.
    if (source_ && n > 0 && !cells_.empty() && !max_depth_user_set_) {
        const auto peaks = maxDepthPerCell();
        double peak = 0.01;
        for (int c = 0; c < peaks.size(); ++c) {
            const auto surface = surfaceForDepth(c, peaks[c]);
            if (surface.state == CellWaterGeometry::State::Wet)
                peak = std::max(peak, double(float(surface.level)));
        }
        max_depth_ = peak;
    }

    // Show a frame immediately if any are available. A live source shows its
    // first frame (playback stays user-driven); a completed source shows the
    // latest.
    // A frame asked for while the scene was built (3D 10M open) is shown instead.
    const int asked = std::exchange(scene_build_frame_, -1);
    if (n > 0)
        setCurrentTimeIndex(asked >= 0 ? asked : source_->isLive() ? 0 : (n - 1));
    else {
        if (graphics_item_)
            graphics_item_->geometryChanged();
        if (arrows_item_)
            arrows_item_->geometryChanged();
    }
    if (!owner || generation != source_revision_)
        return;
    if (tune) {
        emit tunedToPeak(tune->frames, tune->peakFrame, double(tune->peakDepth));
        if (!owner || generation != source_revision_)
            return;
    }
    source_adopting_ = false;
    emit sourceChanged();
}

namespace
{
// Per-corner temporal maximum. A missing corner never lowers a finite one.
/**
 * @brief Folds finite maxima over common cell prefix only; no resize,NaN never lowers finite
 *   values.
 * @param[in] field Per-cell4corner candidate signed depths meters.
 * @param[in] maximum Mutable existing corner maxima, initialized NaN if unseen.
 */
void foldSurfaceMaximum(const std::vector<CellWaterGeometry::CornerDepths> &field,
                        std::vector<CellWaterGeometry::CornerDepths> &maximum)
{
    for (size_t c = 0; c < field.size() && c < maximum.size(); ++c)
        for (int k = 0; k < 4; ++k)
            if (std::isfinite(field[c][k]) &&
                (!std::isfinite(maximum[c][k]) || field[c][k] > maximum[c][k]))
                maximum[c][k] = field[c][k];
}
/**
 * @param[in] job Stable job whose vector capacities/shared regional geometry are safe to inspect.
 * @return Conservative capacity-byte charge for hydraulic/fitted/reference buffers and
 *   regional/check geometry, charged per shared owner. Excludes object/container overhead; GUI must
 *   not inspect active worker-owned vectors.
 */
template <class Job> size_t surfaceJobBytes(const Job &job)
{
    size_t bytes =
        job.surfaces.capacity() * sizeof(CellWaterGeometry::Surface) +
        (job.depths.capacity() + job.flux.capacity() + job.velocityX.capacity() +
         job.velocityY.capacity()) * sizeof(float) +
        (job.flow.capacity() + job.smooth.capacity()) * sizeof(CellWaterGeometry::CornerDepths) +
        job.sceneCorners.capacity() * sizeof(std::array<float, 3>);
    if (job.values) // S3: the fast surface's values ride with the frame
        bytes += (job.values->cellDepth.capacity() + job.values->vertexDepth.capacity()) *
                     sizeof(float) +
                 job.values->shown.capacity();
    // Charge shared region geometry per owner conservatively; the budget must
    // also hold when a pan leaves older coverage alive in the frame cache.
    if (job.region)
        bytes +=
            (job.region->cells.size() + job.region->vertices.size()) * sizeof(int) +
            job.region->splits.size() * sizeof(VertexDepthReconstruct::CellSplit) +
            job.region->topology.edges.size() * sizeof(CellWaterGeometry::SmoothTopology::Edge);
    bytes += job.reference.capacity() * sizeof(CellWaterGeometry::CornerDepths);
    if (job.region && job.region->checkRegion) {
        const auto &check = *job.region->checkRegion;
        bytes += check.cells.size() * sizeof(int) +
                 check.splits.size() * sizeof(VertexDepthReconstruct::CellSplit) +
                 check.topology.edges.size() * sizeof(CellWaterGeometry::SmoothTopology::Edge);
    }
    return bytes;
}
/**
 * @brief Run fn(begin, end) over [0, n) in fixed 65,536-element blocks.
 * @param[in] n Element count.
 * @param[in] parallel Spread the blocks over the global thread pool; false runs them in order on
 *   the calling thread (live runs keep the engine's cores, per the 2026-10-02 rule).
 * @param[in] fn Writes only to elements of its own block and reads shared data that is not
 *   modified meanwhile, so the result does not depend on scheduling or thread count.
 */
template <class Fn> void forBlocks(size_t n, bool parallel, Fn &&fn)
{
    constexpr size_t block = 65536;
    if (!parallel || n <= block) {
        fn(size_t(0), n);
        return;
    }
    std::vector<std::pair<size_t, size_t>> ranges;
    for (size_t first = 0; first < n; first += block)
        ranges.emplace_back(first, std::min(n, first + block));
    QtConcurrent::blockingMap(ranges,
                              [&fn](std::pair<size_t, size_t> &r) { fn(r.first, r.second); });
}
} // namespace

SWMM2DResultsLayer::SurfaceKey SWMM2DResultsLayer::surfaceKey_(int frame) const
{
    SurfaceKey key;
    key.sourceRev = source_revision_;
    key.geomRev = m_geomRevision;
    key.policyRev = policy_revision_;
    key.regionRev = surface_region_ ? surface_region_revision_ : 0;
    key.generation = source_ ? source_->historyGeneration() : 0;
    key.frame = frame;
    key.tickRev = source_ ? source_->frameContentRevision(frame) : 0;
    key.fast = fastSurface_();
    return key;
}

bool SWMM2DResultsLayer::fastSurface_() const
{
    return cells_.size() > fast_surface_cells_ && !surface_region_;
}

void SWMM2DResultsLayer::setFastSurfaceCellsForTests(size_t cells)
{
    fast_surface_cells_ = cells; // the next request's key decides; cached frames keep theirs
}

void SWMM2DResultsLayer::readSurfaceInputs_(int t, std::vector<float> &depths,
                                            std::vector<float> &flux)
{
    if (!source_->readDepthsAt(t, depths) || depths.size() != cells_.size())
        depths.assign(cells_.size(), std::numeric_limits<float>::quiet_NaN());
    // Unknown cells remain distinct from dry terrain. The shared surface
    // validity mask excludes them before smoothing, clipping and velocity
    // reconstruction; never let a failed read reuse the preceding frame.
    {
        int bad = 0;
        for (float &d : depths)
            if (!std::isfinite(d) || d < 0.0f) {
                d = std::numeric_limits<float>::quiet_NaN();
                ++bad;
            }
        static const bool kRenderDebug = qEnvironmentVariableIsSet("OPENSWMM_2D_RENDER_DEBUG");
        if (kRenderDebug && bad > 0)
            qWarning("[2D-render] frame %d: masked %d invalid cell "
                     "depth(s) from the source",
                     t, bad);
    }
    // Edge flux is optional — sources without it return false and leave
    // the flux empty. applyCurrentFlux_ checks the size and bails.
    const std::size_t nEdgeValues =
        std::size_t(mesh::edgeSlotCount(static_cast<int>(cells_.size())));
    if (!have_edge_geom_ || edge_length_.size() != nEdgeValues || edge_nx_.size() != nEdgeValues ||
        edge_ny_.size() != nEdgeValues) {
        have_edge_geom_ = source_->readEdgeGeometry(edge_length_, edge_nx_, edge_ny_);
        if (!have_edge_geom_ || edge_length_.size() != nEdgeValues ||
            edge_nx_.size() != nEdgeValues || edge_ny_.size() != nEdgeValues) {
            edge_length_.clear();
            edge_nx_.clear();
            edge_ny_.clear();
            have_edge_geom_ = false;
        }
    }

    if (source_->readEdgeFluxAt(t, flux)) {
        edge_flux_probe_ = 1;
    } else {
        flux.clear();
    }
}

bool SWMM2DResultsLayer::loadFrame_(int t)
{
    if (!source_)
        return false;
    const int n = source_->timeCount();
    if (n == 0)
        return false;
    t = std::clamp(t, 0, n - 1);
    if (scene_build_pending_) { // 3D 10M open: shown once the scene is adopted (finishSource_)
        scene_build_frame_ = t;
        return false;
    }
    // A rewind (including Stop) supersedes every forward frame already being
    // fitted. Cache those completions, but never move the cursor forward again.
    if (t < current_time_idx_ || t < requested_time_idx_)
        published_seq_ = request_seq_;
    requested_time_idx_ = t;
    const quint64 seq = ++request_seq_;

    if ((async_surface_ || surface_region_) && !cells_.empty() &&
        cellSplit_.size() == cells_.size()) {
        const SurfaceKey key = surfaceKey_(t);
        requested_key_ = key;
        if (key == published_key_) { // exactly this frame is on display
            pending_surface_.reset();
            published_seq_ = seq;
            emit repaintRequested(); // other sublayers may have new data
            return true;
        }
        std::shared_ptr<SurfaceJob> ready = cachedSurface_(key);
        if (!ready) {
            // Each request keeps its own identity: a capture may consume a
            // completion before its queued callback is delivered. Only the
            // underlying uncached buffers are reused, never the job object.
            auto job = std::make_shared<SurfaceJob>();
            job->key = key;
            job->region = surface_region_;
            job->seq = seq;
            job->epoch = surface_epoch_;
            job->live = loading_live_;
            job->policy = waterVisibilityPolicy();
            if (key.fast) {
                // The fast surface needs depth only, plus what visible velocity
                // displays read: arrows the stored velocity, and without it
                // arrows or streaks the edge flux.
                job->readVelocity =
                    m_velocityVectorSublayer && m_velocityVectorSublayer->isVisible();
                job->readFlux = !source_->hasStoredVelocity() &&
                                (job->readVelocity || flowStreaksEnabled());
            }
            readSurfaceJob_(*job);
            // Nothing is displayed yet for this source and geometry: fit the
            // first frame here so the map never starts empty. Every later
            // frame is fitted by the worker, and so is the first one after a
            // worker open (the map was empty while its scene was built).
            if (published_key_.frame >= 0 || first_frame_on_worker_) {
                pending_surface_ = std::move(job);
                scheduleFit_();
                return true;
            }
            ++surface_fit_count_;
            fitSurface_(*job, &surface_workspace_);
            job->workspaceBytes = surface_workspace_.bytes();
            surface_workspace_bytes_ = job->workspaceBytes;
            if (job->region) {
                regional_error_ = job->regionalError;
                if (!job->acceptable) {
                    ++regional_fallbacks_;
                    surface_region_.reset();
                    ++surface_region_revision_;
                    return loadFrame_(t);
                }
            }
            cacheSurface_(job);
            ready = std::move(job);
        }
        pending_surface_.reset();
        publishSurface_(*ready, seq);
        retainSurfaceBuffers_(ready);
        scheduleFit_();
        return true;
    }

    published_region_.reset();
    analysis_surface_.reset();
    current_time_idx_ = t;
    readSurfaceInputs_(t, current_depths_, current_flux_);
    m_edgeFluxAvailable = !current_flux_.empty();

    // Auto-track running max depth (unless the user explicitly pinned it).
    // The finite guard is belt-and-braces after the sanitize above: one Inf
    // peak would otherwise collapse the color ramp for the rest of the run
    // (max_depth_ never shrinks).
    if (!max_depth_user_set_ && !current_depths_.empty()) {
        const float peak = *std::max_element(current_depths_.begin(), current_depths_.end());
        if (std::isfinite(peak) && peak > max_depth_)
            max_depth_ = peak;
    }

    applyCurrentDepths_();
    applyCurrentFlux_();
    if (graphics_item_)
        graphics_item_->geometryChanged();
    if (arrows_item_)
        arrows_item_->geometryChanged();
    published_key_ = surfaceKey_(t);
    published_seq_ = seq;
    emit currentTimeChanged(t);
    emit currentDateTimeChanged(source_->simTimeAt(t));
    // VS.8 — route the tick through the canvas's standard repaint channel
    // so the QSG path invalidates its cached framebuffer (the QGraphicsItem
    // updates above only reach the CPU scene buffer).
    emit repaintRequested();
    return true;
}

// Install a fitted frame: every per-frame member changes here, together, so
// queries, profiles and both renderers always see one coherent frame.
void SWMM2DResultsLayer::publishSurface_(SurfaceJob &job, quint64 seq)
{
    QElapsedTimer publishClock;
    publishClock.start();
    const int t = job.key.frame;
    current_time_idx_ = t;
    ++frame_revision_;
    analysis_surface_.reset();
    if (!job.flux.empty())
        edge_flux_probe_ = 1;
    m_edgeFluxAvailable = !job.flux.empty();
    if (job.region)
        publishRegionalSurface_(job);
    else {
        published_region_.reset();
        // Oversized jobs cannot enter the byte-bounded frame cache. Transfer
        // their buffers to the display rather than retaining a second full
        // frame. Requested newest-envelope jobs remain immutable owners.
        const bool transfer =
            surfaceJobBytes(job) > max_surface_cache_bytes_ && envelope_newest_.get() != &job;
        auto install = [transfer](auto &target, auto &input) {
            if (transfer)
                target.swap(input);
            else
                target = input;
        };
        job.buffersTransferred = transfer;
        install(current_depths_, job.depths);
        install(current_flux_, job.flux);
        if (!max_depth_user_set_ && !current_depths_.empty()) {
            const float peak = job.depthPeak; // the worker's max_element of these depths
            if (std::isfinite(peak) && peak > max_depth_)
                max_depth_ = peak;
        }
        install(cellSurfaces_, job.surfaces);
        cellFlowMaxDepths_.resize(job.flow.size());
        cellFlowFlags_.resize(job.flow.size());
        for (size_t c = 0; c < job.flow.size(); ++c) {
            const auto summary =
                CellWaterGeometry::summarizeDepths(job.flow[c], cellSplit_[c].vertexCount());
            cellFlowMaxDepths_[c] = summary.deepest;
            cellFlowFlags_[c] = summary.flags;
        }
        std::vector<CellWaterGeometry::CornerDepths>().swap(cellFlowDepths_);
        install(surfaceDepths_, job.smooth);
        if (job.sceneCorners.size() == size_t(m_sceneTris.size())) {
            if (job.key.fast) {
                // The triangle records are left behind (see sceneTriangleDepthsDeferred()).
                install(fast_scene_corners_, job.sceneCorners);
                fast_values_ = job.values; // S3: shared with the job (and the frame cache)
                scene_tri_depths_deferred_ = true;
                if (!max_depth_user_set_)
                    max_depth_ = std::max(max_depth_, job.sceneCornerPeak);
            } else
                installSceneCorners_(job.sceneCorners, job.sceneCornerPeak, !job.live);
        } else {
            fast_values_.reset();
            fillSceneCorners_();
        }
        applyCurrentFlux_(&job.velocityX, &job.velocityY);
    }
    if (graphics_item_)
        graphics_item_->geometryChanged();
    if (arrows_item_)
        arrows_item_->geometryChanged();
    published_key_ = job.key;
    published_seq_ = std::max(published_seq_, seq);
    last_surface_timing_ = {job.readMs, job.fitMs, publishClock.nsecsElapsed() / 1e6};
    if (OpenSWMM::Render::Qsg2DRenderStats::loggingEnabled())
        qInfo().nospace() << "[render-perf] surface frame=" << t << " cells=" << cells_.size()
                          << " region=" << (job.region ? int(job.region->cells.size()) : -1)
                          << " read_ms=" << job.readMs << " fit_ms=" << job.fitMs
                          << " publish_ms=" << last_surface_timing_.publishMs;
    if (policy_signal_pending_) {
        policy_signal_pending_ = false;
        emit waterDisplayPolicyChanged();
    }
    emit currentTimeChanged(t);
    emit currentDateTimeChanged(source_->simTimeAt(t));
    emit repaintRequested();
}

void SWMM2DResultsLayer::fitSurface_(SurfaceJob &job,
                                     CellWaterGeometry::NeighborhoodFit::Workspace *workspace) const
{
    QElapsedTimer clock;
    clock.start();
    job.readMs = 0;
    const auto stamp = qScopeGuard([&] { job.fitMs = clock.nsecsElapsed() / 1e6 - job.readMs; });
    if (!job.inputPath.isEmpty()) {
        // Reused input storage must not expose an older frame after a failed
        // file open or read. clear() retains its allocation for the next job.
        job.depths.clear();
        job.flux.clear();
        job.velocityX.clear();
        job.velocityY.clear();
        openswmmvis::io::Mesh2DH5Reader reader;
        bool ok = reader.open(job.inputPath);
        if (job.region)
            ok = ok && reader.readHydraulicCellsAt(job.key.frame, job.region->cells, job.depths,
                                                   job.flux);
        else if (ok) {
            ok = reader.readDepthsAt(job.key.frame, job.depths);
            if (!job.readFlux || !reader.readEdgeFluxAt(job.key.frame, job.flux))
                job.flux.clear();
        }
        if (ok && job.readVelocity && reader.hasFaceField("Mesh2_face_vx") &&
            reader.hasFaceField("Mesh2_face_vy")) {
            const bool velocityOk = job.region
                ? reader.readFaceFieldCellsAt("Mesh2_face_vx", job.key.frame, job.region->cells,
                                              job.velocityX) &&
                  reader.readFaceFieldCellsAt("Mesh2_face_vy", job.key.frame, job.region->cells,
                                              job.velocityY)
                : reader.readFaceFieldAt("Mesh2_face_vx", job.key.frame, job.velocityX) &&
                  reader.readFaceFieldAt("Mesh2_face_vy", job.key.frame, job.velocityY);
            if (!velocityOk) {
                job.velocityX.clear();
                job.velocityY.clear();
            }
        }
        const size_t count = job.region ? job.region->cells.size() : cells_.size();
        if (!ok || job.depths.size() != count)
            job.depths.assign(count, std::numeric_limits<float>::quiet_NaN());
        for (float &d : job.depths)
            if (!std::isfinite(d) || d < 0)
                d = std::numeric_limits<float>::quiet_NaN();
        job.readMs = clock.nsecsElapsed() / 1e6;
    }
    auto &surfaces = job.surfaces;
    if (!job.region) {
        if (job.key.fast)
            fastSurfaceFields_(job);
        else
            fitSurfaceFields_(job.depths, job.flux, job.policy, surfaces, job.flow, job.smooth,
                              workspace);
        sceneCornersFor_(job.smooth, job.sceneCorners, job.sceneCornerPeak, !job.live);
        // Found here rather than at publish: a scan of every depth on the GUI thread.
        job.depthPeak = job.depths.empty()
                            ? std::numeric_limits<float>::quiet_NaN()
                            : *std::max_element(job.depths.begin(), job.depths.end());
        return;
    }
    const auto &region = *job.region;
    surfaces.resize(region.cells.size());
    for (size_t i = 0; i < surfaces.size(); ++i)
        surfaces[i] = CellWaterGeometry::reconstruct(region.splits[i], job.depths[i], vz_);
    job.flow = CellWaterGeometry::flowingCornerDepths(
        region.splits, surfaces, vx_, vy_, vz_, region.topology, job.depths, job.flux, job.policy,
        nullptr, workspace, std::move(job.flow));
    CellWaterGeometry::smoothCornerDepths(region.splits, surfaces, vz_, region.topology, job.smooth,
                                          job.policy, job.flow);
    if (!region.checkRegion)
        return;
    SurfaceJob check;
    check.region = region.checkRegion;
    check.policy = job.policy;
    for (int c : check.region->cells) {
        const size_t i = size_t(std::lower_bound(region.cells.begin(), region.cells.end(), c) -
                                region.cells.begin());
        check.depths.push_back(job.depths[i]);
        if (!job.flux.empty())
            check.flux.insert(check.flux.end(), job.flux.begin() + 4 * i,
                              job.flux.begin() + 4 * i + 4);
    }
    fitSurface_(check, workspace);
    auto compare = [&](double a, double b) {
        if (std::isfinite(a) != std::isfinite(b)) {
            job.acceptable = false;
            return;
        }
        if (!std::isfinite(a))
            return;
        job.regionalError = std::max(job.regionalError, std::abs(a - b));
        if (std::abs(a - b) > .002 ||
            ((a > 0) != (b > 0) && std::max(std::abs(a), std::abs(b)) > 1e-6))
            job.acceptable = false;
    };
    for (size_t core = 0; core < region.coreCells.size(); ++core) {
        const int c = region.coreCells[core];
        const size_t a = size_t(std::lower_bound(region.cells.begin(), region.cells.end(), c) -
                                region.cells.begin());
        const size_t b =
            size_t(std::lower_bound(check.region->cells.begin(), check.region->cells.end(), c) -
                   check.region->cells.begin());
        for (int k = 0; k < region.splits[a].vertexCount(); ++k) {
            compare(job.smooth[a][k], check.smooth[b][k]);
            if (!job.reference.empty())
                compare(job.smooth[a][k], job.reference[core][k]);
        }
    }
}

void SWMM2DResultsLayer::scheduleFit_()
{
    if (surface_busy_ || !source_)
        return;
    std::shared_ptr<SurfaceJob> job = pending_surface_;
    if (!job)
        job = nextEnvelopeJob_();
    if (!job)
        return;
    // A live feed must not keep the worker fitting back to back: at most one
    // tick-driven fit per interval, so the running simulation keeps its cores.
    if (job->live && live_min_fit_interval_ms_ > 0 && live_fit_clock_.isValid()) {
        const qint64 wait = live_min_fit_interval_ms_ - live_fit_clock_.elapsed();
        if (wait > 0) {
            if (!live_fit_timer_armed_) {
                live_fit_timer_armed_ = true;
                QTimer::singleShot(int(wait), this, [this] {
                    live_fit_timer_armed_ = false;
                    scheduleFit_();
                });
            }
            return;
        }
    }
    if (job->live)
        live_fit_clock_.start();
    if (job == pending_surface_)
        pending_surface_.reset();
    if (!job->region && spare_surface_ && spare_surface_ != job) {
        // A request may have arrived while the previous frame was fitting.
        // Its inputs stay intact; take only reusable output buffers (and
        // saved-file input capacity that the worker is about to overwrite).
        auto take = [](auto &target, auto &spare) {
            if (target.capacity() < spare.capacity())
                target.swap(spare);
        };
        take(job->surfaces, spare_surface_->surfaces);
        if (!job->key.fast)
            take(job->flow, spare_surface_->flow);
        take(job->smooth, spare_surface_->smooth);
        take(job->sceneCorners, spare_surface_->sceneCorners);
        if (!job->inputPath.isEmpty()) {
            take(job->depths, spare_surface_->depths);
            take(job->flux, spare_surface_->flux);
        }
        spare_surface_.reset();
    }
    surface_busy_ = true;
    active_surface_ = job;
    ++surface_fit_count_;
    surface_future_ =
        QtConcurrent::run(&surface_pool_, [this, job, gate = surface_fit_gate_]() mutable {
            if (gate.isValid()) // tests only
                gate.waitForFinished();
            fitSurface_(*job, &surface_workspace_);
            job->workspaceBytes = surface_workspace_.bytes();
            QMetaObject::invokeMethod(
                this, [this, job] { onSurfaceFinished_(job); }, Qt::QueuedConnection);
        });
}

void SWMM2DResultsLayer::onSurfaceFinished_(const std::shared_ptr<SurfaceJob> &job)
{
    if (job->epoch != surface_epoch_ || active_surface_ != job)
        return;
    active_surface_.reset(); // capture may deliver completion before the queued callback
    surface_busy_ = false;
    surface_workspace_bytes_ = job->workspaceBytes;
    auto expected = surfaceKey_(job->key.frame);
    if (job->forEnvelope)
        expected.regionRev = 0;
    const bool valid = source_ && job->key.frame < source_->timeCount() && job->key == expected;
    if (valid) {
        if (job->region) {
            regional_error_ = job->regionalError;
            if (!job->acceptable) {
                ++regional_fallbacks_;
                surface_region_.reset();
                ++surface_region_revision_;
                pending_surface_.reset();
                if (!published_region_ && published_key_ == surfaceKey_(requested_time_idx_)) {
                    published_seq_ = request_seq_;
                    scheduleFit_();
                    return;
                }
                // Keep a failed regional attempt on the worker path even for
                // layers whose original small-mesh bootstrap was synchronous.
                auto full = std::make_shared<SurfaceJob>();
                full->key = surfaceKey_(requested_time_idx_);
                full->seq = ++request_seq_;
                full->epoch = surface_epoch_;
                full->policy = waterVisibilityPolicy();
                requested_key_ = full->key;
                readSurfaceJob_(*full);
                pending_surface_ = std::move(full);
                scheduleFit_();
                return;
            }
        }
        cacheSurface_(job);
        const int count = source_->timeCount();
        if (!job->region && (envelope_wanted_ || surfaceMaxSource_)) {
            resetEnvelopeIfStale_();
            if (job->key.frame == surfaceMaxFramesDone_ && job->key.frame < count - 1) {
                foldSurfaceMaximum(job->smooth, surfaceMaxCache_);
                ++surfaceMaxFramesDone_;
            }
            if (job->key.frame == count - 1)
                envelope_newest_ = job;
        }
        // Frames are shown in request order; one that finished after a newer
        // request was already displayed is kept in the cache only.
        if (!job->forEnvelope && job->seq > published_seq_) {
            publishSurface_(*job, job->seq);
            retainSurfaceBuffers_(job);
        }
    } else if (!job->forEnvelope && !pending_surface_ && job->seq == request_seq_) {
        loadFrame_(requested_time_idx_); // its frame changed while it was being fitted
        return;
    }
    scheduleFit_();
}

void SWMM2DResultsLayer::retainSurfaceBuffers_(const std::shared_ptr<SurfaceJob> &job)
{
    if (!job->buffersTransferred)
        return;
    // Coherent publication swapped the old displayed buffers into this
    // uncached job. Bootstrap has no old frame, so establish the normal
    // second buffer now; subsequent worker fits re-use it without growing.
    job->depths.resize(current_depths_.size());
    job->flux.resize(current_flux_.size());
    job->surfaces.resize(cellSurfaces_.size());
    if (!job->key.fast) // the fast surface has no flow corners
        job->flow.resize(cellSurfaces_.size());
    job->smooth.resize(surfaceDepths_.size());
    spare_surface_ = job;
    surface_buffer_bytes_ = surfaceJobBytes(*job);
}

void SWMM2DResultsLayer::cancelSurfaceJobs_()
{
    // S5b: every geometry change and the destructor come here first: a held reader (the 3D
    // view's topology read, holdGeometryFor) finishes before the geometry changes or goes.
    for (QFuture<void> &reader : geometry_readers_)
        reader.waitForFinished();
    geometry_readers_.clear();
    pending_surface_.reset();
    envelope_newest_.reset();
    if (surface_busy_) {
        surface_future_.waitForFinished();
        surface_busy_ = false;
    }
    active_surface_.reset();
    spare_surface_.reset();
    surface_workspace_ = {};
    surface_workspace_bytes_ = surface_buffer_bytes_ = 0;
    ++surface_epoch_; // a result already queued for delivery is ignored
    surface_cache_.clear();
    surface_cache_bytes_ = 0;
    syncSceneTriangleDepths(); // before the compact copy goes
    published_key_ = SurfaceKey{};
    std::vector<std::array<float, 3>>().swap(fast_scene_corners_);
    fast_values_.reset();          // S3
    published_seq_ = request_seq_; // nothing is in flight any more
}

void SWMM2DResultsLayer::holdGeometryFor(QFuture<void> reader)
{
    std::erase_if(geometry_readers_, [](const QFuture<void> &held) { return held.isFinished(); });
    geometry_readers_.push_back(std::move(reader));
}

void SWMM2DResultsLayer::setAsyncSurface(bool on)
{
    if (on == async_surface_)
        return;
    cancelSurfaceJobs_();
    async_surface_ = on;
}

std::shared_ptr<SWMM2DResultsLayer::SurfaceJob>
SWMM2DResultsLayer::cachedSurface_(const SurfaceKey &key) const
{
    for (auto it = surface_cache_.rbegin(); it != surface_cache_.rend(); ++it)
        if ((*it)->key == key)
            return *it;
    return {};
}

void SWMM2DResultsLayer::cacheSurface_(const std::shared_ptr<SurfaceJob> &job)
{
    if (cachedSurface_(job->key))
        return;
    surface_cache_.push_back(job);
    surface_cache_bytes_ += surfaceJobBytes(*job);
    setSurfaceCacheBytes(max_surface_cache_bytes_);
}

size_t SWMM2DResultsLayer::surfaceAuxiliaryBytes() const
{
    size_t bytes = surface_cache_bytes_ +
                   surfaceMaxCache_.capacity() * sizeof(CellWaterGeometry::CornerDepths);
    if (envelope_newest_ && !cachedSurface_(envelope_newest_->key))
        bytes += surfaceJobBytes(*envelope_newest_);
    return bytes;
}

size_t SWMM2DResultsLayer::surfaceWorkingBytes() const
{
    size_t bytes = surface_workspace_bytes_ + surface_buffer_bytes_;
    for (const auto &values : velocity_scratch_)
        bytes += values.capacity() * sizeof(float);
    if (cell_velocities_) // S5e
        for (const auto &values : *cell_velocities_)
            bytes += values.capacity() * sizeof(float);
    return bytes;
}

size_t SWMM2DResultsLayer::waterVisibilityBytes() const
{
    return cellFlowDepths_.capacity() * sizeof(CellWaterGeometry::CornerDepths) +
           cellFlowMaxDepths_.capacity() * sizeof(double) + cellFlowFlags_.capacity();
}

void SWMM2DResultsLayer::setSurfaceCacheBytes(size_t bytes)
{
    max_surface_cache_bytes_ = bytes;
    size_t drop = 0;
    while (drop < surface_cache_.size() && surface_cache_bytes_ > max_surface_cache_bytes_)
        surface_cache_bytes_ -= surfaceJobBytes(*surface_cache_[drop++]);
    surface_cache_.erase(surface_cache_.begin(), surface_cache_.begin() + std::ptrdiff_t(drop));
}

void SWMM2DResultsLayer::setCurrentTimeIndex(int t)
{
    if (!source_)
        return;
    const int n = source_->timeCount();
    if (n == 0)
        return;
    t = std::clamp(t, 0, n - 1);
    const bool inFlight = request_seq_ > published_seq_;
    // Asked for already and still being fitted with the same content.
    if (inFlight && t == requested_time_idx_ && requested_key_ == surfaceKey_(t))
        return;
    if (t == current_time_idx_ && !current_depths_.empty() && !surface_region_) {
        if (inFlight) { // back on the displayed frame: withdraw the newer request
            pending_surface_.reset();
            requested_time_idx_ = t;
            published_seq_ = ++request_seq_;
        }
        return;
    }
    loadFrame_(t);
}

void SWMM2DResultsLayer::refreshCurrentFrame()
{
    if (!source_)
        return;
    if (source_->isLive() && !live_render_enabled_)
        return;
    if (source_->isLive()) {
        // Coalesce with the other refresh requests of this tick.
        live_frame_dirty_ = true;
        scheduleLiveSync_();
        return;
    }
    const int n = source_->timeCount();
    if (n == 0)
        return;
    const int t = std::clamp(current_time_idx_ < 0 ? 0 : current_time_idx_, 0, n - 1);
    // The file may have rewritten this frame: cached fits no longer apply.
    surface_cache_.clear();
    surface_cache_bytes_ = 0;
    syncSceneTriangleDepths(); // fastSceneCorners() ends with the published key
    published_key_ = SurfaceKey{};
    loadFrame_(t);
}

void SWMM2DResultsLayer::scheduleLiveSync_()
{
    if (live_sync_pending_)
        return;
    live_sync_pending_ = true;
    // Zero-length timer: runs after the queued pushes already posted for this
    // tick have been delivered, so the four handlers cost one frame load.
    QTimer::singleShot(0, this, [this]() { liveSync_(); });
}

void SWMM2DResultsLayer::liveSync_()
{
    live_sync_pending_ = false;
    const bool wantRange = live_range_dirty_, wantFrame = live_frame_dirty_;
    live_range_dirty_ = live_frame_dirty_ = false;
    if (!source_ || !source_->isLive() || !live_render_enabled_)
        return;

    const int n = source_->timeCount();
    bool loaded = false;
    const QScopedValueRollback<bool> liveLoad(loading_live_, true);
    const auto requestedFrame = [this] {
        return async_surface_ && requested_time_idx_ >= 0 ? requested_time_idx_ : current_time_idx_;
    };
    const int before = requestedFrame();
    if (wantRange) {
        const int hi = std::max(0, n - 1);
        if (hi != last_range_hi_) {
            last_range_hi_ = hi;
            emit timeRangeChanged(0, hi);
        }
        // A shared playback controller can seek synchronously from the range
        // signal. Do not overwrite that request with the old cursor below.
        const int shown = requestedFrame();
        loaded = shown != before;
        // Follow the newest frame until the user scrubs (see refreshTimeRange).
        if (n > 0) {
            if (shown < 0) {
                setCurrentTimeIndex(0);
                loaded = true;
            } else if (follow_live_ && shown < n - 1) {
                setCurrentTimeIndex(n - 1);
                loaded = true;
            }
        }
    }
    if (wantFrame && !loaded && n > 0)
        loadFrame_(std::clamp(requestedFrame(), 0, n - 1));
}

void SWMM2DResultsLayer::setQsgOwnsRendering(bool own)
{
    if (m_qsgOwnsRendering == own)
        return;
    m_qsgOwnsRendering = own;
    // Both pipelines need a repaint: the CPU items must clear (or redraw)
    // and the canvas must regrab the QSG frame.
    if (graphics_item_)
        graphics_item_->geometryChanged();
    if (arrows_item_)
        arrows_item_->geometryChanged();
    emit repaintRequested();
}

void SWMM2DResultsLayer::setLiveRenderEnabled(bool on)
{
    if (live_render_enabled_ == on)
        return;
    live_render_enabled_ = on;
    // Re-arm follow-live on enable so the view jumps to the newest streamed
    // frame; refreshTimeRange() advances the cursor (and itself issues a
    // repaint via setCurrentTimeIndex when the frame changes).
    if (on) {
        follow_live_ = true;
        refreshTimeRange();
    }
    // Force a repaint regardless: on disable the QSG renderer must run once
    // more to drop its node tree (view clears); on enable a same-frame
    // refresh would otherwise not redraw.
    if (graphics_item_)
        graphics_item_->geometryChanged();
    if (arrows_item_)
        arrows_item_->geometryChanged();
    emit repaintRequested();
}

QString SWMM2DResultsLayer::sourceDescription() const
{
    if (!source_)
        return tr("(no source)");
    if (source_->isLive())
        return tr("live (engine)");
    if (auto *h5 = dynamic_cast<const HDF5Mesh2DSource *>(source_.get()))
        return h5->path();
    return tr("(in-memory results)");
}

QVector<QPair<QString, QString>> SWMM2DResultsLayer::extendedMetadata() const
{
    QVector<QPair<QString, QString>> md;
    if (!source_)
        return md;

    md.append({tr("Live"), source_->isLive() ? tr("yes (counts grow during run)") : tr("no")});
    md.append({tr("Vertices"), QString::number(source_->vertexCount())});
    {
        int nQuad = 0;
        for (const auto &c : cells_)
            if (c[3] >= 0)
                ++nQuad;
        const int nCell = source_->triangleCount();
        md.append({tr("Cells"),
                   tr("%1 (%2 triangles, %3 quads)").arg(nCell).arg(nCell - nQuad).arg(nQuad)});
    }

    const int n = source_->timeCount();
    md.append({tr("Time steps"), QString::number(n)});
    if (n > 0) {
        const QDateTime t0 = source_->simTimeAt(0);
        const QDateTime t1 = source_->simTimeAt(n - 1);
        if (t0.isValid() && t1.isValid())
            md.append({tr("Time range"), QStringLiteral("%1 → %2").arg(t0.toString(Qt::ISODate),
                                                                       t1.toString(Qt::ISODate))});
    }

    md.append({tr("Dry depth"), QStringLiteral("%1 m").arg(dryDepth(), 0, 'g', 3)});
    md.append({tr("Velocity / flux"), hasEdgeFluxData() ? tr("available") : tr("none")});

    // Run settings the engine records as root attributes; an absent one adds no row.
    const QString conventions = source_->rootStringAttribute("Conventions");
    if (!conventions.isEmpty())
        md.append({tr("Conventions"), conventions});
    const QString turbulence = source_->rootStringAttribute("turbulence_model");
    if (!turbulence.isEmpty())
        md.append({tr("Turbulence model"), turbulence});
    const QString scheme = source_->rootStringAttribute("order2_time_scheme");
    if (!scheme.isEmpty())
        md.append({tr("Order-2 time scheme"), scheme == QLatin1String("HANCOCK")
                                                  ? tr("Single-stage (MUSCL-Hancock)")
                                                  : scheme});
    return md;
}

void SWMM2DResultsLayer::refreshTimeRange()
{
    if (!source_)
        return;

    // Live master gate: when live rendering is switched off mid-run, freeze the
    // 2D layer ENTIRELY — and crucially, return BEFORE emitting timeRangeChanged.
    // Frames keep streaming into the source via pushDepths even while off, so
    // emitting the (growing) range would re-normalize the animation cursor
    // against an ever-larger timespan and make the slider drift even though the
    // displayed frame is held — the "slider still progressing when live updating
    // is off" bug. The range and cursor now hold until live rendering is
    // re-enabled (setLiveRenderEnabled(true) calls refreshTimeRange to catch up).
    if (source_->isLive() && !live_render_enabled_)
        return;

    // Live (streaming) source: seed the first frame so the map isn't blank, then
    // follow the newest frame as ticks arrive so the run animates in place. The
    // moment the user drives playback (slider / Play), follow_live_ is cleared
    // (AnimationController::driverSetStep) so their chosen frame stays put; it
    // re-arms when they seek back to the latest frame. Coalesced: the depth
    // and flux handlers both call this per tick, and timeRangeChanged is only
    // emitted when the range actually grew (liveSync_).
    if (source_->isLive()) {
        live_range_dirty_ = true;
        scheduleLiveSync_();
        return;
    }

    const int n = source_->timeCount();
    emit timeRangeChanged(0, std::max(0, n - 1));
    if (n <= 0)
        return;
    // Non-live (e.g. a file source still being appended) keeps follow-latest.
    if (current_time_idx_ < n - 1)
        setCurrentTimeIndex(n - 1);
}

void SWMM2DResultsLayer::closeSource()
{
    const QPointer<SWMM2DResultsLayer> owner(this);
    dropSceneBuild_(); // 3D 10M open: a scene still building is dropped, its file closed
    const auto generation = ++source_revision_;
    source_adopting_ = true;
    cancelSurfaceJobs_();
    requested_time_idx_ = -1;
    envelope_wanted_ = false;
    m_scalarGeometryCache.clear();
    // Drop the source's underlying file handle.  unique_ptr destruction
    // runs HDF5Mesh2DSource::~HDF5Mesh2DSource → Mesh2DH5Reader::~Mesh2DH5Reader
    // → H5Fclose, releasing the file so the engine can truncate / rewrite.
    source_.reset();
    surface_region_.reset();
    published_region_.reset();
    analysis_surface_.reset();
    surfaceNeighbors_.clear();
    hydraulic_view_ = {};
    current_time_idx_ = -1;
    last_range_hi_ = -1;
    live_range_dirty_ = live_frame_dirty_ = false;
    cellMaxSource_ = nullptr;
    cellMaxCache_.clear();
    current_depths_.clear();
    current_flux_.clear();
    cellFlowDepths_.clear();
    cellFlowMaxDepths_.clear();
    cellFlowFlags_.clear();
    // Per-tri animated state is cleared on next setSource via
    // rebuildSceneGeometry_(); for the moment, just blank the canvas.
    for (auto &t : m_sceneTris) {
        t.depth = 0.0f;
        t.dv0 = t.dv1 = t.dv2 = 0.0f;
        t.vx = t.vy = t.vmag = 0.0f;
    }
    scene_velocity_zero_ = false;
    m_sceneEdges.clear(); // Issue 3 — drop the wireframe with the source
    m_maxEdgeSlope = 0.0f;
    m_sceneEdgesFiled = true; // C-6 D1: none to file until a scene is installed
    vvx_.clear();         // V1 — drop the per-vertex velocity field
    vvy_.clear();
    velocity_scratch_ = {};
    cell_velocities_.reset(); // S5e
    have_velocity_ = false;
    if (graphics_item_)
        graphics_item_->geometryChanged();
    if (arrows_item_)
        arrows_item_->geometryChanged();
    emit timeRangeChanged(0, 0);
    if (!owner || generation != source_revision_)
        return;
    emit currentTimeChanged(-1);
    if (!owner || generation != source_revision_)
        return;
    emit currentDateTimeChanged(QDateTime());
    if (!owner || generation != source_revision_)
        return;
    emit repaintRequested();
    if (!owner || generation != source_revision_)
        return;
    source_adopting_ = false;
    emit sourceChanged();
}

void SWMM2DResultsLayer::setDryDepth(double d)
{
    if (!std::isfinite(d) || d < 0.0)
        return;
    const bool changed = (d != dry_depth_);
    dry_depth_ = d;
    // Drive the vector overlays' wet/dry cutoff from the same model DRY_DEPTH so
    // the rendered wet extent (cells AND velocity/flow vectors) matches what the
    // solver considers wet. The paint pass gates vectors on
    // max(sublayer dryDepthCutoff, layer dryDepth) (see paint loops ~757/896),
    // so the sublayer floor must track the layer threshold, not the 1 cm default.
    // Sync unconditionally (idempotent): the layer default already equals some
    // models' DRY_DEPTH, so an early return on `changed` would leave the 1 cm
    // sublayer floor in place and keep clipping shallow vectors.
    if (m_velocityVectorSublayer && m_velocityVectorSublayer->vectorStyle())
        m_velocityVectorSublayer->vectorStyle()->setDryDepthCutoff(d);
    if (changed) {
        refreshWaterDisplayPolicy_();
    }
}

void SWMM2DResultsLayer::setThinFilmDepth(double metres)
{
    if (!std::isfinite(metres))
        return;
    metres = metres < 0.0 ? -1.0 : metres;
    if (thin_film_depth_ == metres)
        return;
    thin_film_depth_ = metres;
    refreshWaterDisplayPolicy_();
}

void SWMM2DResultsLayer::setShowThinFilms(bool show)
{
    if (show_thin_films_ == show)
        return;
    show_thin_films_ = show;
    refreshWaterDisplayPolicy_();
}

QJsonObject SWMM2DResultsLayer::waterDisplayPolicyToJson() const
{
    return {{QStringLiteral("version"), 1},
            {QStringLiteral("thinFilmDepthMetres"), thin_film_depth_},
            {QStringLiteral("showThinFilms"), show_thin_films_}};
}

void SWMM2DResultsLayer::restoreWaterDisplayPolicy(const QJsonObject &json)
{
    if (json.value(QStringLiteral("version")).toInt() != 1)
        return;
    const auto depth = json.value(QStringLiteral("thinFilmDepthMetres"));
    const auto show = json.value(QStringLiteral("showThinFilms"));
    if (!depth.isDouble() || !std::isfinite(depth.toDouble()) || !show.isBool())
        return;
    const double metres = depth.toDouble() < 0.0 ? -1.0 : depth.toDouble();
    if (thin_film_depth_ == metres && show_thin_films_ == show.toBool())
        return;
    thin_film_depth_ = metres;
    show_thin_films_ = show.toBool();
    refreshWaterDisplayPolicy_();
}

void SWMM2DResultsLayer::refreshWaterDisplayPolicy_()
{
    // Recompute historical visibility from each historical frame, not the
    // current mask. Invalidate pending map work before requesting a repaint.
    ++policy_revision_;
    surfaceMaxSource_ = nullptr;
    if ((async_surface_ || surface_region_) && source_ && requested_time_idx_ >= 0 &&
        published_key_.frame >= 0) {
        // Refit the requested frame under the new policy on the worker. The
        // policy signal is emitted together with the refitted surface.
        policy_signal_pending_ = true;
        loadFrame_(requested_time_idx_);
        return;
    }
    applyCurrentDepths_();
    applyCurrentFlux_();
    if (graphics_item_)
        graphics_item_->geometryChanged();
    if (arrows_item_)
        arrows_item_->geometryChanged();
    emit waterDisplayPolicyChanged();
    emit repaintRequested();
}

void SWMM2DResultsLayer::setMaxDepth(double d)
{
    if (d == max_depth_)
        return;
    max_depth_ = d;
    max_depth_user_set_ = true;
    if (graphics_item_)
        graphics_item_->geometryChanged();
    emit repaintRequested();
}

// Gap A3.1 — velocity knobs are facades over the VelocityVector sublayer.
// The sublayer model is what the paint pass gates on / reads from, so the
// dialog's legacy setters and the layer tree's sublayer toggles converge on
// one state. Sublayer style mutations emit styleChanged → invalidated →
// repaint, so no manual geometryChanged is needed on those paths.

bool SWMM2DResultsLayer::velocityVectorsVisible() const
{
    if (const auto *row = velocityResultSublayer())
        return row->isVisible() && row->vectorStyle()->arrows();
    return m_velocityVectorSublayer ? m_velocityVectorSublayer->isVisible() : velocity_visible_;
}

void SWMM2DResultsLayer::setVelocityVectorsVisible(bool v)
{
    velocity_visible_ = v;
    // The velocity vector row owns the arrows when it exists.
    if (auto *row = velocityResultSublayer()) {
        row->vectorStyle()->setArrows(v);
        if (v)
            row->setVisible(true);
        return;
    }
    if (m_velocityVectorSublayer) {
        m_velocityVectorSublayer->setVisible(v);
        return;
    }
    if (arrows_item_)
        arrows_item_->geometryChanged();
    emit repaintRequested();
}

qreal SWMM2DResultsLayer::velocityOpacity() const
{
    return m_velocityVectorSublayer ? m_velocityVectorSublayer->opacity() : velocity_opacity_;
}

void SWMM2DResultsLayer::setVelocityOpacity(qreal alpha)
{
    alpha = std::clamp<qreal>(alpha, 0.0, 1.0);
    velocity_opacity_ = alpha;
    if (m_velocityVectorSublayer) {
        m_velocityVectorSublayer->setOpacity(alpha);
        return;
    }
    if (arrows_item_)
        arrows_item_->geometryChanged();
    emit repaintRequested();
}

double SWMM2DResultsLayer::velocityArrowScale() const
{
    if (m_velocityVectorSublayer && m_velocityVectorSublayer->vectorStyle())
        return m_velocityVectorSublayer->vectorStyle()->glyphLengthScalePxPerMps();
    return velocity_arrow_scale_;
}

void SWMM2DResultsLayer::setVelocityArrowScale(double scale)
{
    if (scale <= 0.0)
        return;
    velocity_arrow_scale_ = scale;
    if (m_velocityVectorSublayer && m_velocityVectorSublayer->vectorStyle()) {
        m_velocityVectorSublayer->vectorStyle()->setGlyphLengthScalePxPerMps(scale);
        return;
    }
    if (arrows_item_)
        arrows_item_->geometryChanged();
    emit repaintRequested();
}

void SWMM2DResultsLayer::setMaxVelocity(double v)
{
    if (v <= 0.0)
        return;
    if (v == max_velocity_)
        return;
    max_velocity_ = v;
    max_velocity_user_set_ = true;
    if (arrows_item_)
        arrows_item_->geometryChanged();
    emit repaintRequested();
}

// ---------------------------------------------------------------------------
// Color-ramp + contour styling (Slice CF.MVP-fix.3)
// ---------------------------------------------------------------------------

void SWMM2DResultsLayer::setColorRampStyle(ColorRampStyle s)
{
    if (s == color_ramp_style_)
        return;
    color_ramp_style_ = s;
    if (graphics_item_)
        graphics_item_->geometryChanged();
    emit repaintRequested();
}

void SWMM2DResultsLayer::setColorClasses(int n)
{
    n = std::clamp(n, 2, 64);
    if (n == color_classes_)
        return;
    color_classes_ = n;
    if (graphics_item_)
        graphics_item_->geometryChanged();
    emit repaintRequested();
}

// Gap A3.1 — band / isoline knobs are facades over the ContourBand /
// Isoline sublayers (visibility, sublayer opacity, style-bag props). Paint
// gates on sublayer visibility and prefers the style-bag values, so before
// this change the dialog's setters wrote fields paint never consulted —
// every "Show bands"/"Levels"/"Color" control in the 2D panel was dead.

bool SWMM2DResultsLayer::filledContours() const
{
    return m_contourBandSublayer ? m_contourBandSublayer->isVisible() : filled_contours_;
}

void SWMM2DResultsLayer::setFilledContours(bool on)
{
    filled_contours_ = on;
    // The depth row drives the band pass when it exists.
    if (auto *row = depthResultSublayer()) {
        row->fillStyle()->setFilledContours(on);
        if (on)
            row->setVisible(true);
        return;
    }
    if (m_contourBandSublayer) {
        m_contourBandSublayer->setVisible(on);
        return;
    }
    if (graphics_item_)
        graphics_item_->geometryChanged();
}

double SWMM2DResultsLayer::filledContoursOpacity() const
{
    return m_contourBandSublayer ? m_contourBandSublayer->opacity() : filled_contours_opacity_;
}

void SWMM2DResultsLayer::setFilledContoursOpacity(double a)
{
    a = std::clamp(a, 0.0, 1.0);
    filled_contours_opacity_ = a;
    if (m_contourBandSublayer) {
        m_contourBandSublayer->setOpacity(a);
        return;
    }
    if (graphics_item_)
        graphics_item_->geometryChanged();
}

int SWMM2DResultsLayer::filledContoursLevels() const
{
    if (m_contourBandSublayer && m_contourBandSublayer->bandStyle())
        return m_contourBandSublayer->bandStyle()->bandCount();
    return filled_contours_levels_;
}

void SWMM2DResultsLayer::setFilledContoursLevels(int n)
{
    n = std::clamp(n, 2, 32);
    filled_contours_levels_ = n;
    if (m_contourBandSublayer && m_contourBandSublayer->bandStyle()) {
        m_contourBandSublayer->bandStyle()->setBandCount(n);
        return;
    }
    if (graphics_item_)
        graphics_item_->geometryChanged();
}

bool SWMM2DResultsLayer::isolines() const
{
    return m_isolineSublayer ? m_isolineSublayer->isVisible() : isolines_;
}

void SWMM2DResultsLayer::setIsolines(bool on)
{
    isolines_ = on;
    // The depth row drives the isoline pass when it exists.
    if (auto *row = depthResultSublayer()) {
        row->fillStyle()->setIsolines(on);
        if (on)
            row->setVisible(true);
        return;
    }
    if (m_isolineSublayer) {
        m_isolineSublayer->setVisible(on);
        return;
    }
    if (graphics_item_)
        graphics_item_->geometryChanged();
}

int SWMM2DResultsLayer::isolinesLevels() const
{
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle())
        return m_isolineSublayer->isolineStyle()->isoValueCount();
    return isolines_levels_;
}

void SWMM2DResultsLayer::setIsolinesLevels(int n)
{
    n = std::clamp(n, 1, 32);
    isolines_levels_ = n;
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle()) {
        m_isolineSublayer->isolineStyle()->setIsoValueCount(n);
        return;
    }
    if (graphics_item_)
        graphics_item_->geometryChanged();
}

QColor SWMM2DResultsLayer::isolinesColor() const
{
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle())
        return m_isolineSublayer->isolineStyle()->color();
    return isolines_color_;
}

void SWMM2DResultsLayer::setIsolinesColor(QColor c)
{
    isolines_color_ = c;
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle()) {
        m_isolineSublayer->isolineStyle()->setColor(c);
        return;
    }
    if (graphics_item_)
        graphics_item_->geometryChanged();
}

double SWMM2DResultsLayer::isolinesWidth() const
{
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle())
        return m_isolineSublayer->isolineStyle()->lineWidthPx();
    return isolines_width_;
}

void SWMM2DResultsLayer::setIsolinesWidth(double px)
{
    px = std::clamp(px, 0.25, 10.0);
    isolines_width_ = px;
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle()) {
        m_isolineSublayer->isolineStyle()->setLineWidthPx(px);
        return;
    }
    if (graphics_item_)
        graphics_item_->geometryChanged();
}

std::pair<float, int> SWMM2DResultsLayer::currentPeak() const
{
    if (published_region_ && source_) {
        std::vector<float> values;
        if (!source_->readDepthsAt(current_time_idx_, values))
            return {0, -1};
        std::pair<float, int> peak{0, -1};
        for (size_t c = 0; c < values.size(); ++c)
            if (std::isfinite(values[c]) && values[c] > peak.first)
                peak = {values[c], int(c)};
        return peak;
    }
    if (current_depths_.empty())
        return {0.0f, -1};
    auto it = std::max_element(current_depths_.begin(), current_depths_.end());
    return {*it, static_cast<int>(std::distance(current_depths_.begin(), it))};
}

void SWMM2DResultsLayer::setCurrentSimTime(QDateTime t)
{
    if (!source_ || !t.isValid())
        return;
    const int n = source_->timeCount();
    if (n == 0)
        return;

    // 2026-07-19 — binary search for the nearest frame (slider scrub perf;
    // replaces the O(n) linear scan). The H5 /time dataset is monotonically
    // increasing, so bisect index space for the first frame >= t, then pick
    // the nearer of that frame and its predecessor. simTimeAt() is O(1), so
    // no need to materialize the times.
    int lo = 0, hi = n - 1;
    while (lo < hi) {
        const int mid = lo + (hi - lo) / 2;
        const QDateTime tm = source_->simTimeAt(mid);
        if (tm.isValid() && tm < t)
            lo = mid + 1;
        else
            hi = mid;
    }
    int best = lo;
    if (lo > 0) {
        const QDateTime tPrev = source_->simTimeAt(lo - 1);
        const QDateTime tCurr = source_->simTimeAt(lo);
        if (tPrev.isValid() &&
            (!tCurr.isValid() || std::abs(t.msecsTo(tPrev)) <= std::abs(t.msecsTo(tCurr))))
            best = lo - 1;
    }
    // Issue 2 — this setter is only ever reached from a user scrub (the slider)
    // or animation sync, never from the live-ingest path (refreshTimeRange calls
    // setCurrentTimeIndex directly). Take manual playback control of a LIVE
    // source so the chosen frame stays put instead of being yanked to the newest
    // streamed frame on the next tick; re-arm follow-live only when the user
    // lands on the latest frame (mirrors AnimationController::driverSetStep).
    if (source_->isLive())
        follow_live_ = (best >= n - 1);
    setCurrentTimeIndex(best);
}

void SWMM2DResultsLayer::setCurrentSimTimeAsOf(QDateTime cursor)
{
    if (!source_ || !cursor.isValid())
        return;
    const int n = source_->timeCount();
    if (n == 0)
        return;

    // Largest index whose frame time is at or before the cursor (causal floor).
    // Clamp to 0 (hold the first frame) when the cursor precedes every frame.
    //
    // 2026-07-19 — binary search (slider scrub perf; replaces the O(n)
    // linear scan). /time is monotonic: bisect for the first frame >
    // cursor; the causal floor is the frame before it.
    int lo = 0, hi = n; // half-open [lo, hi)
    while (lo < hi) {
        const int mid = lo + (hi - lo) / 2;
        const QDateTime tm = source_->simTimeAt(mid);
        if (tm.isValid() && tm <= cursor)
            lo = mid + 1;
        else
            hi = mid;
    }
    const int best = std::max(0, lo - 1);
    // Issue 2 — same manual-control handoff as setCurrentSimTime: a causal sync
    // from the slider/animation must not leave a LIVE source free to snap back
    // to the newest frame. Re-arm only at the latest frame.
    if (source_->isLive())
        follow_live_ = (best >= n - 1);
    setCurrentTimeIndex(best);
}

// ---------------------------------------------------------------------------
// CF.3 — cell selection / highlight
// ---------------------------------------------------------------------------

QVector<int> SWMM2DResultsLayer::pickCellsInRect(const QRectF &sceneRect) const
{
    QVector<int> hits;
    if (sceneRect.isNull() || cellCentroidScene_.empty())
        return hits;
    const int nCell = static_cast<int>(cellCentroidScene_.size());
    hits.reserve(nCell / 4);
    for (int i = 0; i < nCell; ++i) {
        if (sceneRect.contains(cellCentroidScene_[size_t(i)]))
            hits.push_back(i);
    }
    return hits;
}

QVector<int> SWMM2DResultsLayer::pickCellsInPolygon(const QPolygonF &scenePoly) const
{
    QVector<int> hits;
    if (scenePoly.size() < 3 || cellCentroidScene_.empty())
        return hits;
    const int nCell = static_cast<int>(cellCentroidScene_.size());
    hits.reserve(nCell / 4);
    for (int i = 0; i < nCell; ++i) {
        if (scenePoly.containsPoint(cellCentroidScene_[size_t(i)], Qt::OddEvenFill))
            hits.push_back(i);
    }
    return hits;
}

namespace
{
// Barycentric point-in-triangle test for scene-space coordinates.
/**
 * @param[in] p Finite scene-map sample.
 * @param[in] a,b,c Finite triangle points in same frame.
 * @return True on/in nondegenerate triangle including boundaries, false nonfinite/absolute
 *   double-area<=1e-18; winding independent, no epsilon expansion.
 */
inline bool pointInTriangle(const QPointF &p, const QPointF &a, const QPointF &b, const QPointF &c)
{
    if (!std::isfinite(p.x()) || !std::isfinite(p.y()) || !std::isfinite(a.x()) ||
        !std::isfinite(a.y()) || !std::isfinite(b.x()) || !std::isfinite(b.y()) ||
        !std::isfinite(c.x()) || !std::isfinite(c.y()))
        return false;
    if (!(std::abs(twiceSignedArea(a, b, c)) > 1e-18))
        return false;

    const double d1 = (p.x() - b.x()) * (a.y() - b.y()) - (a.x() - b.x()) * (p.y() - b.y());
    const double d2 = (p.x() - c.x()) * (b.y() - c.y()) - (b.x() - c.x()) * (p.y() - c.y());
    const double d3 = (p.x() - a.x()) * (c.y() - a.y()) - (c.x() - a.x()) * (p.y() - a.y());
    const bool hasNeg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    const bool hasPos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return !(hasNeg && hasPos);
}
} // namespace

int SWMM2DResultsLayer::pickCellAt(const QPointF &scenePt) const
{
    const int tri = pickDisplayTriAt_(scenePt);
    if (tri < 0 || tri >= static_cast<int>(triCell_.size()))
        return -1;
    return triCell_[size_t(tri)];
}

QVariantMap SWMM2DResultsLayer::identifyCell(int cell) const
{
    QVariantMap m;
    if (cell < 0 || cell >= cellCount())
        return m;
    m.insert(QStringLiteral("Type"), QStringLiteral("Cell"));
    m.insert(QStringLiteral("Name"), QString::number(cell));
    m.insert(QStringLiteral("Cell"), cell);
    double bed = 0.0;
    int corners = 0;
    for (int v : cells_[size_t(cell)])
        if (v >= 0 && size_t(v) < vz_.size() && std::isfinite(vz_[size_t(v)])) {
            bed += vz_[size_t(v)];
            ++corners;
        }
    if (corners > 0)
        bed /= corners;
    float depth = std::numeric_limits<float>::quiet_NaN();
    if (!(source_ && source_->readDepthAt(current_time_idx_, cell, depth)) &&
        size_t(cell) + 1 < cellTri0_.size() &&
        cellTri0_[size_t(cell)] < cellTri0_[size_t(cell) + 1])
        depth = sceneTriangleDepth(cellTri0_[size_t(cell)]);
    if (corners > 0)
        m.insert(QStringLiteral("Bed elevation (m)"), bed);
    if (std::isfinite(depth)) {
        m.insert(QStringLiteral("Depth (m)"), double(depth));
        if (corners > 0)
            m.insert(QStringLiteral("Water level (m)"), bed + double(depth));
    }
    m.insert(QStringLiteral("Time index"), current_time_idx_);
    return m;
}

int SWMM2DResultsLayer::pickDisplayTriAt_(const QPointF &scenePt) const
{
    // Fast path: the spatial grid narrows the search to the one cell containing
    // the point — O(candidates) instead of an O(n) scan over all cells. The
    // containing triangle is guaranteed to be registered in that cell.
    if (!m_pickGrid.isEmpty()) {
        const int *b = nullptr, *e = nullptr;
        m_pickGrid.candidatesAtPoint(scenePt.x(), scenePt.y(), b, e);
        for (const int *p = b; p < e; ++p) {
            const auto &t = m_sceneTris[*p];
            if (pointInTriangle(scenePt, t.a, t.b, t.c))
                return *p;
        }
        return -1;
    }

    // Fallback: linear scan when the grid isn't built. Stops at first hit.
    for (int i = 0; i < m_sceneTris.size(); ++i) {
        const auto &t = m_sceneTris[i];
        if (pointInTriangle(scenePt, t.a, t.b, t.c))
            return i;
    }
    return -1;
}

float SWMM2DResultsLayer::depthAtSceneNow(const QPointF &scenePt) const
{
    const int idx = pickDisplayTriAt_(scenePt);
    if (idx < 0 || idx >= m_sceneTris.size())
        return 0.0f;
    if (published_region_ && source_) {
        float depth = std::numeric_limits<float>::quiet_NaN();
        source_->readDepthAt(current_time_idx_, triCell_[size_t(idx)], depth);
        return depth;
    }
    return sceneTriangleDepth(idx); // sub-triangle carries its CELL's depth
}

float SWMM2DResultsLayer::depthAtSceneInterp(const QPointF &scenePt) const
{
    return depthAtDisplayTriInterp_(pickDisplayTriAt_(scenePt), scenePt);
}

float SWMM2DResultsLayer::depthAtCellInterp(int cell, const QPointF &scenePt) const
{
    // Interpolate depth at a point whose containing CELL is already known
    // (e.g. the cached Sample::triIdx during animation), skipping the cell
    // search entirely. Bounds-checks so a stale cached index can't crash —
    // worst case it returns 0 until the profile rebuilds. For a quad, pick
    // the sub-triangle that contains the point (barycentric per sub-triangle,
    // never bilinear); fall back to the first when the point sits on the
    // boundary within rounding.
    if (cell < 0 || cell + 1 >= static_cast<int>(cellTri0_.size()))
        return 0.0f;
    const int t0 = cellTri0_[size_t(cell)], t1 = cellTri0_[size_t(cell) + 1];
    if (t0 >= t1)
        return 0.0f;
    int idx = t0;
    for (int t = t0; t < t1; ++t) {
        if (t >= m_sceneTris.size())
            break;
        const auto &st = m_sceneTris[t];
        if (pointInTriangle(scenePt, st.a, st.b, st.c)) {
            idx = t;
            break;
        }
    }
    return depthAtDisplayTriInterp_(idx, scenePt);
}

double SWMM2DResultsLayer::groundAtDisplayTriangle(int idx, const QPointF &p) const
{
    if (idx < 0 || idx >= m_sceneTris.size() || size_t(idx) >= tris_.size())
        return std::numeric_limits<double>::quiet_NaN();
    const auto &t = m_sceneTris[idx];
    const auto &ids = tris_[size_t(idx)];
    for (int id : ids)
        if (id < 0 || size_t(id) >= vz_.size())
            return std::numeric_limits<double>::quiet_NaN();
    std::array<double, 3> w;
    if (!CellWaterGeometry::barycentric(p, t.a, t.b, t.c, w))
        return std::numeric_limits<double>::quiet_NaN();
    const double z0 = vz_[ids[0]];
    return z0 + w[1] * (vz_[ids[1]] - z0) + w[2] * (vz_[ids[2]] - z0);
}

double SWMM2DResultsLayer::signedDepthAtDisplayTriangle(int idx, const QPointF &p) const
{
    const auto analysis = analysisSurface_();
    return signedDepthAtDisplayTriangle(idx, p, analysis ? analysis->smooth : surfaceDepths_);
}

double SWMM2DResultsLayer::signedDepthAtDisplayTriangle(
    int idx, const QPointF &p, const std::vector<CellWaterGeometry::CornerDepths> &field) const
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (idx < 0 || size_t(idx) >= triCell_.size() || idx >= m_sceneTris.size())
        return nan;
    const int cell = triCell_[size_t(idx)];
    if (cell < 0 || size_t(cell) >= field.size())
        return nan;
    const auto &tri = m_sceneTris[idx];
    std::array<double, 3> w;
    if (!CellWaterGeometry::barycentric(p, tri.a, tri.b, tri.c, w))
        return nan;
    double depth = 0;
    for (int k = 0; k < 3; ++k) {
        const int v = tris_[size_t(idx)][k];
        const auto &ids = cells_[size_t(cell)];
        const auto it = std::find(ids.begin(), ids.end(), v);
        if (v < 0 || it == ids.end())
            return nan;
        depth += w[k] * field[size_t(cell)][size_t(it - ids.begin())];
    }
    return depth;
}

CellWaterGeometry::Surface SWMM2DResultsLayer::surfaceForDepth(int cell, double depth) const
{
    if (cell < 0 || size_t(cell) >= cellSplit_.size())
        return {};
    return CellWaterGeometry::reconstruct(cellSplit_[size_t(cell)], depth, vz_);
}

float SWMM2DResultsLayer::depthAtDisplayTriInterp_(int idx, const QPointF &p) const
{
    return float(std::max(0.0, signedDepthAtDisplayTriangle(idx, p)));
}

bool SWMM2DResultsLayer::cellHasSurface(int cell) const
{
    return CellWaterGeometry::visible(cellWaterDisplayState(cell), waterVisibilityPolicy());
}

CellWaterGeometry::DisplayState SWMM2DResultsLayer::cellWaterDisplayState(int cell) const
{
    if (published_region_) {
        const auto analysis = analysisSurface_();
        if (!analysis || cell < 0 || size_t(cell) >= analysis->smooth.size())
            return CellWaterGeometry::DisplayState::Invalid;
        const auto raw = CellWaterGeometry::displayState(
            cellSplit_[size_t(cell)], surfaceForDepth(cell, analysis->depths[size_t(cell)]), vz_,
            waterVisibilityPolicy());
        if (!CellWaterGeometry::visible(raw, waterVisibilityPolicy()) || analysis->flow.empty())
            return raw;
        return CellWaterGeometry::displayState(analysis->flow[size_t(cell)],
                                               cellSplit_[size_t(cell)].vertexCount(),
                                               waterVisibilityPolicy());
    }
    if (cell < 0 || size_t(cell) >= cellSurfaces_.size() || size_t(cell) >= cellSplit_.size())
        return CellWaterGeometry::DisplayState::Invalid;
    const auto raw = CellWaterGeometry::displayState(
        cellSplit_[size_t(cell)], cellSurfaces_[size_t(cell)], vz_, waterVisibilityPolicy());
    if (!CellWaterGeometry::visible(raw, waterVisibilityPolicy()))
        return raw;
    if (size_t(cell) < cellFlowDepths_.size())
        return CellWaterGeometry::displayState(cellFlowDepths_[size_t(cell)],
                                               cellSplit_[size_t(cell)].vertexCount(),
                                               waterVisibilityPolicy());
    if (size_t(cell) < cellFlowMaxDepths_.size())
        return CellWaterGeometry::displayState(
            CellWaterGeometry::DepthSummary{cellFlowMaxDepths_[size_t(cell)],
                                            cellFlowFlags_[size_t(cell)]},
            waterVisibilityPolicy());
    return raw;
}

SWMM2DResultsLayer::VelocityField SWMM2DResultsLayer::captureVelocityField() const
{
    // C-6 D2c (2026-12-24): a cell without a finite speed for the frame shown carries no velocity.
    // Its speed is the per-cell value applyCurrentFlux_ copied into its display triangles
    // (velocity_scratch_[2]), which stands while cell_velocities_ is set: every path that clears
    // or zeroes the triangles' velocity resets cell_velocities_ too. Reading the cells in order
    // costs a fraction of gathering each cell's first triangle (30 ms a glyph frame at 10M cells).
    const std::vector<float> *speeds =
        cell_velocities_ && velocity_scratch_[2].size() == cells_.size() ? &velocity_scratch_[2]
                                                                         : nullptr;
    const auto noSpeed = [&](size_t c) {
        return cellTri0_[c] >= m_sceneTris.size() || (speeds && !std::isfinite((*speeds)[c]));
    };
    if (published_region_) {
        VelocityField field;
        field.cells = published_region_->cells;
        field.vertices = published_region_->vertices;
        for (int c : field.cells) {
            const auto state = CellWaterGeometry::displayState(surfaceDepths_[size_t(c)],
                                                               cellSplit_[size_t(c)].vertexCount(),
                                                               waterVisibilityPolicy());
            field.depths.push_back(noSpeed(size_t(c)) ? std::numeric_limits<float>::quiet_NaN()
                                   : CellWaterGeometry::visible(state, waterVisibilityPolicy())
                                       ? current_depths_[size_t(c)]
                                       : 0.f);
        }
        for (int v : field.vertices) {
            field.vx.push_back(vvx_[size_t(v)]);
            field.vy.push_back(vvy_[size_t(v)]);
        }
        return field;
    }
    VelocityField field{current_depths_, vvx_, vvy_, {}, {}};
    for (size_t c = 0; c < field.depths.size(); ++c)
        if (noSpeed(c))
            field.depths[c] = std::numeric_limits<float>::quiet_NaN();
        else if (!CellWaterGeometry::visible(CellWaterGeometry::displayState(surfaceDepths_[c],
                                                                        cellSplit_[c].vertexCount(),
                                                                        waterVisibilityPolicy()),
                                        waterVisibilityPolicy()))
            field.depths[c] = 0.0f;
    return field;
}

bool SWMM2DResultsLayer::velocityAtScene(const QPointF &scenePt, float &outVx, float &outVy) const
{
    const int cell = pickCellAt(scenePt);
    if (cell < 0 || size_t(cell) >= surfaceDepths_.size() ||
        (cellTri0_[size_t(cell)] >= m_sceneTris.size() ||
         !std::isfinite(m_sceneTris[cellTri0_[size_t(cell)]].vmag)) ||
        !CellWaterGeometry::visible(
            CellWaterGeometry::displayState(surfaceDepths_[size_t(cell)],
                                            cellSplit_[size_t(cell)].vertexCount(),
                                            waterVisibilityPolicy()),
            waterVisibilityPolicy())) {
        outVx = outVy = 0;
        return false;
    }
    return velocityAtScene_(scenePt, outVx, outVy, current_depths_, vvx_, vvy_);
}

bool SWMM2DResultsLayer::velocityAtScene(const QPointF &scenePt, float &outVx, float &outVy,
                                         const VelocityField &field) const
{
    if (field.cells.empty())
        return velocityAtScene_(scenePt, outVx, outVy, field.depths, field.vx, field.vy);
    outVx = outVy = 0;
    const int t = pickDisplayTriAt_(scenePt);
    if (t < 0)
        return false;
    const int c = triCell_[size_t(t)];
    const auto cell = std::lower_bound(field.cells.begin(), field.cells.end(), c);
    if (cell == field.cells.end() || *cell != c)
        return false;
    const float depth = field.depths[size_t(cell - field.cells.begin())];
    if (!std::isfinite(depth) || depth <= 0 || depth < dry_depth_)
        return false;
    std::array<double, 3> w;
    const auto &tri = m_sceneTris[t];
    if (!CellWaterGeometry::barycentric(scenePt, tri.a, tri.b, tri.c, w))
        return false;
    for (int k = 0; k < 3; ++k) {
        const int v = tris_[size_t(t)][k];
        const auto at = std::lower_bound(field.vertices.begin(), field.vertices.end(), v);
        if (at == field.vertices.end() || *at != v) {
            outVx = outVy = 0;
            return false;
        }
        const size_t i = size_t(at - field.vertices.begin());
        outVx += float(w[k] * field.vx[i]);
        outVy += float(w[k] * field.vy[i]);
    }
    return true;
}

bool SWMM2DResultsLayer::velocityAtScene_(const QPointF &scenePt, float &outVx, float &outVy,
                                          const std::vector<float> &depths,
                                          const std::vector<float> &vx,
                                          const std::vector<float> &vy) const
{
    outVx = outVy = 0.0f;
    if (vx.empty() || vy.empty())
        return false;
    const int idx = pickDisplayTriAt_(scenePt);
    if (idx < 0 || idx >= m_sceneTris.size() || idx >= static_cast<int>(tris_.size()))
        return false;
    // A cell the solver marks dry this frame carries no flow, even if its
    // vertices borrowed a velocity from a still-wet neighbor. Gate on the
    // cell's own mean depth so arrows never appear in a dry cell.
    const int cell = triCell_[size_t(idx)];
    if (cell < 0 || cell >= static_cast<int>(depths.size()) ||
        !std::isfinite(depths[size_t(cell)]) || depths[size_t(cell)] <= 0.0f ||
        depths[size_t(cell)] < float(dry_depth_))
        return false;

    const auto &t = m_sceneTris[idx];
    const auto &tri = tris_[idx];
    auto vget = [&](int k, const std::vector<float> &arr) -> double {
        const int vi = tri[k];
        return (vi >= 0 && size_t(vi) < arr.size()) ? double(arr[vi]) : 0.0;
    };
    // Barycentric weights — identical basis to depthAtCellInterp (a→w, b→v,
    // c→u) so the velocity field shares the depth field's interpolation.
    const double v0x = t.c.x() - t.a.x(), v0y = t.c.y() - t.a.y();
    const double v1x = t.b.x() - t.a.x(), v1y = t.b.y() - t.a.y();
    const double v2x = scenePt.x() - t.a.x(), v2y = scenePt.y() - t.a.y();
    const double d00 = v0x * v0x + v0y * v0y;
    const double d01 = v0x * v1x + v0y * v1y;
    const double d11 = v1x * v1x + v1y * v1y;
    const double d20 = v2x * v0x + v2y * v0y;
    const double d21 = v2x * v1x + v2y * v1y;
    const double denom = d00 * d11 - d01 * d01;
    double wA = 1.0, wB = 0.0, wC = 0.0;
    if (denom != 0.0) {
        const double u = (d11 * d20 - d01 * d21) / denom; // weight for c
        const double v = (d00 * d21 - d01 * d20) / denom; // weight for b
        wC = u;
        wB = v;
        wA = 1.0 - u - v;
    }
    outVx = float(wA * vget(0, vx) + wB * vget(1, vx) + wC * vget(2, vx));
    outVy = float(wA * vget(0, vy) + wB * vget(1, vy) + wC * vget(2, vy));
    return true;
}

QVector<double> SWMM2DResultsLayer::currentDepthSamples(bool includeDry) const
{
    std::vector<float> full;
    if (published_region_ && source_)
        source_->readDepthsAt(current_time_idx_, full);
    const auto &depths = published_region_ ? full : current_depths_;
    QVector<double> samples;
    samples.reserve(depths.size());
    for (float d : depths)
        if (std::isfinite(d) && (includeDry ? d >= 0 : d > 0))
            samples.push_back(d);
    return samples;
}

double SWMM2DResultsLayer::currentFrameMaxDepth() const
{
    const int generation = source_ ? source_->historyGeneration() : -1;
    if (frameMaxIndex_ == current_time_idx_ && frameMaxGeneration_ == generation &&
        frameMaxSource_ == source_.get())
        return frameMaxDepth_;
    std::vector<float> full;
    if (published_region_ && source_)
        source_->readDepthsAt(current_time_idx_, full);
    const auto &depths = published_region_ ? full : current_depths_;
    double wettest = 0.0;
    for (float d : depths)
        if (std::isfinite(d) && d > wettest)
            wettest = d;
    frameMaxDepth_ = wettest;
    frameMaxIndex_ = current_time_idx_;
    frameMaxGeneration_ = generation;
    frameMaxSource_ = source_.get();
    return wettest;
}

std::pair<double, double>
SWMM2DResultsLayer::depthFillRange(const OpenSWMM::Render::ScalarFillStyle *style,
                                   double dryDepth) const
{
    if (style && style->useCustomRange() && style->rangeMax() > style->rangeMin())
        return {style->rangeMin(), style->rangeMax()};
    if (style && style->scheme().rangeMode() == OpenSWMM::Render::RangeMode::PerFrameAutoStretch)
        return {dryDepth, currentFrameMaxDepth()};
    return {dryDepth, maxDepth()};
}

QVector<double> SWMM2DResultsLayer::depthClassificationSamples(
    const OpenSWMM::Render::ClassificationScheme &scheme) const
{
    using namespace OpenSWMM::Render;
    if (scheme.method() != BinMethod::Quantile && scheme.method() != BinMethod::NaturalBreaks &&
        scheme.method() != BinMethod::StdDev)
        return {};
    QVector<double> samples;
    auto append = [&](const auto &depths) {
        samples.reserve(depths.size());
        for (float d : depths)
            if (std::isfinite(d) && d > 0.0)
                samples.push_back(d);
    };
    if (scheme.rangeMode() == RangeMode::PerFrameAutoStretch)
        return currentDepthSamples();
    else
        append(maxDepthPerCell());
    return samples;
}

QVector<float> SWMM2DResultsLayer::maxDepthPerCell() const
{
    if (!source_ || cells_.empty() || source_->timeCount() <= 0)
        return {};
    const int nT = source_->timeCount();
    const int gen = source_->historyGeneration();
    if (cellMaxSource_ != source_.get() || cellMaxGeneration_ != gen ||
        cellMaxCache_.size() != cells_.size() || cellMaxFramesDone_ > nT - 1) {
        cellMaxCache_.assign(cells_.size(), 0.0f);
        cellMaxFramesDone_ = 0;
        cellMaxSource_ = source_.get();
        cellMaxGeneration_ = gen;
    }
    auto fold = [](auto &maxima, const std::vector<float> &depths) {
        for (size_t c = 0; c < depths.size(); ++c)
            if (std::isfinite(depths[c]))
                maxima[c] = std::max(maxima[c], depths[c]);
    };
    // Freeze completed frames only. The newest live frame can be replaced
    // with LOWER depths, so it must never contaminate the persistent maximum.
    std::vector<float> values;
    while (cellMaxFramesDone_ < nT - 1) {
        if (!source_->readDepthsAt(cellMaxFramesDone_, values) || values.size() != cells_.size())
            break;
        fold(cellMaxCache_, values);
        ++cellMaxFramesDone_;
    }
    QVector<float> out(cellMaxCache_.begin(), cellMaxCache_.end());
    if (source_->readDepthsAt(nT - 1, values) && values.size() == cells_.size())
        fold(out, values);
    return out;
}

std::vector<CellWaterGeometry::CornerDepths> SWMM2DResultsLayer::maxSurfaceDepths() const
{
    if (!source_ || cells_.empty() || source_->timeCount() <= 0)
        return {};
    const int count = source_->timeCount();
    resetEnvelopeIfStale_();
    if (async_surface_) {
        // Never fit on the caller's thread: fold what the worker has produced.
        advanceEnvelope_();
        auto out = surfaceMaxCache_;
        if (const auto *newest = newestSurface_(count - 1))
            foldSurfaceMaximum(*newest, out);
        return out;
    }
    std::vector<float> depths, flux;
    std::vector<CellWaterGeometry::Surface> surfaces(cells_.size());
    std::vector<CellWaterGeometry::CornerDepths> field;
    auto fold = [&](int frame, auto &maximum) {
        if (!source_->readDepthsAt(frame, depths) || depths.size() != cells_.size())
            return false;
        for (size_t c = 0; c < cells_.size(); ++c)
            surfaces[c] = surfaceForDepth(int(c), depths[c]);
        if (!source_->readEdgeFluxAt(frame, flux))
            flux.clear();
        const auto reconstructed = CellWaterGeometry::flowingCornerDepths(
            cellSplit_, surfaces, vx_, vy_, vz_, surfaceTopology_, depths, flux,
            waterVisibilityPolicy());
        CellWaterGeometry::smoothCornerDepths(cellSplit_, surfaces, vz_, surfaceTopology_, field,
                                              waterVisibilityPolicy(), reconstructed);
        for (size_t c = 0; c < field.size(); ++c)
            for (int k = 0; k < 4; ++k)
                if (std::isfinite(field[c][k]) &&
                    (!std::isfinite(maximum[c][k]) || field[c][k] > maximum[c][k]))
                    maximum[c][k] = field[c][k];
        return true;
    };
    // Reconstruct each actual frame BEFORE taking its temporal maximum.
    // Smoothing independently peaked cell volumes can put the envelope below
    // water that really occurred. Never freeze the replaceable newest frame.
    while (surfaceMaxFramesDone_ < count - 1) {
        if (!fold(surfaceMaxFramesDone_, surfaceMaxCache_))
            break;
        ++surfaceMaxFramesDone_;
    }
    auto out = surfaceMaxCache_;
    fold(count - 1, out);
    return out;
}

void SWMM2DResultsLayer::resetEnvelopeIfStale_() const
{
    const int count = source_->timeCount(), generation = source_->historyGeneration();
    if (surfaceMaxSource_ != source_.get() || surfaceMaxGeneration_ != generation ||
        surfaceMaxCache_.size() != cells_.size() || surfaceMaxFramesDone_ > count - 1) {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        surfaceMaxCache_.assign(cells_.size(), CellWaterGeometry::CornerDepths{nan, nan, nan, nan});
        surfaceMaxFramesDone_ = 0;
        surfaceMaxSource_ = source_.get();
        surfaceMaxGeneration_ = generation;
    }
}

// Freeze every completed frame the worker has already fitted, in order.
void SWMM2DResultsLayer::advanceEnvelope_() const
{
    const int count = source_->timeCount();
    while (surfaceMaxFramesDone_ < count - 1) {
        auto key = surfaceKey_(surfaceMaxFramesDone_);
        key.regionRev = 0;
        const auto hit = cachedSurface_(key);
        if (!hit)
            break;
        foldSurfaceMaximum(hit->smooth, surfaceMaxCache_);
        ++surfaceMaxFramesDone_;
    }
}

const std::vector<CellWaterGeometry::CornerDepths> *
SWMM2DResultsLayer::newestSurface_(int frame) const
{
    auto key = surfaceKey_(frame);
    key.regionRev = 0;
    if (!published_region_ && published_key_ == key)
        return &surfaceDepths_;
    if (envelope_newest_ && envelope_newest_->key == key)
        return &envelope_newest_->smooth;
    if (const auto hit = cachedSurface_(key))
        return &hit->smooth; // kept alive by the cache
    return nullptr;
}

bool SWMM2DResultsLayer::envelopeComplete() const
{
    if (!async_surface_ || !source_ || cells_.empty() || source_->timeCount() <= 0)
        return true;
    const int count = source_->timeCount();
    resetEnvelopeIfStale_();
    advanceEnvelope_();
    return surfaceMaxFramesDone_ >= count - 1 && newestSurface_(count - 1);
}

void SWMM2DResultsLayer::requestEnvelope()
{
    if (envelopeComplete()) {
        emit envelopeReady();
        return;
    }
    envelope_wanted_ = true;
    scheduleFit_();
}

// Next frame the envelope still needs, or null. Announces completion.
std::shared_ptr<SWMM2DResultsLayer::SurfaceJob> SWMM2DResultsLayer::nextEnvelopeJob_()
{
    if (!envelope_wanted_ || !source_ || cells_.empty() || cellSplit_.size() != cells_.size())
        return {};
    const int count = source_->timeCount();
    if (count <= 0)
        return {};
    resetEnvelopeIfStale_();
    advanceEnvelope_();
    int frame = surfaceMaxFramesDone_;
    if (frame >= count - 1) {
        if (newestSurface_(count - 1)) {
            envelope_wanted_ = false;
            emit envelopeReady();
            return {};
        }
        frame = count - 1;
    }
    auto job = std::make_shared<SurfaceJob>();
    job->key = surfaceKey_(frame);
    job->key.regionRev = 0;
    job->epoch = surface_epoch_;
    job->forEnvelope = true;
    job->policy = waterVisibilityPolicy();
    readSurfaceJob_(*job);
    return job;
}

QVector<float> SWMM2DResultsLayer::maxDepthPerVertex() const
{
    const auto maximum = maxSurfaceDepths();
    if (maximum.empty())
        return {};
    QVector<float> out(vz_.size(), 0.0f);
    for (size_t c = 0; c < cells_.size(); ++c)
        for (int k = 0; k < cellSplit_[c].vertexCount(); ++k) {
            const int v = cells_[c][k];
            if (v >= 0 && size_t(v) < vz_.size() && std::isfinite(maximum[c][k]))
                out[v] = std::max(out[v], float(std::max(0.0, maximum[c][k])));
        }
    return out;
}

float SWMM2DResultsLayer::maxDepthAtSceneInterp(const QPointF &p, const QVector<float> &) const
{
    const int tri = pickDisplayTriAt_(p);
    if (tri < 0)
        return 0;
    return float(std::max(0.0, signedDepthAtDisplayTriangle(tri, p, maxSurfaceDepths())));
}

void SWMM2DResultsLayer::highlightCells(const QSet<int> &triIdxSet)
{
    if (m_highlighted == triIdxSet)
        return;
    m_highlighted = triIdxSet;
    if (graphics_item_)
        graphics_item_->update();
    // The QGraphicsItem's own update() does NOT refresh the MapCanvas's cached
    // scene buffer — the canvas only re-renders on repaintRequested/invalidate.
    // Emit it so the highlight actually appears on screen.
    emit repaintRequested();
    emit highlightedCellsChanged();
}

void SWMM2DResultsLayer::clearHighlights()
{
    if (m_highlighted.isEmpty())
        return;
    m_highlighted.clear();
    if (graphics_item_)
        graphics_item_->update();
    emit repaintRequested();
    emit highlightedCellsChanged();
}

// ---------------------------------------------------------------------------
// Scene plumbing
// ---------------------------------------------------------------------------

// 3D 10M open (2026-12-22): one scene build, on the GUI thread (rebuildSceneGeometry_) or a worker
// (startSceneBuild_): its inputs, what the worker reads, and the products installScene_ moves in.
struct SWMM2DResultsLayer::SceneBuild {
    QString path;          ///< Worker: the saved run, read by a reader of its own.
    double invScale = 1.0; ///< resolveCoordinateScale_() at the launch.
    OGRCoordinateTransformation *transform = nullptr; ///< Model to canvas CRS; null passes through.
    bool ownsTransform = false;      ///< The worker's clone, destroyed with the build.
    bool hydraulicNeighbors = false; ///< source_->supportsHydraulicCells().
    /// D5-O3 (2026-12-24): spread over the pool; a live run's build keeps the engine's cores.
    bool parallel = false;
    bool tunePeak = false;        ///< setTuneToPeakOnOpen() at the launch.
    std::optional<PeakTune> tune; ///< The worker's peak scan, after the mesh read.
    /// D5-O1 (2026-12-23): set when setTopologyHandOver() asked at the launch; buildScene_ calls
    /// it with the 3D view's topology once its parts are built, before the rest of the build.
    std::function<void(std::shared_ptr<const openswmmvis::scene::MeshTopology>)> handOver;
    quint64 handOverRevision = 0; ///< The geometry revision the adoption gives.
    QFuture<void> gate;           ///< holdSceneBuildAtHandOverForTests() at the launch.
    bool readOk = false, haveEdgeGeom = false, built = false;
    std::vector<double> vx, vy, vz;
    std::vector<std::array<int, 4>> cells;
    std::vector<float> edgeLength, edgeNx, edgeNy;
    QRectF sceneBBox;
    MapExtent extent;
    QVector<QPointF> sceneVerts;
    std::vector<std::array<int, 3>> tris;
    std::vector<int> triCell, cellTri0;
    std::vector<VertexDepthReconstruct::CellSplit> cellSplit;
    CellWaterGeometry::SmoothTopology topology;
    std::vector<std::array<int, 4>> neighbors;
    QVector<SceneTri> sceneTris;
    std::vector<QPointF> centroids;
    QVector<SceneEdge> sceneEdges;
    float maxEdgeSlope = 0.0f;
    bool edgesFiled = false; // C-6 D1: sceneEdges filed (else the layer files them when asked)
    MeshSpatialGrid triGrid, pickGrid;

    SceneBuild() = default;
    SceneBuild(const SceneBuild &) = delete;
    SceneBuild &operator=(const SceneBuild &) = delete;
    ~SceneBuild()
    {
        if (ownsTransform)
            OGRCoordinateTransformation::DestroyCT(transform);
    }
};

void SWMM2DResultsLayer::clearSceneGeometry_()
{
    cancelSurfaceJobs_(); // the worker reads the geometry rebuilt below
    surface_region_.reset();
    published_region_.reset();
    analysis_surface_.reset();
    surfaceNeighbors_.clear();
    hydraulic_view_ = {};
    ++surface_region_revision_;
    m_sceneTris.clear();
    m_triGrid.clear(); // drop the stale index; every early-return path below
                       // leaves an empty grid so pickCellAt falls back safely.
    m_pickGrid.clear();
    tris_.clear();
    triCell_.clear();
    cellTri0_.clear();
    cellSplit_.clear();
    cellSurfaces_.clear();
    surfaceTopology_.edges.clear();
    surfaceDepths_.clear();
    surfaceMaxSource_ = nullptr;
    cellMaxSource_ = nullptr;
    cellCentroidScene_.clear();
    vvx_.clear();
    vvy_.clear();
    velocity_scratch_ = {};
    cell_velocities_.reset(); // S5e
    m_sceneEdges.clear();
    m_maxEdgeSlope = 0.0f;
    m_sceneEdgesFiled = true; // C-6 D1: none to file until a scene is installed
    m_sceneVerts.clear();
    m_sceneBBox = QRectF();

    // QSG-2D-1M — every scene-geometry rebuild is a new geometry revision,
    // including the early-return "now empty" outcomes below: the renderer
    // must notice the geometry went away too.
    ++m_geomRevision;
}

void SWMM2DResultsLayer::rebuildSceneGeometry_()
{
    clearSceneGeometry_();
    if (!source_)
        return;
    if (scene_build_pending_) { // 3D 10M open: a saved run's scene, (re)built on a worker
        startSceneBuild_();
        return;
    }

    // Cells first (per-face values live on them); the display fan is derived
    // below once the vertex ids are validated.
    if (!source_->readCells(vx_, vy_, vz_, cells_)) {
        return;
    }
    if (cells_.empty())
        return;
    // 3D 10M open (2026-12-22): one build for this path and the worker's (buildScene_); the inputs
    // go in and come back validated, or cleared, as the build leaves them.
    SceneBuild build;
    build.invScale = resolveCoordinateScale_();
    build.transform = m_transform;
    build.hydraulicNeighbors = source_->supportsHydraulicCells();
    build.parallel = !source_->isLive(); // D5-O3
    const auto swapInputs = [&] {
        vx_.swap(build.vx);
        vy_.swap(build.vy);
        vz_.swap(build.vz);
        cells_.swap(build.cells);
    };
    swapInputs();
    buildScene_(build);
    swapInputs();
    if (!build.built)
        return;
    installScene_(build);

    // Pull time-invariant edge geometry once per source swap. When the source
    // can't provide it (older engine without the bulk API, .h5 file without
    // the geometry datasets), the velocity overlay simply stays empty.
    edge_length_.clear();
    edge_nx_.clear();
    edge_ny_.clear();
    have_edge_geom_ = false;
    if (source_) {
        have_edge_geom_ = source_->readEdgeGeometry(edge_length_, edge_nx_, edge_ny_);
        if (!have_edge_geom_) {
            edge_length_.clear();
            edge_nx_.clear();
            edge_ny_.clear();
        }
    }
}

void SWMM2DResultsLayer::buildScene_(SceneBuild &build)
{
    if (build.cells.empty())
        return;
    if (build.vx.empty() || build.vy.size() != build.vx.size() ||
        build.vz.size() != build.vx.size()) {
        qWarning("[2D-render] invalid mesh geometry vector sizes "
                 "(x=%llu y=%llu z=%llu)",
                 static_cast<unsigned long long>(build.vx.size()),
                 static_cast<unsigned long long>(build.vy.size()),
                 static_cast<unsigned long long>(build.vz.size()));
        build.vx.clear();
        build.vy.clear();
        build.vz.clear();
        build.cells.clear();
        return;
    }

    const int nVerts = static_cast<int>(build.vx.size());
    const int normalizedStartIndex = normalizeOneBasedConnectivity(build.cells, nVerts);
    if (normalizedStartIndex != 0) {
        qWarning("[2D-render] normalized 1-based 2D cell connectivity "
                 "to zero-based vertex ids");
    }

    // Scene-space points, in three steps (issue #155):
    //
    //   1. meters → model-CRS linear unit. Every 2D source hands us SI meters
    //      because the solver runs in SI; the model CRS may be foot-based
    //      (EPSG:2249 & friends), in which case skipping this shrinks the
    //      results ~0.3048x toward the CRS origin while the .2dm-backed
    //      SWMM2DMeshLayer — which never leaves model units — sits correctly.
    //   2. model CRS → canvas CRS, batched through OGR exactly as
    //      SWMM2DMeshLayer::rebuildSceneGeometry does. m_transform is null
    //      when the two match, which CRSReproject treats as a pass-through.
    //   3. Y-flip, because the scene grows downward.
    //
    // Non-finite vertices are excluded from both bounds and pinned to (0,0),
    // but still occupy a slot so triangle indices stay valid.
    const double invScale = build.invScale;

    QVector<QPointF> scenePts;
    scenePts.reserve(nVerts);
    std::vector<char> validVerts(static_cast<size_t>(nVerts), 1);
    // Scene-space bounds (canvas CRS, Y-flipped) → m_sceneBBox.
    double minX = std::numeric_limits<double>::max();
    double maxX = std::numeric_limits<double>::lowest();
    double minY = std::numeric_limits<double>::max();
    double maxY = std::numeric_limits<double>::lowest();
    // Layer-CRS bounds (model units, NOT flipped) → setExtent. MapCanvas
    // reprojects layer->extent() into the canvas CRS itself
    // (MapCanvas::layerExtentInCanvasCRS), so handing it scene coordinates
    // would transform them a second time — SWMM2DMeshLayer likewise keeps its
    // extent in model coordinates.
    double lMinX = std::numeric_limits<double>::max();
    double lMaxX = std::numeric_limits<double>::lowest();
    double lMinY = std::numeric_limits<double>::max();
    double lMaxY = std::numeric_limits<double>::lowest();
    int badVerts = 0;
    bool haveValidVertex = false;

    std::vector<double> bx(static_cast<size_t>(nVerts));
    std::vector<double> by(static_cast<size_t>(nVerts));
    for (int i = 0; i < nVerts; ++i) {
        if (!std::isfinite(build.vx[i]) || !std::isfinite(build.vy[i]) ||
            !std::isfinite(build.vz[i])) {
            validVerts[size_t(i)] = 0;
            ++badVerts;
            // Reprojecting garbage can throw OGR errors, so feed the transform
            // a benign in-domain point; the slot is discarded below anyway.
            bx[size_t(i)] = 0.0;
            by[size_t(i)] = 0.0;
            continue;
        }
        const double mx = build.vx[i] * invScale;
        const double my = build.vy[i] * invScale;
        bx[size_t(i)] = mx;
        by[size_t(i)] = my;
        if (mx < lMinX)
            lMinX = mx;
        if (mx > lMaxX)
            lMaxX = mx;
        if (my < lMinY)
            lMinY = my;
        if (my > lMaxY)
            lMaxY = my;
    }
    CRSReproject::transformPointsInPlace(build.transform, bx.data(), by.data(), nVerts);

    for (int i = 0; i < nVerts; ++i) {
        double sx = bx[size_t(i)];
        double sy = -by[size_t(i)];
        if (!validVerts[size_t(i)])
            sx = sy = 0.0;
        scenePts.append(QPointF(sx, sy));
        if (!validVerts[size_t(i)])
            continue;
        haveValidVertex = true;
        if (sx < minX)
            minX = sx;
        if (sx > maxX)
            maxX = sx;
        if (sy < minY)
            minY = sy;
        if (sy > maxY)
            maxY = sy;
    }
    if (!haveValidVertex) {
        qWarning("[2D-render] 2D mesh has no finite vertices; results layer "
                 "geometry was not built");
        build.vx.clear();
        build.vy.clear();
        build.vz.clear();
        build.cells.clear();
        return;
    }
    if (badVerts > 0) {
        qWarning("[2D-render] ignored %d non-finite 2D mesh vertex/vertices", badVerts);
    }
    build.sceneBBox = QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
    build.extent = MapExtent(lMinX, lMinY, lMaxX, lMaxY); // layer CRS, not scene
    // QSG-2D-1M — shared-vertex cache for the renderer. If any source
    // vertex was non-finite, leave this empty so indexed fill/unique-marker
    // paths fall back to the validated per-triangle buffers below.
    build.sceneVerts = (badVerts == 0) ? scenePts : QVector<QPointF>();

    // Invalidate cells that touch a non-finite vertex before the split so
    // cellGeom never orders NaN elevations; their fan slots become {-1,-1,-1}.
    {
        for (auto &cell : build.cells) {
            const int nv = cellVertexCount(cell);
            bool ok = cellIndicesInRange(cell, nVerts);
            for (int k = 0; ok && k < nv; ++k)
                if (!validVerts[size_t(cell[k])])
                    ok = false;
            if (!ok)
                cell[0] = cell[1] = cell[2] = -1; // v3 kept: slot count preserved
        }
    }

    // Display fan (one sub-triangle per triangle cell, two per quad on the
    // engine's VFR diagonal) + fan→cell / cell→fan maps + the per-cell split
    // the vertex reconstruction consumes. Mixed meshes render, hit-test and
    // contour on this fan; every per-face value is looked up through triCell_.
    buildDisplayFan(build.vx, build.vy, build.vz, build.cells, build.tris, build.triCell,
                    build.cellTri0, &build.cellSplit, build.parallel);

    // D5-O3 (2026-12-24): the blocks below spread over the pool. The smooth topology and the
    // neighbors read only the cells' splits, so they build beside the rest; smoothTopology() stays
    // one sort (the order it gives ties reaches the surface fits' sums).
    SideTask topology(build.parallel, [&build] {
        build.topology = CellWaterGeometry::smoothTopology(build.cellSplit);
        if (build.hydraulicNeighbors) {
            build.neighbors.assign(build.cells.size(), std::array<int, 4>{-1, -1, -1, -1});
            for (const auto &edge : build.topology.edges) {
                auto connect = [&](int a, int b, int other) {
                    const int cell = a / 4, nv = build.cellSplit[size_t(cell)].vertexCount();
                    const int start = (a % 4 + 1) % nv == b % 4 ? a % 4 : b % 4;
                    build.neighbors[size_t(cell)][start] = other / 4;
                };
                connect(edge.a0, edge.b0, edge.a1);
                connect(edge.a1, edge.b1, edge.a0);
            }
        }
    });
    // Read by several threads from here on: const, so never detached from build.sceneVerts.
    const QVector<QPointF> &points = scenePts;

    // Issue 3 — deduplicated wireframe edge set (each undirected edge stored
    // once). Mirrors SWMM2DMeshLayer::rebuildSceneGeometry's pushEdge so the
    // results wireframe matches the mesh layer and no shared edge is stroked
    // twice; double-stroking the translucent edge color darkened the overlay.
    // C-6 D1 (2026-12-24): the layer files them when first asked (sceneEdges()), from its scene
    // vertices; only a scene without them (a vertex not finite) has them filed here.
    // D5-O1 (2026-12-23): asked, the same walk files the 3D view's edges and their index (as
    // scene::meshTopology() files them from the adopted layer), for the hand-over below.
    // D5-O3: one walk (its order is the rule), beside the scene triangles.
    const bool handingOver = build.handOver && badVerts == 0;
    std::vector<std::array<int, 2>> handOverEdges;
    openswmmvis::scene::MeshEdgeIndex handOverIndex;
    SideTask edges(build.parallel, [&] {
        if (badVerts > 0) {
            fileWireframe(build.cells, points, build.vx, build.vy, build.vz, build.sceneEdges,
                          build.maxEdgeSlope);
            build.edgesFiled = true;
            return;
        }
        if (!handingOver)
            return;
        // The walk's rule (fileWireframe()): each edge once, kept by its first writer in that
        // writer's direction, round each cell's boundary.
        openswmmvis::scene::EdgeWalk walk(nVerts);
        const auto forEachSide = [&](const auto &side) {
            for (const auto &cell : build.cells) {
                const int nv = cellVertexCount(cell);
                for (int k = 0; k < nv; ++k) {
                    const int a = cell[k];
                    const int b = cell[(k + 1) % nv];
                    if (a >= 0 && b >= 0 && a < nVerts && b < nVerts)
                        side(a, b);
                }
            }
        };
        forEachSide([&](int a, int b) { walk.count(a, b); });
        forEachSide([&](int a, int b) {
            if (walk.add(a, b, quint32(handOverEdges.size())))
                handOverEdges.push_back({a, b});
        });
        handOverEdges.shrink_to_fit(); // C-6 M1: the 3D view keeps it; a grown one is up to 2x
        handOverIndex = walk.finish();
    });

    // C-6 M1 (2026-12-24): reserved first, a resize of an empty QVector rounds up to a power of two.
    build.sceneTris.reserve(static_cast<int>(build.tris.size()));
    build.sceneTris.resize(static_cast<int>(build.tris.size()));
    SceneTri *const sceneTris = build.sceneTris.data();
    std::atomic<int> badTris{0};
    forBlocksHere(build.tris.size(), build.parallel, [&](size_t first, size_t last) {
        int bad = 0;
        for (size_t i = first; i < last; ++i) {
            SceneTri &st = sceneTris[i];
            st.depth = 0.0f;
            st.vx = st.vy = st.vmag = 0.0f;

            const auto &tri = build.tris[i];
            if (!triIndicesInRange(tri, nVerts)) {
                build.tris[i] = {-1, -1, -1};
                st.a = st.b = st.c = QPointF();
                ++bad;
                continue;
            }

            st.a = points[tri[0]];
            st.b = points[tri[1]];
            st.c = points[tri[2]];
            if (!(std::abs(twiceSignedArea(st.a, st.b, st.c)) > 1e-18)) {
                build.tris[i] = {-1, -1, -1};
                st.a = st.b = st.c = QPointF();
                ++bad;
                continue;
            }
        }
        badTris += bad;
    });
    if (badTris > 0) {
        qWarning("[2D-render] collapsed %d invalid 2D mesh triangle(s); "
                 "depth contours will skip them",
                 badTris.load());
    }
    edges.join();

    // 3D 10M open (D5-O1, 2026-12-23): the 3D view's topology, as scene::meshTopology() reads it
    // from the adopted layer (the scene vertices, the beds, the display triangles with the
    // degenerate ones collapsed above, the cells, the wireframe's edges), handed over now: the
    // view's locator builds while the rest of this build runs. None when a vertex is not finite
    // (the layer keeps no scene vertices then, and the view shows no mesh).
    if (handingOver) {
        auto topology = std::make_shared<openswmmvis::scene::MeshTopology>();
        topology->scene = build.sceneVerts;
        topology->bed = build.vz;
        topology->triangles = build.tris;
        topology->triangleCell = build.triCell;
        topology->cellTriangle0 = build.cellTri0;
        topology->edges = std::move(handOverEdges);
        topology->edgeIndex = std::move(handOverIndex);
        topology->cells = build.cells;
        topology->cellCount = static_cast<int>(build.cells.size());
        topology->geomRevision = build.handOverRevision;
        build.handOver(std::move(topology));
    }
    if (build.gate.isValid()) // tests only
        build.gate.waitForFinished();

    // Per-CELL scene centroid (area centroid of the fan — for a triangle the
    // vertex mean, for a quad the area-weighted mean of its two sub-triangles)
    // for the rect/lasso picks, which answer in cell indices.
    const QVector<SceneTri> &builtTris = build.sceneTris; // const: read by several threads
    build.centroids.assign(build.cells.size(), QPointF());
    forBlocksHere(build.cells.size(), build.parallel, [&](size_t first, size_t last) {
        for (size_t c = first; c < last; ++c) {
            const int t0 = build.cellTri0[c], t1 = build.cellTri0[c + 1];
            double sx = 0.0, sy = 0.0, sa = 0.0;
            for (int t = t0; t < t1; ++t) {
                const SceneTri &st = builtTris[t];
                if (!triIndicesInRange(build.tris[size_t(t)], nVerts))
                    continue;
                const double a = std::abs(twiceSignedArea(st.a, st.b, st.c));
                const QPointF centroid = st.centroid();
                sx += a * centroid.x();
                sy += a * centroid.y();
                sa += a;
            }
            if (t1 - t0 == 1)
                build.centroids[c] = builtTris[t0].centroid();
            else if (sa > 0.0)
                build.centroids[c] = QPointF(sx / sa, sy / sa);
        }
    });

    // Build the point-location index over the triangle bboxes (parallel to
    // m_sceneTris) so pickCellAt — and the profile depth sampling that rides on
    // it — is O(cell) instead of O(n).
    QVector<QRectF> triBBoxes(build.sceneTris.size());
    QRectF *const boxes = triBBoxes.data();
    forBlocksHere(size_t(builtTris.size()), build.parallel, [&](size_t first, size_t last) {
        for (size_t i = first; i < last; ++i) {
            const SceneTri &t = builtTris[qsizetype(i)];
            if (!triIndicesInRange(build.tris[i], nVerts) ||
                !(std::abs(twiceSignedArea(t.a, t.b, t.c)) > 1e-18)) {
                boxes[i] = QRectF(0.0, 0.0, -1.0, -1.0); // a negative size: both grids skip it
                continue;
            }
            const double bMinX = std::min({t.a.x(), t.b.x(), t.c.x()});
            const double bMaxX = std::max({t.a.x(), t.b.x(), t.c.x()});
            const double bMinY = std::min({t.a.y(), t.b.y(), t.c.y()});
            const double bMaxY = std::max({t.a.y(), t.b.y(), t.c.y()});
            boxes[i] = QRectF(QPointF(bMinX, bMinY), QPointF(bMaxX, bMaxY));
        }
    });
    const QVector<QRectF> &builtBoxes = triBBoxes; // const: read by both grids at once
    SideTask pickGrid(build.parallel, [&] {
        build.pickGrid.rebuild(builtBoxes, 2.0); // point picks: a few dozen candidates a query
    });
    build.triGrid.rebuild(builtBoxes);
    pickGrid.join();
    topology.join();
    build.built = true;
}

void SWMM2DResultsLayer::installScene_(SceneBuild &build)
{
    m_sceneBBox = build.sceneBBox;
    setExtent(build.extent); // layer CRS, not scene
    m_sceneVerts = std::move(build.sceneVerts);
    tris_ = std::move(build.tris);
    triCell_ = std::move(build.triCell);
    cellTri0_ = std::move(build.cellTri0);
    cellSplit_ = std::move(build.cellSplit);
    surfaceTopology_ = std::move(build.topology);
    surfaceNeighbors_ = std::move(build.neighbors);
    cellFlowDepths_.clear();
    cellFlowMaxDepths_.clear();
    cellFlowFlags_.clear();
    m_sceneTris = std::move(build.sceneTris);
    scene_velocity_zero_ = false;
    cellCentroidScene_ = std::move(build.centroids);
    m_sceneEdges = std::move(build.sceneEdges);
    m_maxEdgeSlope = build.maxEdgeSlope;
    m_sceneEdgesFiled = build.edgesFiled;
    m_triGrid = std::move(build.triGrid);
    m_pickGrid = std::move(build.pickGrid);
    cellSurfaces_.resize(cells_.size());
}

const QVector<SWMM2DResultsLayer::SceneEdge> &SWMM2DResultsLayer::sceneEdges() const
{
    if (!m_sceneEdgesFiled) { // C-6 D1: from the installed scene, as its build would have
        fileWireframe(cells_, m_sceneVerts, vx_, vy_, vz_, m_sceneEdges, m_maxEdgeSlope);
        m_sceneEdgesFiled = true;
    }
    return m_sceneEdges;
}

float SWMM2DResultsLayer::maxEdgeSlope() const
{
    sceneEdges();
    return m_maxEdgeSlope;
}

void SWMM2DResultsLayer::readScene_(SceneBuild &build, openswmmvis::io::Mesh2DH5Reader &reader)
{
    build.readOk = reader.open(build.path) &&
                   reader.readMeshGeometry(build.vx, build.vy, build.vz) &&
                   reader.readCells(build.cells);
    if (!build.readOk)
        return;
    build.haveEdgeGeom = reader.readEdgeGeometry(build.edgeLength, build.edgeNx, build.edgeNy);
    if (!build.haveEdgeGeom) {
        build.edgeLength.clear();
        build.edgeNx.clear();
        build.edgeNy.clear();
    }
}

SWMM2DResultsLayer::PeakTune
SWMM2DResultsLayer::scanPeak_(int frames,
                              const std::function<bool(int, std::vector<float> &)> &readDepths)
{
    // Scan all frames to find (a) the peak-inundation frame to seek to and (b) the actual depth
    // range so the ramp can be tuned. setSource() defaults to the LAST frame, which for many
    // runs is fully drained.
    PeakTune tune;
    tune.frames = frames;
    // Histogram of WET cell depths over every frame, so the color
    // ramp can be anchored to a high percentile rather than the
    // absolute peak. Anchoring to the peak lets a few very deep
    // cells (a coupling spill, a pit, a pond) stretch the ramp so
    // far that the bulk of the inundation lands in the bottom few
    // percent of the palette and reads as dry ground. Fixed bins
    // keep this a single pass over the frames.
    constexpr int kBins = 10000;
    constexpr double kBinCap = 100.0; // depth units; deeper saturates
    std::vector<quint64> hist(kBins, 0);
    quint64 wetSamples = 0;
    std::vector<float> probe;
    for (int t = 0; t < frames; ++t) {
        if (!readDepths(t, probe))
            continue;
        if (probe.empty())
            continue;
        const float m = *std::max_element(probe.begin(), probe.end());
        if (m > tune.peakDepth) {
            tune.peakDepth = m;
            tune.peakFrame = t;
        }
        for (float d : probe) {
            if (!std::isfinite(d) || !(d > 1e-4f))
                continue;
            int b = int(double(d) / kBinCap * kBins);
            b = std::clamp(b, 0, kBins - 1);
            ++hist[size_t(b)];
            ++wetSamples;
        }
    }
    // 98th percentile of the wet distribution — trims the extreme
    // tail only, so genuinely deep water still reads deep. Never
    // exceeds the true peak, and falls back to it when the sample
    // is too small to be meaningful.
    tune.rampMax = tune.peakDepth;
    if (wetSamples > 0) {
        const quint64 target = quint64(double(wetSamples) * 0.98);
        quint64 cum = 0;
        for (int b = 0; b < kBins; ++b) {
            cum += hist[size_t(b)];
            if (cum >= target) {
                tune.rampMax = float(double(b + 1) * (kBinCap / kBins));
                break;
            }
        }
        tune.rampMax = std::min(tune.rampMax, tune.peakDepth);
        if (!(tune.rampMax > 0.0f))
            tune.rampMax = tune.peakDepth;
    }
    return tune;
}

void SWMM2DResultsLayer::startSceneBuild_()
{
    // Empty until the adoption, as after a source whose cells cannot be read.
    vx_.clear();
    vy_.clear();
    vz_.clear();
    cells_.clear();
    edge_length_.clear();
    edge_nx_.clear();
    edge_ny_.clear();
    have_edge_geom_ = false;
    const quint64 generation = ++scene_build_generation_;
    auto build = std::make_shared<SceneBuild>();
    build->path = source_->sourcePath();
    build->invScale = resolveCoordinateScale_();
    build->transform = m_transform ? m_transform->Clone() : nullptr; // the worker's own
    build->ownsTransform = true;
    build->hydraulicNeighbors = source_->supportsHydraulicCells();
    build->parallel = true; // D5-O3: a worker open is a saved run's
    build->tunePeak = tune_to_peak_;
    handed_over_topology_.reset();                // an earlier launch's
    build->handOverRevision = m_geomRevision + 1; // adoptSceneBuild_'s
    build->gate = std::exchange(scene_build_gate_, {});
    if (topology_hand_over_) {
        const QPointer<SWMM2DResultsLayer> owner(this);
        build->handOver =
            [owner, generation](std::shared_ptr<const openswmmvis::scene::MeshTopology> topology) {
                // Queued from the worker before the build ends, so before the adoption's.
                QMetaObject::invokeMethod(
                    qApp,
                    [owner, generation, topology = std::move(topology)]() mutable {
                        if (owner)
                            owner->takeHandedOverTopology_(generation, std::move(topology));
                    },
                    Qt::QueuedConnection);
            };
    }
    std::erase_if(scene_build_reads_, [](const auto &read) { return read.isFinished(); });
    // 3D 10M open (2026-12-23): after the mesh read the scene builds (no file reads) while the
    // reader scans the frames for the peak, as the GUI thread's scan once ran beside the build.
    // The read's future covers the scan, so a drop still waits for every file handle.
    auto read = QtConcurrent::run([build] {
        // A reader of its own (the surface fits read by path too): closed when this returns.
        openswmmvis::io::Mesh2DH5Reader reader;
        readScene_(*build, reader);
        if (!build->readOk)
            return QtFuture::makeReadyValueFuture(build);
        auto built = QtConcurrent::run([build] {
            buildScene_(*build);
            return build;
        });
        if (build->tunePeak)
            build->tune =
                scanPeak_(reader.timeCount(), [&reader](int t, std::vector<float> &depths) {
                    return reader.readDepthsAt(t, depths);
                });
        return built;
    });
    scene_build_reads_.push_back(QFuture<void>(read));
    auto *watcher = new QFutureWatcher<std::shared_ptr<SceneBuild>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation] {
        // result() rethrows what the worker threw (std::bad_alloc on a huge mesh).
        std::shared_ptr<SceneBuild> built;
        try {
            built = watcher->result();
        } catch (const std::exception &e) {
            qWarning("[2D-render] the 2D results scene build failed (%s)", e.what());
        }
        watcher->deleteLater();
        adoptSceneBuild_(built, generation);
    });
    watcher->setFuture(read.unwrap()); // the build, once the read and its scan are done
}

void SWMM2DResultsLayer::adoptSceneBuild_(const std::shared_ptr<SceneBuild> &build,
                                          quint64 generation)
{
    if (!scene_build_pending_ || generation != scene_build_generation_)
        return; // a newer launch, a new source or a close came first
    scene_build_pending_ = false;
    handed_over_topology_.reset(); // D5-O1: the 3D view holds its own reference
    std::erase_if(scene_build_reads_, [](const auto &read) { return read.isFinished(); });
    cancelSurfaceJobs_(); // a reader held on the empty layer ends before the scene arrives
    if (build && build->readOk) {
        vx_ = std::move(build->vx);
        vy_ = std::move(build->vy);
        vz_ = std::move(build->vz);
        cells_ = std::move(build->cells);
        open_tune_ = build->tune; // applied by finishSource_ below
        if (build->built) {
            installScene_(*build);
            edge_length_ = std::move(build->edgeLength);
            edge_nx_ = std::move(build->edgeNx);
            edge_ny_ = std::move(build->edgeNy);
            have_edge_geom_ = build->haveEdgeGeom;
        }
    }
    ++m_geomRevision; // from the empty layer to the scene: renderers rebuild
    m_scalarGeometryCache.clear();
    if (graphics_item_)
        graphics_item_->geometryChanged();
    if (arrows_item_)
        arrows_item_->geometryChanged();
    const QPointer<SWMM2DResultsLayer> owner(this);
    first_frame_on_worker_ = true;
    finishSource_(source_revision_, true, scene_build_envelope_);
    if (owner)
        first_frame_on_worker_ = false;
}

void SWMM2DResultsLayer::takeHandedOverTopology_(
    quint64 generation, std::shared_ptr<const openswmmvis::scene::MeshTopology> topology)
{
    if (!scene_build_pending_ || generation != scene_build_generation_)
        return; // a newer launch, a new source or a close came first
    handed_over_topology_ = std::move(topology);
    emit topologyHandedOver();
}

void SWMM2DResultsLayer::dropSceneBuild_()
{
    handed_over_topology_.reset();
    // A scene still building is dropped; every worker's file is closed before the caller goes on.
    if (scene_build_pending_) {
        scene_build_pending_ = false;
        ++scene_build_generation_;
        scene_build_frame_ = -1;
    }
    for (auto &read : scene_build_reads_)
        read.waitForFinished();
    scene_build_reads_.clear();
}

// The one reconstruction used by the synchronous path, the worker and the
// envelope: per-cell VFR surface, neighborhood fit, shared-corner projection.
void SWMM2DResultsLayer::fitSurfaceFields_(
    const std::vector<float> &depths, const std::vector<float> &flux,
    CellWaterGeometry::VisibilityPolicy policy, std::vector<CellWaterGeometry::Surface> &surfaces,
    std::vector<CellWaterGeometry::CornerDepths> &flow,
    std::vector<CellWaterGeometry::CornerDepths> &smooth,
    CellWaterGeometry::NeighborhoodFit::Workspace *workspace) const
{
    surfaces.resize(cells_.size());
    for (size_t c = 0; c < cells_.size(); ++c)
        surfaces[c] = CellWaterGeometry::reconstruct(cellSplit_[c], depths[c], vz_);
    flow = CellWaterGeometry::flowingCornerDepths(cellSplit_, surfaces, vx_, vy_, vz_,
                                                  surfaceTopology_, depths, flux, policy, nullptr,
                                                  workspace, std::move(flow));
    CellWaterGeometry::smoothCornerDepths(cellSplit_, surfaces, vz_, surfaceTopology_, smooth,
                                          policy, flow);
}

void SWMM2DResultsLayer::applyCurrentDepths_()
{
    ++frame_revision_;
    if (current_depths_.size() != cells_.size() || cellSplit_.size() != cells_.size())
        return;
    fitSurfaceFields_(current_depths_, current_flux_, waterVisibilityPolicy(), cellSurfaces_,
                      cellFlowDepths_, surfaceDepths_);
    std::vector<double>().swap(cellFlowMaxDepths_);
    std::vector<unsigned char>().swap(cellFlowFlags_);
    fillSceneCorners_();
}

void SWMM2DResultsLayer::fillSceneCorners_()
{
    std::vector<std::array<float, 3>> corners;
    double peak = 0;
    sceneCornersFor_(surfaceDepths_, corners, peak);
    installSceneCorners_(corners, peak);
}

void SWMM2DResultsLayer::sceneCornersFor_(
    const std::vector<CellWaterGeometry::CornerDepths> &smooth,
    std::vector<std::array<float, 3>> &corners, double &peak, bool parallel) const
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    corners.resize(tris_.size());
    // One peak per block, combined after: a maximum, so the result is scheduling-independent.
    std::vector<double> peaks((tris_.size() + 65535) / 65536 + 1, 0.);
    forBlocks(tris_.size(), parallel, [&](size_t first, size_t last) {
        double &blockPeak = peaks[first / 65536];
        for (size_t i = first; i < last; ++i) {
            const auto &ids = tris_[i];
            const int cell = triCell_[i];
            auto depth = [&](int v) {
                const auto &ids = cells_[size_t(cell)];
                const auto it = std::find(ids.begin(), ids.end(), v);
                return v >= 0 && it != ids.end() && size_t(cell) < smooth.size()
                           ? float(smooth[size_t(cell)][size_t(it - ids.begin())])
                           : nan;
            };
            auto &out = corners[i];
            out = {depth(ids[0]), depth(ids[1]), depth(ids[2])};
            for (float d : out)
                if (std::isfinite(d))
                    blockPeak = std::max(blockPeak, double(d));
        }
    });
    peak = *std::max_element(peaks.begin(), peaks.end());
}

void SWMM2DResultsLayer::installSceneCorners_(const std::vector<std::array<float, 3>> &corners,
                                              double peak, bool parallel)
{
    fast_scene_corners_.clear(); // a fast publish copies its corners again
    fast_values_.reset();        // S3: a fast publish brings its own
    writeSceneTriangleDepths_(corners, parallel);
    if (!max_depth_user_set_)
        max_depth_ = std::max(max_depth_, peak);
}

void SWMM2DResultsLayer::syncSceneTriangleDepths()
{
    if (scene_tri_depths_deferred_)
        writeSceneTriangleDepths_(fast_scene_corners_, !(source_ && source_->isLive()));
}

void SWMM2DResultsLayer::writeSceneTriangleDepths_(const std::vector<std::array<float, 3>> &corners,
                                                   bool parallel)
{
    const size_t count = std::min(size_t(m_sceneTris.size()), corners.size());
    scene_tri_depths_deferred_ = false;
    SceneTri *tris = m_sceneTris.data(); // detach once, before any block writes
    forBlocks(count, parallel, [&](size_t first, size_t last) {
        for (size_t i = first; i < last; ++i) {
            auto &t = tris[i];
            const auto &d = corners[i];
            t.depth = current_depths_[size_t(triCell_[i])];
            t.dv0 = d[0];
            t.dv1 = d[1];
            t.dv2 = d[2];
        }
    });
}

void SWMM2DResultsLayer::fastSurfaceFields_(SurfaceJob &job) const
{
    const size_t n = cells_.size();
    const auto &depths = job.depths;
    // Per-cell steps are independent; saved results use every core for them.
    const bool parallel = !job.live;
    job.surfaces.resize(n);
    std::vector<float> bed(n, 0.f); // cell-center fallback where vertex beds are unusable
    forBlocks(n, parallel, [&](size_t first, size_t last) {
        for (size_t c = first; c < last; ++c) {
            job.surfaces[c] = CellWaterGeometry::reconstruct(cellSplit_[c], depths[c], vz_);
            double sum = 0;
            int count = 0;
            for (int v : cells_[c])
                if (v >= 0 && size_t(v) < vz_.size() && std::isfinite(vz_[size_t(v)])) {
                    sum += vz_[size_t(v)];
                    ++count;
                }
            bed[c] = count ? float(sum / count) : 0.f;
        }
    });
    std::vector<float> stageSum, weight, vertexDepth;
    VertexDepthReconstruct::reconstructVertexSignedDepths(
        cellSplit_, depths, bed, vz_, float(std::max(dry_depth_, 1e-6)), stageSum, weight,
        vertexDepth);
    std::vector<CellWaterGeometry::CornerDepths>().swap(job.flow);
    // A vertex no wet cell's water reaches takes the highest stage of its shown cells
    // (negative depth), so the waterline falls inside them and every corner value is
    // shared by all cells at that vertex.
    std::vector<unsigned char> shown(n, 0);
    forBlocks(n, parallel, [&](size_t first, size_t last) {
        for (size_t c = first; c < last; ++c)
            shown[c] = CellWaterGeometry::visible(
                CellWaterGeometry::displayState(cellSplit_[c], job.surfaces[c], vz_, job.policy),
                job.policy);
    });
    // Serial: several cells write each waterline vertex (a maximum, so order-independent).
    for (size_t c = 0; c < n; ++c) {
        if (!shown[c])
            continue;
        for (size_t k = 0; k < 4 && cells_[c][k] >= 0; ++k) {
            const size_t v = size_t(cells_[c][k]);
            if (weight[v] > 0)
                continue;
            const float edge = float(job.surfaces[c].signedDepth(vz_[v]));
            vertexDepth[v] = weight[v] < 0 ? std::max(vertexDepth[v], edge) : edge;
            weight[v] = -1; // marks a waterline vertex, assigned once per frame
        }
    }
    job.smooth.resize(n);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    forBlocks(n, parallel, [&](size_t first, size_t last) {
        for (size_t c = first; c < last; ++c) {
            auto &corner = job.smooth[c];
            corner.fill(nan);
            if (!shown[c])
                continue;
            for (size_t k = 0; k < 4 && cells_[c][k] >= 0; ++k)
                corner[k] = double(vertexDepth[size_t(cells_[c][k])]);
        }
    });
    // S3: the values the 3D view uploads in place of the corners (fastSurfaceValues()); the
    // depths are copied, as the job's swap into the display on publish.
    auto values = std::make_shared<FastSurfaceValues>();
    values->cellDepth = depths;
    values->vertexDepth = std::move(vertexDepth);
    values->shown = std::move(shown);
    values->frame = job.key.frame;
    job.values = std::move(values);
}

void SWMM2DResultsLayer::applyCurrentFlux_(const std::vector<float> *savedVx,
                                        const std::vector<float> *savedVy)
{
    have_velocity_ = false;
    const int nCell = static_cast<int>(cells_.size());
    const int nTri = static_cast<int>(tris_.size());
    const std::size_t nSlots = std::size_t(mesh::edgeSlotCount(nCell));
    const bool haveFlux = have_edge_geom_ && current_flux_.size() == nSlots &&
                          edge_length_.size() == nSlots;
    std::vector<float> readVx, readVy;
    if (!savedVx && source_ && source_->hasStoredVelocity()) {
        if (source_->readFaceFieldAt("Mesh2_face_vx", current_time_idx_, readVx) &&
            source_->readFaceFieldAt("Mesh2_face_vy", current_time_idx_, readVy)) {
            savedVx = &readVx;
            savedVy = &readVy;
        }
    }
    const bool haveSavedVelocity = savedVx && savedVy && savedVx->size() == cells_.size() &&
                                   savedVy->size() == cells_.size();
    if (cells_.empty() || (!haveFlux && !haveSavedVelocity) ||
        static_cast<int>(current_depths_.size()) != nCell ||
        static_cast<int>(triCell_.size()) != nTri) {
        // No flux data this tick — wipe per-tri velocities so an old frame
        // doesn't ghost when the user scrubs into a flux-less region.
        if (scene_velocity_zero_)
            return; // nothing has written them since the last wipe
        for (auto &st : m_sceneTris) {
            st.vx = st.vy = st.vmag = 0.0f;
        }
        std::fill(vvx_.begin(), vvx_.end(), 0.0f); // V1 — drop stale vertex field
        std::fill(vvy_.begin(), vvy_.end(), 0.0f);
        scene_velocity_zero_ = true;
        cell_velocities_.reset(); // S5e
        return;
    }
    scene_velocity_zero_ = false;

    // Stored velocities carry the solver's chosen reconstruction (in particular
    // FULL_SWE cell momentum). Edge-based RT0 is the legacy-source fallback.
    const double dryEps = dry_depth_;

    float running_max = 0.0f;
    if (cell_velocities_ && cell_velocities_.use_count() == 1) { // S5e: no worker reads it
        velocity_scratch_[0].swap((*cell_velocities_)[0]);
        velocity_scratch_[1].swap((*cell_velocities_)[1]);
    }
    cell_velocities_.reset();
    auto &cellVx = velocity_scratch_[0];
    cellVx.assign(size_t(nCell), 0.0f);
    auto &cellVy = velocity_scratch_[1];
    cellVy.assign(size_t(nCell), 0.0f);
    auto &cellVm = velocity_scratch_[2];
    cellVm.assign(size_t(nCell), 0.0f);
    for (int c = 0; c < nCell; ++c) {
        const float depth = current_depths_[size_t(c)];
        if (!std::isfinite(depth) || depth <= 0 || depth < dryEps || !cellHasSurface(c))
            continue;

        double vx_model = 0.0, vy_model = 0.0;
        if (haveSavedVelocity) {
            // A present pair is authoritative. Nonfinite means unavailable,
            // not permission to resurrect the mean-depth flux reconstruction.
            vx_model = (*savedVx)[size_t(c)];
            vy_model = (*savedVy)[size_t(c)];
            if (!std::isfinite(vx_model) || !std::isfinite(vy_model))
                vx_model = vy_model = std::numeric_limits<double>::quiet_NaN();
        } else if (haveFlux) {
            if (!mesh::cellVelocity(c, cellVertexCount(cells_[size_t(c)]), current_flux_.data(),
                                edge_length_.data(), edge_nx_.data(), edge_ny_.data(), depth,
                                dryEps, vx_model, vy_model))
                continue;
        } else
            continue;

        // Scene-space velocity: vy is flipped so the arrow points the right
        // way after the rebuildSceneGeometry_() Y-flip on vertex coords.
        cellVx[size_t(c)] = static_cast<float>(vx_model);
        cellVy[size_t(c)] = static_cast<float>(-vy_model);
        cellVm[size_t(c)] =
            static_cast<float>(std::sqrt(vx_model * vx_model + vy_model * vy_model));
        if (cellVm[size_t(c)] > running_max)
            running_max = cellVm[size_t(c)];
    }
    for (int t = 0; t < nTri; ++t) {
        SceneTri &st = m_sceneTris[t];
        const size_t c = size_t(triCell_[size_t(t)]);
        st.vx = cellVx[c];
        st.vy = cellVy[c];
        st.vmag = cellVm[c];
    }

    have_velocity_ = (running_max > 0.0f);

    // Auto-grow the velocity ramp's upper bound (unless the user pinned it).
    if (!max_velocity_user_set_ && running_max > max_velocity_) {
        max_velocity_ = running_max;
    }

    // V1 (Issue 5) — reconstruct a per-VERTEX velocity field as the
    // depth-weighted average of incident wet-cell vectors, so velocityAtScene
    // (used by the grid-sampled glyph placement) varies smoothly across cell
    // boundaries instead of stepping at each cell. Depth weighting keeps thin,
    // transiently-wet cells from skewing the shoreline direction — the velocity
    // peer of the depth blend in applyCurrentDepths_.
    const int nVert = static_cast<int>(vx_.size());
    vvx_.assign(static_cast<size_t>(nVert), 0.0f);
    vvy_.assign(static_cast<size_t>(nVert), 0.0f);
    if (have_velocity_) {
        auto &wsum = velocity_scratch_[3];
        wsum.assign(static_cast<size_t>(nVert), 0.0f);
        for (int c = 0; c < nCell; ++c) {
            const float depth = current_depths_[size_t(c)];
            if (depth < dryEps || !cellHasSurface(c) || !std::isfinite(cellVm[size_t(c)]) ||
                cellVm[size_t(c)] <= 0.0f)
                continue;
            const auto &cell = cells_[size_t(c)];
            const int nv = cellVertexCount(cell);
            // Depth weight × 3/nv: the plan's 1/nv-per-incident-cell rule,
            // normalized so all-triangle meshes are unchanged (a quad's four
            // corners each get 3/4 of a triangle's vote).
            const float wgt = (nv == 3) ? depth : depth * 0.75f;
            for (int k = 0; k < nv; ++k) {
                const int vi = cell[k];
                if (vi < 0 || vi >= nVert)
                    continue;
                vvx_[vi] += cellVx[size_t(c)] * wgt;
                vvy_[vi] += cellVy[size_t(c)] * wgt;
                wsum[vi] += wgt;
            }
        }
        for (int v = 0; v < nVert; ++v)
            if (wsum[v] > 0.0f) {
                vvx_[v] /= wsum[v];
                vvy_[v] /= wsum[v];
            }
    }

    // Scalability S5e (2026-12-13): the cells' velocities the triangles carry, kept read-only for
    // the 3D water's levels (a worker reads them while the next frame computes its own).
    cell_velocities_ = std::make_shared<std::array<std::vector<float>, 2>>();
    (*cell_velocities_)[0].swap(cellVx);
    (*cell_velocities_)[1].swap(cellVy);
}

// ---------------------------------------------------------------------------
// OpenSWMMVisLayer interface
// ---------------------------------------------------------------------------

void SWMM2DResultsLayer::populateScene(QGraphicsScene *scene, const MapExtent & /*canvasExtent*/,
                                       const SpatialReferenceSystem * /*canvasSRS*/)
{
    if (!scene)
        return;
    if (graphics_item_) {
        scene->removeItem(graphics_item_);
        delete graphics_item_;
        graphics_item_ = nullptr;
    }
    if (arrows_item_) {
        scene->removeItem(arrows_item_);
        delete arrows_item_;
        arrows_item_ = nullptr;
    }
    graphics_item_ = new SWMM2DResultsGraphicsItem(this);
    scene->addItem(graphics_item_);
    arrows_item_ = new SWMM2DVelocityArrowsItem(this);
    scene->addItem(arrows_item_);
    graphics_item_->geometryChanged();
    arrows_item_->geometryChanged();
}

void SWMM2DResultsLayer::depopulateScene(QGraphicsScene *scene)
{
    // VS.1 — capture the vacated region before deletion so we can mark it
    // dirty afterward. Otherwise toggling this layer OFF removes the items
    // but leaves their pixels on screen until an unrelated repaint.
    QRectF dirty;
    if (graphics_item_) {
        dirty = dirty.united(graphics_item_->sceneBoundingRect());
        if (scene)
            scene->removeItem(graphics_item_);
        delete graphics_item_;
        graphics_item_ = nullptr;
    }
    if (arrows_item_) {
        dirty = dirty.united(arrows_item_->sceneBoundingRect());
        if (scene)
            scene->removeItem(arrows_item_);
        delete arrows_item_;
        arrows_item_ = nullptr;
    }
    if (scene) {
        if (dirty.isNull())
            scene->update();
        else
            scene->invalidate(dirty);
    }
}

void SWMM2DResultsLayer::refreshScene(QGraphicsScene *scene, const MapExtent &canvasExtent,
                                      const SpatialReferenceSystem *canvasSRS)
{
    if (!graphics_item_) {
        populateScene(scene, canvasExtent, canvasSRS);
        return;
    }
    graphics_item_->geometryChanged();
    if (arrows_item_)
        arrows_item_->geometryChanged();
}

void SWMM2DResultsLayer::setFallbackCoordinateScale(double metresPerModelUnit)
{
    if (!(metresPerModelUnit > 0.0) || !std::isfinite(metresPerModelUnit))
        return;
    if (qFuzzyCompare(m_fallbackMetresPerModelUnit, metresPerModelUnit))
        return;

    m_fallbackMetresPerModelUnit = metresPerModelUnit;
    m_warnedUndeclaredCrs = false; // a new fallback deserves a fresh notice

    if (source_) {
        rebuildSceneGeometry_();
        applyCurrentDepths_();
        applyCurrentFlux_();
        if (graphics_item_)
            graphics_item_->geometryChanged();
        if (arrows_item_)
            arrows_item_->geometryChanged();
        emit repaintRequested();
    }
}

double SWMM2DResultsLayer::resolveCoordinateScale_() const
{
    // Divisor that takes the source's SI meters back to the model CRS's own
    // linear unit, so the OGR transform is fed coordinates in the unit its
    // source CRS actually declares. Issue #155.
    if (source_) {
        const auto ref = source_->coordinateReference();
        if (ref.declared && ref.metresPerModelUnit > 0.0 && std::isfinite(ref.metresPerModelUnit)) {
            // Engine 6.0+ states the exact factor it applied, so this inverts
            // the conversion precisely — including the engine's international
            // foot, which is ~2 ppm off a US-survey-foot CRS's own unit.
            return 1.0 / ref.metresPerModelUnit;
        }
    }

    // Undeclared source: a pre-6.0 .2d.h5, or the live in-process engine
    // source, which has no metadata channel. The caller supplies the factor
    // via setFallbackCoordinateScale() because the authority is the engine's
    // own rule (FLOW_UNITS, suppressed by a `;; UNITS: SI (m)` mesh header) —
    // NOT the layer CRS's linear unit, which disagrees with the engine on
    // exactly the models where the mesh and CRS units differ.
    //
    // The default of 1.0 is deliberate: unset, this leaves the coordinates
    // untouched, which is what the layer did before #155 and keeps it in
    // agreement with SWMM2DMeshLayer rather than inventing a new offset.
    if (m_fallbackMetresPerModelUnit > 0.0 && !qFuzzyCompare(m_fallbackMetresPerModelUnit, 1.0) &&
        !m_warnedUndeclaredCrs) {
        m_warnedUndeclaredCrs = true;
        qWarning("[2D-render] %s: 2D result source declares no /crs variable; "
                 "assuming engine SI meters and dividing by %.10f m per model "
                 "unit. Re-run with OpenSWMM Engine 6.0+ for an exact, "
                 "self-describing factor.",
                 qUtf8Printable(name()), m_fallbackMetresPerModelUnit);
    }
    return 1.0 / m_fallbackMetresPerModelUnit;
}

void SWMM2DResultsLayer::onCanvasCRSChanged(const SpatialReferenceSystem *newCanvasSRS)
{
    // Undeclared model coordinates remain a pass-through on every canvas.
    // Attaching a view must not invalidate their prepared regional fields
    // and particle identities. Unit changes rebuild through their own setter.
    if (!srs() && !m_transform)
        return;
    // Same transform path as SWMM2DMeshLayer::onCanvasCRSChanged — without it
    // the results sat in model coordinates on a reprojected canvas while the
    // mesh layer moved, separating terrain from inundation. Issue #155.
    const bool hadTransform = m_transform != nullptr;
    OGRCoordinateTransformation::DestroyCT(m_transform);
    m_transform = nullptr;

    if (srs() && newCanvasSRS && srs()->ogrSpatialReference() &&
        newCanvasSRS->ogrSpatialReference() &&
        !srs()->ogrSpatialReference()->IsSame(newCanvasSRS->ogrSpatialReference())) {
        m_transform = OGRCreateCoordinateTransformation(srs()->ogrSpatialReference(),
                                                        newCanvasSRS->ogrSpatialReference());
    }

    // No transform before and none now (a canvas in the layer's own CRS, as MapCanvas::addLayer
    // gives it the model's): the geometry and the shown frame stand. Rebuilding them cost a 10 M
    // cell open 7.5-9.2 s on the GUI thread.
    if (!hadTransform && !m_transform)
        return;

    rebuildSceneGeometry_();
    // The rebuild drops the published surface: reload the shown frame (asking for it again loads
    // nothing), or the native flow streaks wait for a step for their field (3D globe viewer
    // P5.8c: the window's layer never got particles).
    if (source_ && current_time_idx_ >= 0) {
        loadFrame_(current_time_idx_);
        return;
    }
    applyCurrentDepths_();
    applyCurrentFlux_();
    if (graphics_item_)
        graphics_item_->geometryChanged();
    if (arrows_item_)
        arrows_item_->geometryChanged();
}

// ---------------------------------------------------------------------------
// Legend builder — graduated rows that mirror what paint() actually draws.
// ---------------------------------------------------------------------------

QList<OpenSWMM::Render::LegendSymbolItem> SWMM2DResultsLayer::sublayerLegendItems() const
{
    using OpenSWMM::Render::LegendSymbolItem;
    using OpenSWMM::Render::SymbolLayer;
    using OpenSWMM::Render::SymbolLayerKind;

    QList<LegendSymbolItem> out;

    const double dry = 0.0; // palette range is independent of film visibility
    const double mx = std::max(dry + 1e-6, max_depth_);

    // 2026-06-21 — the depth color ramp legend section was removed along with
    // the depth-ramp sublayer. Contour bands (below) now carry the depth
    // legend rows.

    // Direct-mesh depth fills (flat per-cell / Gouraud per-vertex) — each
    // contributes a header + its ramp rows when visible. The sublayers stamp
    // their own sublayerId, so legend right-click → Edit Style routes to the
    // matching panel tab.
    const auto appendFillSection = [&out, this](const OpenSWMM::Render::ISublayer *sub) {
        if (!sub || !sub->isVisible())
            return;
        LegendSymbolItem header;
        header.label = sub->displayName();
        header.sublayerId = sub->id();
        out.append(header);
        out.append(sub->legendSymbolItems());
    };
    appendFillSection(m_cellDepthFillSublayer);
    appendFillSection(m_smoothDepthFillSublayer);

    // Filled contour bands — the depth fill (default on). Single header row
    // + N band rows.
    if (filledContours()) {
        LegendSymbolItem header;
        header.label = tr("Depth (m)");
        header.sublayerId = m_contourBandSublayer ? m_contourBandSublayer->id() : QString();
        out.append(header);

        const OpenSWMM::Render::ContourBandStyle *bs =
            m_contourBandSublayer ? m_contourBandSublayer->bandStyle() : nullptr;
        const int alpha = std::clamp(int(std::lround(filledContoursOpacity() * 255.0)), 0, 255);
        const QString bandSubId = m_contourBandSublayer ? m_contourBandSublayer->id() : QString();

        if (bs) {
            // Slice US.2 — rows straight from the classification scheme so the
            // value labels follow the actual class edges (equal interval,
            // quantile, Jenks, …) and pick up per-class color overrides. The
            // swatch colors match colorForBand the renderer paints with.
            const auto items =
                bs->scheme().legendItems(dry, mx, depthClassificationSamples(bs->scheme()));
            for (LegendSymbolItem item : items) {
                item.sublayerId = bandSubId;
                item.symbol.opacity = filledContoursOpacity();
                out.append(item);
            }
        } else {
            double bandLo = dry, bandHi = mx;
            const int n = std::max(2, filledContoursLevels());
            for (int i = 0; i < n; ++i) {
                const double t = (i + 0.5) / n;
                int r = 0, g = 0, b = 0, a = 0;
                inundationColorRgba(bandLo + t * (bandHi - bandLo), bandLo, bandHi, r, g, b, a);
                QColor c(r, g, b);
                c.setAlpha(alpha);

                LegendSymbolItem item;
                const double lo = bandLo + double(i) / n * (bandHi - bandLo);
                const double hi = bandLo + double(i + 1) / n * (bandHi - bandLo);
                item.label = QStringLiteral("%1 – %2 m").arg(lo, 0, 'g', 3).arg(hi, 0, 'g', 3);
                item.sublayerId = bandSubId;
                item.range = {lo, hi};
                item.classKey = QString::number(i);
                SymbolLayer sl;
                sl.kind = SymbolLayerKind::SimpleFill;
                OpenSWMM::Render::SymbolProps::writeColor(sl.props, QStringLiteral("color"), c);
                item.symbol.layers.append(sl);
                out.append(item);
            }
        }
    }

    // Iso-line strokes — one row for the regular lines, plus an index-contour
    // row when emphasis is enabled.
    if (isolines()) {
        const OpenSWMM::Render::IsolineStyle *is =
            m_isolineSublayer ? m_isolineSublayer->isolineStyle() : nullptr;

        LegendSymbolItem item;
        if (is && is->levelMode() == OpenSWMM::Render::IsolineStyle::LevelMode::FixedInterval)
            item.label = tr("Depth isolines (every %1 m)").arg(is->levelInterval(), 0, 'g', 3);
        else
            item.label = tr("Depth isolines (%1 levels)").arg(isolinesLevels());
        item.sublayerId = m_isolineSublayer ? m_isolineSublayer->id() : QString();
        SymbolLayer sl;
        sl.kind = SymbolLayerKind::SimpleLine;
        OpenSWMM::Render::SymbolProps::writeColor(sl.props, QStringLiteral("color"),
                                                  isolinesColor());
        sl.props.insert(QStringLiteral("width"), isolinesWidth());
        item.symbol.layers.append(sl);
        out.append(item);

        if (is && is->indexEvery() >= 2) {
            LegendSymbolItem idx;
            idx.label = tr("Index contours (every %1th)").arg(is->indexEvery());
            idx.sublayerId = m_isolineSublayer->id();
            SymbolLayer isl;
            isl.kind = SymbolLayerKind::SimpleLine;
            OpenSWMM::Render::SymbolProps::writeColor(isl.props, QStringLiteral("color"),
                                                      isolinesColor());
            isl.props.insert(QStringLiteral("width"), is->indexWidthPx());
            idx.symbol.layers.append(isl);
            out.append(idx);
        }
    }

    // Velocity arrows — visible only when the feed has data. Delegates to
    // the sublayer so the rows match the painted color bands exactly.
    if (m_flowStreakSublayer->isVisible())
        out.append(m_flowStreakSublayer->legendSymbolItems());
    // The engine's own visibility: a velocity row legends its own arrows and
    // keeps the engine hidden (velocityVectorsVisible() reports the row).
    if ((m_velocityVectorSublayer ? m_velocityVectorSublayer->isVisible() : velocity_visible_) &&
        have_velocity_) {
        if (m_velocityVectorSublayer) {
            out.append(m_velocityVectorSublayer->legendSymbolItems());
        } else {
            LegendSymbolItem item;
            item.label = tr("Velocity (max %1 m/s)").arg(max_velocity_, 0, 'g', 3);
            SymbolLayer sl;
            sl.kind = SymbolLayerKind::SimpleMarker;
            sl.props.insert(QStringLiteral("shape"), QStringLiteral("arrow"));
            int r = 0, g = 0, b = 0;
            velocityColorRgb(max_velocity_, max_velocity_, r, g, b);
            OpenSWMM::Render::SymbolProps::writeColor(sl.props, QStringLiteral("color"),
                                                      QColor(r, g, b, 230));
            sl.props.insert(QStringLiteral("size"), 12.0);
            item.symbol.layers.append(sl);
            out.append(item);
        }
    }

    for (auto *sub : sublayers()) {
        if (auto *vector = qobject_cast<OpenSWMM::Render::ResultVectorSublayer *>(sub);
            vector && vector->isVisible() &&
            vector->vectorStyle()->arrows()) {
            double lo = 0, hi = 0;
            QString units;
            (void)resultVectorGeometry(vector, QRectF(), 1.0, &lo, &hi, &units,
                                       displayedVectorTime(vector));
            out.append(vector->legendSymbolItems(lo, hi, units));
            continue;
        }
        auto *scalar = qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(sub);
        if (!scalar || !scalar->isVisible())
            continue;
        // The depth passes above carry the depth row's legend; the row adds
        // only its cell value labels.
        const bool depthRow = scalar == depthResultSublayer();
        if (depthRow && !scalar->fillStyle()->cellLabels())
            continue;
        const auto *style = scalar->fillStyle();
        auto frame = qsgOwnsRendering() ? scalar->presentedFrame() : nullptr;
        if (!frame)
            frame = resultFrame(style->attribute(), currentTimeIndex(),
                                !depthRow && style->needsWholeRunRange());
        out.append(scalar->legendSymbolItems(*frame, depthRow));
    }

    return out;
}

// ---------------------------------------------------------------------------
// Slice U-6 — surface each sublayer's style bag as a subject for the
// unified LayerStyleDialog. Each sublayer goes into the "Sublayers"
// section so the dialog presents them as nested tabs (Mesh fill / Depth
// ramp / Contour bands / Isolines / Velocity arrows).
// ---------------------------------------------------------------------------

// ─── Slice B.5b — Rule Model mirror over 2D-results decoration state ──

// ---------------------------------------------------------------------------
// Slice DM.3 — IAttributeProvider
// ---------------------------------------------------------------------------
//
// 2D results carry per-cell `depth`, `head`, and a 2-component
// velocity field; `vmag` is the precomputed magnitude. The renderer
// panels (DepthColorRamp, ContourBand, Isoline, VelocityVector rules)
// theme one of these. Category arg ignored — the 2D layer has no
// SWMM-category concept; mesh attributes apply layer-wide.

QVector<OpenSWMM::Render::AttributeField>
SWMM2DResultsLayer::availableAttributes(OpenSWMMVis::SwmmCategory /*cat*/) const
{
    using OpenSWMM::Render::AttributeField;

    auto make = [](const char *name, const char *display, const char *unit) -> AttributeField {
        AttributeField f;
        f.name = QString::fromLatin1(name);
        f.displayName = QString::fromLatin1(display);
        f.type = QMetaType::Double;
        f.isDynamic = true;
        f.unit = QString::fromLatin1(unit);
        return f;
    };

    QVector<AttributeField> out;
    out.append(make("depth", "depth (m)", "m"));
    out.append(make("head", "head (m)", "m"));
    out.append(make("vmag", "velocity magnitude (m/s)", "m/s"));
    out.append(make("vx", "velocity x (m/s)", "m/s"));
    out.append(make("vy", "velocity y (m/s)", "m/s"));
    return out;
}

OpenSWMM::Render::RuleList *SWMM2DResultsLayer::ruleList()
{
    return const_cast<OpenSWMM::Render::RuleList *>(std::as_const(*this).ruleList());
}

const OpenSWMM::Render::RuleList *SWMM2DResultsLayer::ruleList() const
{
    if (!m_ruleList)
        buildRuleListLazy();
    // Whoever opens the rules (the Layer Styling dock, the style manager)
    // sees the live styles.
    for (const auto &binding : std::as_const(m_ruleBindings))
        OpenSWMM::Render::seedRuleFromStyle(*binding);
    return m_ruleList.get();
}

void SWMM2DResultsLayer::buildRuleListLazy() const
{
    using namespace OpenSWMM::Render;

    auto *self = const_cast<SWMM2DResultsLayer *>(this);
    m_ruleList = std::make_unique<RuleList>(self);

    // Six seed Rules covering the result-layer decoration set. Parallel to
    // SWMM2DMeshLayer's Rule List (Slice B.5b/Z.6a). The propagation
    // handlers below translate dialog edits on each Rule back to the
    // matching legacy sublayer style fields, which the existing paint
    // pipeline (depth ramp / contour bands / isolines / mesh edges / mesh
    // nodes) already reads each frame.
    struct Seed {
        const char *name;
        SymbolLayer (*build)();
    };
    const Seed seeds[] = {
        // No Hillshade rule: the results renderers draw no terrain (the mesh layer does).
        {"Depth color ramp", [] { return RasterColorRampSymbolLayerSpec{}.toSymbolLayer(); }},
        {"Contour bands",
         [] {
             ContourSymbolLayerSpec s;
             s.mode = ContourMode::Filled;
             return s.toSymbolLayer();
         }},
        {"Contour lines",
         [] {
             ContourSymbolLayerSpec s;
             s.mode = ContourMode::Lines;
             return s.toSymbolLayer();
         }},
        {"Mesh edges", [] { return MeshEdgeSymbolLayerSpec{}.toSymbolLayer(); }},
        {"Mesh nodes", [] { return MeshNodeSymbolLayerSpec{}.toSymbolLayer(); }},
        // Slice AN.3 — the velocity row's arrows (below).
        {"Velocity vectors", [] { return VelocityVectorSymbolLayerSpec{}.toSymbolLayer(); }},
    };

    QVector<Rule *> ruleHandles;
    ruleHandles.reserve(int(sizeof(seeds) / sizeof(*seeds)));
    for (const Seed &s : seeds) {
        auto single = std::make_unique<SingleSymbolRenderer>();
        SymbolStyle style = single->symbol();
        style.layers.clear();
        style.layers.append(s.build());
        single->setSymbol(style);
        Rule *r = m_ruleList->append(
            std::make_unique<Rule>(QString::fromLatin1(s.name), std::move(single)));
        ruleHandles.append(r);
    }

    // ── Rule ↔ live style (render/rulestylesync.h) ──────────────────────
    //
    // Each rule mirrors the style the renderers draw. ruleList() reseeds the
    // rules from the live styles, and an edit in the Layer Styling dock writes
    // back only the props it changed, so editing one field never resets the
    // others. Renderer swaps (graduated / categorized) write nothing.
    using Props = QVariantMap;
    using Writer = std::function<void(const QString &, const QVariant &)>;
    using Resolve = std::function<ISublayer *()>;
    const auto bind = [this, self, &ruleHandles, &seeds](int index, SymbolLayerKind kind,
                                                        Resolve sublayer,
                                                        std::function<Props()> read,
                                                        Writer write) {
        auto b = std::make_shared<RuleStyleBinding>();
        b->rule = ruleHandles[index];
        b->name = ruleHandles[index]->name();
        b->kind = kind;
        b->defaults = seeds[index].build;
        b->read = std::move(read);
        b->write = std::move(write);
        b->readOpacity = [sublayer] {
            auto *s = sublayer();
            return s ? s->opacity() : 1.0;
        };
        b->writeOpacity = [sublayer](qreal o) {
            if (auto *s = sublayer())
                s->setOpacity(o);
        };
        QObject::connect(ruleHandles[index], &Rule::rendererReplaced, self,
                         [b] { applyRuleEdit(*b); });
        m_ruleBindings.append(b);
        return b;
    };
    // The dock's color pickers mean "none" by a fully transparent color.
    const auto optionalColor = [](const QColor &c) { return c.isValid() ? c : QColor(0, 0, 0, 0); };
    const auto fromOptional = [](const QVariant &v) {
        const QColor c = v.value<QColor>();
        return c.isValid() && c.alpha() > 0 ? c : QColor();
    };

    // ── Depth color ramp: the depth fill being drawn (smooth or flat) ───
    const auto depthSmooth = [self] {
        const auto *depth = self->depthResultSublayer();
        return depth && depth->fillStyle()->smoothFill();
    };
    const Resolve depthFill = [self, depthSmooth]() -> ISublayer * {
        if (depthSmooth())
            return self->m_smoothDepthFillSublayer;
        return self->m_cellDepthFillSublayer;
    };
    const auto depthFillStyle = [self, depthSmooth]() -> ScalarFillStyle * {
        if (depthSmooth())
            return self->m_smoothDepthFillSublayer ? self->m_smoothDepthFillSublayer->fillStyle()
                                                   : nullptr;
        return self->m_cellDepthFillSublayer ? self->m_cellDepthFillSublayer->fillStyle() : nullptr;
    };
    bind(0, SymbolLayerKind::RasterColorRamp, depthFill,
         [depthFillStyle, optionalColor] {
             const auto *st = depthFillStyle();
             if (!st)
                 return Props{};
             const auto &sc = st->scheme();
             return Props{{QStringLiteral("lowColor"), st->lowColor()},
                          {QStringLiteral("highColor"), st->highColor()},
                          {QStringLiteral("minValue"), st->rangeMin()},
                          {QStringLiteral("maxValue"), st->rangeMax()},
                          {QStringLiteral("useLogScale"), sc.logScale()},
                          {QStringLiteral("belowMinColor"), optionalColor(sc.belowColor())},
                          {QStringLiteral("aboveMaxColor"), optionalColor(sc.aboveColor())}};
         },
         [depthFillStyle, fromOptional](const QString &key, const QVariant &v) {
             auto *st = depthFillStyle();
             if (!st)
                 return;
             if (key == QLatin1String("useLogScale") || key == QLatin1String("belowMinColor") ||
                 key == QLatin1String("aboveMaxColor")) {
                 auto sc = st->scheme();
                 if (key == QLatin1String("useLogScale"))
                     sc.setLogScale(v.toBool());
                 else if (key == QLatin1String("belowMinColor"))
                     sc.setBelowColor(fromOptional(v));
                 else
                     sc.setAboveColor(fromOptional(v));
                 st->setScheme(sc);
             } else if (key == QLatin1String("lowColor") || key == QLatin1String("highColor")) {
                 // Picked colors replace a named ramp: the two-color gradient.
                 st->setColorRampName(QString());
                 key == QLatin1String("lowColor") ? st->setLowColor(v.value<QColor>())
                                                  : st->setHighColor(v.value<QColor>());
             } else if (key == QLatin1String("minValue") || key == QLatin1String("maxValue")) {
                 st->setUseCustomRange(true);
                 key == QLatin1String("minValue") ? st->setRangeMin(v.toDouble())
                                                  : st->setRangeMax(v.toDouble());
             }
         })
        ->ignored = {{QStringLiteral("attribute"), tr("This fill always shows water depth.")}};

    // ── Contour bands and lines: the depth row's passes ─────────────────
    bind(1, SymbolLayerKind::Contour,
         [self]() -> ISublayer * { return self->m_contourBandSublayer; },
         [self] { return contourBandProps(*self->m_contourBandSublayer->bandStyle()); },
         [self](const QString &key, const QVariant &v) {
             writeContourBandProp(self->m_contourBandSublayer->bandStyle(), key, v);
         })
        ->ignored = {{QStringLiteral("attribute"), tr("The bands contour water depth.")}};
    bind(2, SymbolLayerKind::Contour, [self]() -> ISublayer * { return self->m_isolineSublayer; },
         [self] { return isolineProps(*self->m_isolineSublayer->isolineStyle()); },
         [self](const QString &key, const QVariant &v) {
             writeIsolineProp(self->m_isolineSublayer->isolineStyle(), key, v);
         })
        ->ignored = {{QStringLiteral("attribute"), tr("The contour lines follow water depth.")}};

    // ── Mesh edges (slope emphasis included) ────────────────────────────
    bind(3, SymbolLayerKind::MeshEdge, [self]() -> ISublayer * { return self->m_meshEdgeSublayer; },
         [self] { return meshEdgeProps(*self->m_meshEdgeSublayer->edgeStyle()); },
         [self](const QString &key, const QVariant &v) {
             writeMeshEdgeProp(self->m_meshEdgeSublayer->edgeStyle(), key, v);
         });

    // ── Mesh nodes ──────────────────────────────────────────────────────
    bind(4, SymbolLayerKind::MeshNode, [self]() -> ISublayer * { return self->m_meshNodeSublayer; },
         [self] { return meshNodeProps(*self->m_meshNodeSublayer->nodeStyle()); },
         [self](const QString &key, const QVariant &v) {
             writeMeshNodeProp(self->m_meshNodeSublayer->nodeStyle(), key, v);
         });
    {
        const QString why = tr("Results carry no coupled vertices; the mesh layer's Coupled "
                               "Vertices row draws them.");
        m_ruleBindings.last()->ignored = {{QStringLiteral("highlightTagged"), why},
                                          {QStringLiteral("taggedColor"), why},
                                          {QStringLiteral("taggedSizePx"), why}};
    }

    // ── Velocity vectors: the velocity row's arrows (its ResultVectorStyle).
    //    A picked color means one color for every arrow, and a picked
    //    scale a fixed px per m/s, so each switches its mode to take effect.
    const auto velocityStyle = [self]() -> ResultVectorStyle * {
        auto *row = self->velocityResultSublayer();
        return row ? row->vectorStyle() : nullptr;
    };
    bind(5, SymbolLayerKind::VectorGlyph,
         [self]() -> ISublayer * { return self->velocityResultSublayer(); },
         [velocityStyle] {
             const auto *st = velocityStyle();
             if (!st)
                 return Props{};
             return Props{{QStringLiteral("color"), st->color()},
                          {QStringLiteral("glyphLengthScalePxPerMps"), st->scalePxPerUnit()},
                          {QStringLiteral("glyphLengthMinPx"), st->minLengthPx()},
                          {QStringLiteral("glyphLengthMaxPx"), st->maxLengthPx()},
                          {QStringLiteral("glyphSpacingPx"), st->spacingPx()},
                          {QStringLiteral("headSizePx"), st->headSizePx()},
                          {QStringLiteral("dryDepthCutoff"), st->dryDepthCutoff()}};
         },
         [velocityStyle](const QString &key, const QVariant &v) {
             auto *st = velocityStyle();
             if (!st)
                 return;
             if (key == QLatin1String("color")) {
                 st->setColor(v.value<QColor>());
                 st->setColorMode(ResultVectorStyle::ColorMode::Constant);
             } else if (key == QLatin1String("glyphLengthScalePxPerMps")) {
                 st->setScalePxPerUnit(v.toDouble());
                 st->setSizeMode(ResultVectorStyle::SizeMode::FixedScale);
             } else if (key == QLatin1String("glyphLengthMinPx"))
                 st->setMinLengthPx(v.toDouble());
             else if (key == QLatin1String("glyphLengthMaxPx"))
                 st->setMaxLengthPx(v.toDouble());
             else if (key == QLatin1String("glyphSpacingPx"))
                 st->setSpacingPx(v.toDouble());
             else if (key == QLatin1String("headSizePx"))
                 st->setHeadSizePx(v.toDouble());
             else if (key == QLatin1String("dryDepthCutoff"))
                 st->setDryDepthCutoff(v.toDouble());
         });

    // Style Manager → Apply replaces every rule: bind the loaded ones by name.
    QObject::connect(m_ruleList.get(), &RuleList::ruleListChanged, self, [self] {
        rebindRuleBindings(self->m_ruleList.get(), self->m_ruleBindings, self);
    });
}

std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>>
SWMM2DResultsLayer::styleSubjects()
{
    using openswmmvis::ui::ILayerStyleSubject;
    using openswmmvis::ui::LayerStyleSubject;

    std::vector<std::unique_ptr<ILayerStyleSubject>> out;

    auto add = [&](OpenSWMM::Render::ISublayer *sub, const QString &section) {
        if (!sub || !sub->style())
            return;
        out.push_back(std::make_unique<LayerStyleSubject>(sub->displayName(), sub->style(),
                                                          sub->id(), section));
    };

    const QString sect = QStringLiteral("Sublayers");
    add(m_meshFillSublayer, sect);
    add(m_meshEdgeSublayer, sect);
    add(m_meshNodeSublayer, sect);
    add(m_cellDepthFillSublayer, sect);
    add(m_smoothDepthFillSublayer, sect);
    add(m_contourBandSublayer, sect);
    add(m_isolineSublayer, sect);
    add(m_velocityVectorSublayer, sect);
    add(m_flowStreakSublayer, sect);
    for (auto *sub : sublayers())
        if (qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(sub) ||
            qobject_cast<OpenSWMM::Render::ResultVectorSublayer *>(sub))
            add(sub, sect);

    return out;
}
