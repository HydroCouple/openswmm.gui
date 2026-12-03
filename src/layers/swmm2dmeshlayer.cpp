/**
 * @file      swmm2dmeshlayer.cpp
 * @brief     renders a generated 2D triangular mesh on the canvas.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Rendering uses SWMM2DMeshGraphicsItem — a QGraphicsItem that paints
 * the triangulated mesh via QPainter, exactly like SWMMLayerItem does for
 * the SWMM network.  rebuildSceneGeometry() populates the scene-space caches
 * (m_sceneTris / m_sceneEdges / m_sceneNodes); the graphics item reads them
 * and calls update() on itself whenever repaintRequested() fires.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "core/crsreproject.h"
#include "layers/swmm2dmeshlayer.h"
#include "core/preferencesmanager.h"
#include "layers/swmmmodellayer.h"
#include <openswmm/engine/openswmm_infil2d.h>

#include "core/unitsystem.h"
#include "mesh/meshcellgeom.h"
#include "mesh/meshcellparams.h"
#include "mesh/meshcellstats.h"
#include "render/meshcellattributes.h"
#include "mesh/meshobjectref.h"

#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"

#include "render/rulestylesync.h"
#include "render/ifeaturerenderer.h"
// Contour generation for the iso-band / iso-line sublayer passes.
#include "contour/marchingtriangles.h"
// Slice B.5b — Rule Model mirror for 2D mesh layers.
#include "render/rastersymbollayers.h"
#include "render/rule.h"
#include "render/rulelist.h"
#include "render/symbollayer.h"
#include "render/symbolstyleadapter.h"
#include "render/symbolstyle.h"
// Slice Z.14-paint — polygon clip mask.
#include "render/maskclipresolver.h"
#include "ui/dialogs/ilayerstylesubject.h"
#include "render/renderers/singlesymbolrenderer.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/couplednodesublayer.h"
#include "render/sublayers/coupledcellsublayer.h"
#include "render/sublayers/groundwatermarkersublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/meshbcsublayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"

#include <QFileInfo>
#include <QFutureWatcher>
#include <QGraphicsScene>
#include <QGraphicsItem>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QPainter>
#include "assignment/surfaceownership.h"
#include <QSet>
#include <QStyleOptionGraphicsItem>
#include <QtConcurrent/QtConcurrentRun>
#include <QtMath>

#include <ogr_spatialref.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

// ---------------------------------------------------------------------------
// Elevation color ramp — same 5-stop ramp as SWMM2DMeshQSGRenderer
// ---------------------------------------------------------------------------
namespace
{

/**
 * @param[in] t Finite normalized bed coordinate, clamped0..1.
 * @param[out] r,g,b Rounded RGB channels of the fixed five-stop terrain ramp,0..255.
 * @note No alpha/shading or mutable global state.
 */
void elevationColorRgb(double t, int &r, int &g, int &b)
{
    struct Stop {
        double t;
        int r, g, b;
    };
    static const Stop stops[] = {
        {0.00, 0x1a, 0x3d, 0x6b}, {0.20, 0x2e, 0x8b, 0x57}, {0.50, 0xc8, 0xd9, 0x4e},
        {0.75, 0xc8, 0xa0, 0x00}, {1.00, 0xf0, 0xf0, 0xe8},
    };
    constexpr int N = int(sizeof(stops) / sizeof(*stops));
    t = qBound(0.0, t, 1.0);
    int i = 0;
    while (i < N - 2 && stops[i + 1].t <= t)
        ++i;
    const Stop &lo = stops[i], &hi = stops[i + 1];
    const double f = (hi.t > lo.t) ? (t - lo.t) / (hi.t - lo.t) : 0.0;
    r = qRound(lo.r + f * (hi.r - lo.r));
    g = qRound(lo.g + f * (hi.g - lo.g));
    b = qRound(lo.b + f * (hi.b - lo.b));
}

} // namespace

// ---------------------------------------------------------------------------
// SWMM2DMeshGraphicsItem
// ---------------------------------------------------------------------------

class SWMM2DMeshGraphicsItem : public QGraphicsItem
{
public:
    /**
     * @param[in] layer Required borrowed mesh layer, stable until item deletion.
     * @param[in] parent Optional graphics-item owner.
     * @note Tags owner/baseZ, disables item cache and enables exposed-rect paint options. Layer caches supply bounds; no geometry copies or QObject ownership acquired.
     */
    explicit SWMM2DMeshGraphicsItem(SWMM2DMeshLayer *layer, QGraphicsItem *parent = nullptr)
        : QGraphicsItem(parent), m_layer(layer)
    {
        setFlag(QGraphicsItem::ItemUsesExtendedStyleOption, true);
        setCacheMode(QGraphicsItem::NoCache);
        setZValue(layer->layerZValue());
        setData(0, QVariant::fromValue(reinterpret_cast<quintptr>(layer)));
    }

    /**
     * @brief Notify scene index of changed cached bounds and schedule item repaint.
     * @note GUI-thread call while borrowed layer remains valid; does not itself recompute any geometry.
     */
    void geometryChanged()
    {
        prepareGeometryChange();
        update();
    }

    /**
     * @return Current layer scene bbox by value, requiring stable caches and live borrowed layer.
     */
    QRectF boundingRect() const override { return m_layer->m_sceneBBox; }

    /**
     * @param[in] p Required active scene painter; saves/restores its state for rendered passes.
     * @param[in] option Required style option supplying scene exposed bounds.
     * @note Unnamed widget argument unused. Returns when QSG owns rendering/hidden/no fan. Paints CPU terrain/contours/edges/BC/nodes/selection using current cache/style, zoom/LOD gates and optional mask clip. Fixed pass order is independent of user sublayer list reordering. Grids query mutable seen scratch, so exclude concurrent CPU paints/cache rebuilds. No engine/file access.
     */
    void paint(QPainter *p, const QStyleOptionGraphicsItem *option, QWidget *) override
    {
        // Mesh Tiled LOD plan P1.1 — while SWMM2DMeshQSGRenderer owns this
        // layer, the CPU path must not double-paint (mirrors
        // SWMM2DResultsLayer's gate).
        if (m_layer->qsgOwnsRendering())
            return;
        if (!m_layer->isVisible())
            return;

        const auto &tris = m_layer->m_sceneTris;
        const auto &edges = m_layer->m_sceneEdges;

        if (tris.isEmpty())
            return;

        const QRectF exposed = option->exposedRect;
        const bool hasElev = (m_layer->m_zMax > m_layer->m_zMin);
        const double zMin = m_layer->m_zMin;
        const double zMax = m_layer->m_zMax;
        const double zRange = zMax - zMin;
        const bool active = m_layer->isActiveMesh();
        const int fillAlpha = active ? 160 : 110;

        // Per-sublayer visibility + opacity. This is the fallback render
        // path (active when the QSG renderer does not own the layer — see
        // the qsgOwnsRendering gate above), so the layer-tree checkboxes and
        // opacity edits flow through these sublayer flags into the passes
        // below. fill + edges default on; nodes / bands / isolines default
        // off (see SWMM2DMeshLayer ctor). A null sublayer falls back to the
        // historic "always visible" behavior for fill/edges.
        const auto *fillSub = m_layer->meshFillSublayer();
        const auto *edgeSub = m_layer->meshEdgeSublayer();
        const auto *nodeSub = m_layer->meshNodeSublayer();
        const auto *bandSub = m_layer->contourBandSublayer();
        const auto *isoSub = m_layer->isolineSublayer();
        const auto *coupledSub = m_layer->coupledNodeSublayer();

        const bool fillVisible = !fillSub || fillSub->isVisible();
        // Zoom gates matching the QSG LOD policy (kEdgeMinCellAreaPx /
        // kMarkerMinCellAreaPx): wireframe and vertex dots appear
        // automatically once cells project large enough on screen, and stay
        // out of the way (sub-pixel noise / a dark wash) below that.
        const double kPaintPx = p->worldTransform().m11();
        const double kCellAreaPx =
            (!m_layer->m_sceneTris.isEmpty() && !m_layer->m_sceneBBox.isNull())
                ? (m_layer->m_sceneBBox.width() * m_layer->m_sceneBBox.height() /
                   double(m_layer->m_sceneTris.size())) *
                      kPaintPx * kPaintPx
                : 0.0;
        const bool edgesVisible =
            (!edgeSub || edgeSub->isVisible()) && kCellAreaPx >= m_layer->edgeMinCellAreaPx();
        const bool nodesVisible =
            nodeSub && nodeSub->isVisible() && kCellAreaPx >= m_layer->vertexMinCellAreaPx();
        const bool coupledVisible =
            coupledSub && coupledSub->isVisible() && kCellAreaPx >= m_layer->vertexMinCellAreaPx();
        const bool bandsVisible = bandSub && bandSub->isVisible();
        const bool isoVisible = isoSub && isoSub->isVisible();

        const qreal fillOpacity = fillSub ? fillSub->opacity() : 1.0;
        const qreal edgeOpacity = edgeSub ? edgeSub->opacity() : 1.0;

        // Multiply a color's alpha channel by a 0..1 sublayer opacity.
        auto withOpacity = [](QColor c, qreal op) {
            c.setAlpha(qBound(0, int(c.alpha() * op + 0.5), 255));
            return c;
        };

        // ── Theming hook (Slice AC.4) ─────────────────────────────────────
        // Hillshade light + relief now come from the layer's Q_PROPERTYs
        // instead of hardcoded constants, so the properties-dialog controls
        // (azimuth / altitude / Z-exaggeration / min-lit) actually drive the
        // render. Same azimuth/altitude → direction formula as the QSG
        // renderer (swmm2dmeshqsgrenderer.cpp), so both paths agree. The
        // layer defaults (az=225°, alt=35.264°, zExag=3, minLit=0.15)
        // reproduce the historic NW-35° constants exactly.
        const double azRad = qDegreesToRadians(m_layer->hillshadeAzimuth());
        const double altRad = qDegreesToRadians(m_layer->hillshadeAltitude());
        const float kLx = float(std::sin(azRad) * std::cos(altRad));
        const float kLy = float(std::cos(azRad) * std::cos(altRad));
        const float kLz = float(std::sin(altRad));
        const float kVertExag = float(m_layer->hillshadeZExag());
        const float kLitMin = float(m_layer->hillshadeMinLit());

        p->save();
        p->setPen(Qt::NoPen);

        // Slice Z.14-paint — apply the layer's mask if one is configured.
        // The resolver returns ok=false on disabled / unresolvable masks
        // so paint continues unclipped; otherwise we install a clip path
        // for the duration of this paint pass (p->save above will
        // restore on the p->restore below).
        {
            const auto clip = OpenSWMM::Render::resolveMaskClip(m_layer, m_layer->maskSpec());
            if (clip.ok && !clip.path.isEmpty()) {
                if (clip.mode == OpenSWMM::Render::MaskMode::ClipInside) {
                    p->setClipPath(clip.path, Qt::IntersectClip);
                } else {
                    // ClipOutside: invert by subtracting the polygon from
                    // the painter's current clip region (≈ exposed rect).
                    QPainterPath all;
                    all.addRect(exposed.isNull() ? m_layer->m_sceneBBox.adjusted(-1, -1, 1, 1)
                                                 : exposed);
                    p->setClipPath(all.subtracted(clip.path), Qt::IntersectClip);
                }
            }
        }

        // Use the spatial grid to walk only the triangles / edges whose
        // bbox intersects the exposed rect — paint cost goes from O(N)
        // to O(visible). Fall back to the full vector if the grid is
        // empty (no rebuild yet) or no exposed rect is given (full paint).
        const bool haveExposed = !exposed.isNull();
        const QVector<int> visibleTris = (haveExposed && !m_layer->m_triGrid.isEmpty())
                                             ? m_layer->m_triGrid.query(exposed)
                                             : QVector<int>{};
        const QVector<int> visibleEdges = (haveExposed && !m_layer->m_edgeGrid.isEmpty())
                                              ? m_layer->m_edgeGrid.query(exposed)
                                              : QVector<int>{};
        const bool useTriIdx = haveExposed && !m_layer->m_triGrid.isEmpty();
        const bool useEdgeIdx = haveExposed && !m_layer->m_edgeGrid.isEmpty();
        const int triCount = useTriIdx ? visibleTris.size() : tris.size();
        const int edgeCount = useEdgeIdx ? visibleEdges.size() : edges.size();

        // ---- Level-of-detail (LOD) selection ---------------------------------
        // When the native triangles project below ~2 px, drawing millions of
        // per-triangle polygons is wasted work. Rather than replacing the mesh
        // with a uniform aggregation grid (which reads as an artificial grid
        // and discards the real cell shapes), we cull adaptively by on-screen
        // size: the real cells that still project above a few pixels are drawn
        // faithfully (via the size-sorted index, largest first), and tiny
        // sub-pixel cells are skipped. The coarse overview is drawn only as a
        // fallback floor when no real cell is large enough (e.g. a uniformly
        // fine mesh zoomed right out), so the mesh never vanishes. Zoomed-in
        // views keep the exact legacy per-triangle path below.
        const double pxPerScene = p->worldTransform().m11(); // scene units → device px
        constexpr double kLodTriPx = 2.0;
        // Progressive load: with the spatial grid still pending, an exact
        // paint would walk every triangle — stay on the overview until the
        // deferred build lands.
        const bool useLod =
            m_layer->hasOverview() &&
            ((m_layer->m_nativeTriSpan * pxPerScene) < kLodTriPx || m_layer->m_triGrid.isEmpty());
        const auto &overview = m_layer->m_overviewTris;

        // Shared helpers for the LOD passes.
        auto exposedRejects = [&](const SWMM2DMeshLayer::SceneTri &t) -> bool {
            if (!haveExposed)
                return false;
            const double minX = std::min({t.a.x(), t.b.x(), t.c.x()});
            const double maxX = std::max({t.a.x(), t.b.x(), t.c.x()});
            const double minY = std::min({t.a.y(), t.b.y(), t.c.y()});
            const double maxY = std::max({t.a.y(), t.b.y(), t.c.y()});
            return (maxX < exposed.left() || minX > exposed.right() || maxY < exposed.top() ||
                    minY > exposed.bottom());
        };
        // Style-driven fill color — parity with the QSG fill's
        // schemeDrivesColor branch: the default "Terrain" ramp keeps the
        // byte-identical legacy path; a user-picked ramp, inversion or
        // Classified mode routes color through the fill sublayer's
        // ClassificationScheme. (Previously this path hardcoded the legacy
        // ramp, so ramp edits only changed the GPU pipeline.)
        const auto *fillStyleQ = fillSub ? fillSub->fillStyle() : nullptr;
        const bool useRampFill = fillStyleQ ? fillStyleQ->useElevationRamp() : true;
        const QColor flatFill = fillStyleQ ? fillStyleQ->fillColor() : QColor(70, 130, 180);
        const OpenSWMM::Render::ClassificationScheme fillScheme =
            fillStyleQ ? fillStyleQ->scheme() : OpenSWMM::Render::ClassificationScheme();
        const bool fillClassified =
            fillScheme.mode() == OpenSWMM::Render::ClassificationScheme::ClassMode::Classified;
        // Color source (QSG parity): bed elevation, or the per-cell attribute the style
        // picks ("Color by"); a categorical attribute takes one palette color per value;
        // a cell without a value takes the no-data color.
        const bool attrMode = useRampFill && fillStyleQ && !fillStyleQ->colorsByElevation();
        const bool catMode = attrMode && fillStyleQ->colorsByCategory();
        const QByteArray attrKey = attrMode ? fillStyleQ->colorByAttributeKey() : QByteArray();
        static const QVector<float> kNoAttrValues;
        const QVector<float> &attrVals =
            attrMode ? m_layer->cellAttributeValues(attrKey) : kNoAttrValues;
        double cMin = zMin, cMax = zMax;
        if (attrMode) {
            double aMin = 0.0, aMax = 1.0;
            const bool attrHasData = m_layer->cellAttributeRange(attrKey, &aMin, &aMax);
            cMin = attrHasData ? aMin : 0.0;
            cMax = attrHasData ? aMax : 1.0;
            if (!(cMax > cMin))
                cMax = cMin + 1.0;
        }
        const QColor noDataColor =
            fillStyleQ ? fillStyleQ->noDataColor() : QColor(205, 205, 205, 120);
        const auto fillColorRange = fillScheme.effectiveRange(cMin, cMax);
        const QString fillRampName = fillScheme.rampName();
        const bool fillDefaultRamp =
            fillRampName.isEmpty() ||
            fillRampName.compare(QLatin1String("terrain"), Qt::CaseInsensitive) == 0;
        const bool fillSchemeDrives = attrMode || fillClassified || fillScheme.useCustomRange() ||
                                      fillScheme.invertRamp() || !fillDefaultRamp ||
                                      fillScheme.logScale() || fillScheme.belowColor().isValid() ||
                                      fillScheme.aboveColor().isValid();
        // Where the ramp starts: the log floor under a log scale, else the range minimum.
        double fillRampStart = fillColorRange.first;
        if (fillScheme.logScale()) {
            const double floor = OpenSWMM::Render::ClassificationScheme::logFloor(
                fillColorRange.first, fillColorRange.second);
            if (std::isfinite(floor) && fillColorRange.second > floor)
                fillRampStart = std::max(fillRampStart, floor);
        }
        // Quantile / natural-breaks / std-dev edges need the data; the strided
        // sample is capped, so this stays cheap even on a huge mesh.
        const bool fillEdgesNeedSamples =
            fillClassified && (fillScheme.method() == OpenSWMM::Render::BinMethod::Quantile ||
                               fillScheme.method() == OpenSWMM::Render::BinMethod::NaturalBreaks ||
                               fillScheme.method() == OpenSWMM::Render::BinMethod::StdDev);
        const QVector<double> fillClassEdges =
            fillClassified
                ? fillScheme.levelEdges(cMin, cMax,
                                        fillEdgesNeedSamples
                                            ? (attrMode ? m_layer->cellAttributeSamples(attrKey)
                                                        : m_layer->elevationSamples())
                                            : QVector<double>{})
                : QVector<double>{};

        // \p ca — the class color's own alpha (255 for continuous ramps and
        // the flat fill): a fully transparent classified class must vanish.
        // \p attrIdx indexes the per-cell attribute values (parallel to m_sceneTris); -1 for
        // overview quads, which carry no attribute and fall back to the flat fill color.
        // @return False when the cell is not drawn (below the style's range).
        auto fillColor = [&](const SWMM2DMeshLayer::SceneTri &t, int attrIdx, int &cr, int &cg,
                             int &cb, int &ca) -> bool {
            ca = 255;
            if ((hasElev || attrMode) && useRampFill) {
                double cVal = double(t.zAvg);
                bool cValOk = true;
                if (attrMode) {
                    cValOk = attrIdx >= 0 && attrIdx < attrVals.size() &&
                             std::isfinite(attrVals[attrIdx]);
                    if (cValOk)
                        cVal = double(attrVals[attrIdx]);
                }
                // Below the ramp: the scheme's below color when set, otherwise not drawn.
                if (!catMode && cValOk &&
                    (!std::isfinite(cVal) ||
                     (cVal < fillRampStart && !fillScheme.belowColor().isValid())))
                    return false;
                if (attrMode && !cValOk) {
                    const QColor nc = attrIdx >= 0 ? noDataColor : flatFill;
                    cr = nc.red();
                    cg = nc.green();
                    cb = nc.blue();
                } else if (catMode) {
                    const int category = int(std::lround(cVal));
                    if (!fillStyleQ->categoryVisible(category))
                        return false; // a hidden category is not painted
                    const QColor cc = fillStyleQ->categoryColorForValue(category);
                    cr = cc.red();
                    cg = cc.green();
                    cb = cc.blue();
                } else if (fillSchemeDrives) {
                    // Log scale and below / above colors come with the scheme.
                    const QColor sc = fillClassified
                                          ? fillScheme.colorForClassified(cVal, fillClassEdges)
                                          : fillScheme.colorForValue(cVal, cMin, cMax);
                    cr = sc.red();
                    cg = sc.green();
                    cb = sc.blue();
                    ca = sc.alpha();
                } else {
                    elevationColorRgb((t.zAvg - zMin) / zRange, cr, cg, cb);
                }
                const float ax = float(t.b.x() - t.a.x()), ay = float(t.b.y() - t.a.y());
                const float bx = float(t.c.x() - t.a.x()), by = float(t.c.y() - t.a.y());
                const float az = (t.z1 - t.z0) * kVertExag;
                const float bz = (t.z2 - t.z0) * kVertExag;
                float nx = ay * bz - az * by;
                float ny = az * bx - ax * bz;
                float nz = ax * by - ay * bx;
                if (nz < 0.f) {
                    nx = -nx;
                    ny = -ny;
                    nz = -nz;
                }
                const float nlen = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (nlen > 1e-12f) {
                    nx /= nlen;
                    ny /= nlen;
                    nz /= nlen;
                }
                const float lit = qBound(kLitMin, nx * kLx + ny * kLy + nz * kLz, 1.0f);
                cr = qBound(0, int(float(cr) * lit), 255);
                cg = qBound(0, int(float(cg) * lit), 255);
                cb = qBound(0, int(float(cb) * lit), 255);
            } else {
                cr = flatFill.red();
                cg = flatFill.green();
                cb = flatFill.blue();
            }
            return true;
        };

        // ---- Pass 1: filled triangles (MeshFillSublayer) ---------------------
        if (fillVisible && useLod) {
            auto drawTri = [&](const SWMM2DMeshLayer::SceneTri &t, int attrIdx) {
                int cr, cg, cb, ca;
                if (!fillColor(t, attrIdx, cr, cg, cb, ca))
                    return;
                const int fa = qBound(0, int(fillAlpha * fillOpacity * (ca / 255.0) + 0.5), 255);
                p->setBrush(QColor(cr, cg, cb, fa));
                const QPointF pts[3] = {t.a, t.b, t.c};
                p->drawConvexPolygon(pts, 3);
            };

            // (a) Coarse overview as a continuous base. It is built by bbox
            //     coverage (see rebuildOverview), so every region of the mesh
            //     is filled with no holes — areas made of culled small cells
            //     are always backed by the overview and the mesh can never
            //     vanish, at any zoom.
            for (const SWMM2DMeshLayer::SceneTri &t : overview) {
                if (exposedRejects(t))
                    continue;
                drawTri(t, -1);
            }

            // (b) On top, the real cells still large enough to matter on
            //     screen, largest first. Stop once a cell falls below the
            //     pixel threshold — the rest are smaller (index is sorted by
            //     descending area), so this is O(kept), not O(all). Large
            //     cells thus render with their true geometry while tiny cells
            //     stay represented by the overview base from (a).
            const double pxArea = pxPerScene * pxPerScene;
            constexpr double kLodKeepPx2 = 16.0; // real cells ≳ 4×4 px
            const double minAreaScene = (pxArea > 0.0) ? (kLodKeepPx2 / pxArea) : 0.0;
            const auto &bySize = m_layer->m_trisBySizeDesc;
            for (int idx : bySize) {
                const SWMM2DMeshLayer::SceneTri &t = tris[idx];
                const double ux = t.b.x() - t.a.x(), uy = t.b.y() - t.a.y();
                const double vx = t.c.x() - t.a.x(), vy = t.c.y() - t.a.y();
                const double areaScene = 0.5 * std::abs(ux * vy - uy * vx);
                if (areaScene < minAreaScene)
                    break; // sorted desc → rest smaller
                if (exposedRejects(t))
                    continue;
                drawTri(t, idx);
            }
        } else if (fillVisible) {
            for (int i = 0; i < triCount; ++i) {
                const int triIdx = useTriIdx ? visibleTris[i] : i;
                const SWMM2DMeshLayer::SceneTri &t = tris[triIdx];

                int cr, cg, cb, ca;
                if (!fillColor(t, triIdx, cr, cg, cb, ca)) // style-driven; same math as LOD pass
                    continue;
                const int fa = qBound(0, int(fillAlpha * fillOpacity * (ca / 255.0) + 0.5), 255);

                p->setBrush(QColor(cr, cg, cb, fa));
                const QPointF pts[3] = {t.a, t.b, t.c};
                p->drawConvexPolygon(pts, 3);
            }
        }

        // ---- Pass 4: filled iso-bands (ContourBandSublayer) ------------------
        // Z-ordered above the hillshade fill and below the wireframe / lines.
        // Marching-triangles over the scene triangles; one fan-triangulated
        // convex polygon per (triangle, band). Off by default.
        if (hasElev && bandsVisible) {
            const auto *bandStyle = bandSub->bandStyle();
            const qreal bandOp = qBound(0.0, bandSub->opacity(), 1.0);

            // At far zoom run marching-triangles over the coarse overview so
            // enabling bands on a multi-million-triangle mesh stays affordable.
            const auto &contourTris = useLod ? overview : tris;

            // Slice US.3 — class edges + colors from the band sublayer's
            // ClassificationScheme (method-aware: equal interval matches the
            // legacy even spacing; quantile / Jenks bin the vertex elevations).
            std::vector<double> levels;
            if (bandStyle) {
                QVector<double> zSamples;
                const auto m = bandStyle->scheme().method();
                if (m == OpenSWMM::Render::BinMethod::Quantile ||
                    m == OpenSWMM::Render::BinMethod::NaturalBreaks ||
                    m == OpenSWMM::Render::BinMethod::StdDev) {
                    SWMM2DMeshLayer::appendVertexElevationSamples(contourTris, zSamples);
                }
                const QVector<double> edges = bandStyle->scheme().levelEdges(zMin, zMax, zSamples);
                levels.assign(edges.cbegin(), edges.cend());
            } else {
                levels = OpenSWMM::Contour::evenlySpacedLevelsInclusive(zMin, zMax, 9);
            }
            const int nBands = std::max(1, int(levels.size()) - 1);

            const auto extract = [](const SWMM2DMeshLayer::SceneTri &t, QPointF &p0, QPointF &p1,
                                    QPointF &p2, double &v0, double &v1, double &v2) {
                p0 = t.a;
                p1 = t.b;
                p2 = t.c;
                v0 = t.z0;
                v1 = t.z1;
                v2 = t.z2;
            };
            // The scheme's below / above colors: outer bands from the data's minimum to the
            // first level and from the last level to the data's maximum (QSG parity).
            const QColor belowCol = bandStyle ? bandStyle->scheme().belowColor() : QColor();
            const QColor aboveCol = bandStyle ? bandStyle->scheme().aboveColor() : QColor();
            const bool outerBelow = belowCol.isValid() && levels.size() >= 2 && zMin < levels.front();
            const bool outerAbove = aboveCol.isValid() && levels.size() >= 2 && zMax > levels.back();
            std::vector<double> marchLevels = levels;
            if (outerBelow)
                marchLevels.insert(marchLevels.begin(), zMin);
            if (outerAbove)
                marchLevels.push_back(zMax);
            const int marchBands = int(marchLevels.size()) - 1;
            // "Interpolate band boundaries": off fills each cell flat with its band color.
            const auto bands =
                !bandStyle || bandStyle->smoothBands()
                    ? OpenSWMM::Contour::marchingTrianglesIsobands(contourTris, marchLevels, extract)
                    : OpenSWMM::Contour::flatTriangleBands(contourTris, marchLevels, extract);

            p->setPen(Qt::NoPen);
            for (const auto &bp : bands) {
                if (bp.verts.size() < 3)
                    continue;
                const bool isBelow = outerBelow && bp.bandIndex == 0;
                const bool isAbove = outerAbove && bp.bandIndex == marchBands - 1;
                const int idx = std::clamp(bp.bandIndex - (outerBelow ? 1 : 0), 0, nBands - 1);
                QColor col =
                    isBelow   ? belowCol
                    : isAbove ? aboveCol
                    : bandStyle
                        ? bandStyle->colorForBand(idx, nBands)
                        : OpenSWMM::Contour::viridisAt((double(idx) + 0.5) / double(nBands));
                // Multiply, don't overwrite: the band color's own alpha (a
                // fully transparent class must vanish) composes with the
                // sublayer opacity slider.
                col.setAlphaF(col.alphaF() * bandOp);
                p->setBrush(col);
                QPolygonF poly;
                poly.reserve(int(bp.verts.size()));
                for (const QPointF &v : bp.verts)
                    poly << v;
                p->drawPolygon(poly);
            }
        }

        // ---- Pass 2: edges (MeshEdgeSublayer) --------------------------------
        const float maxSlope = m_layer->m_maxSlope;
        const float invSlope = (maxSlope > 0.f) ? 1.0f / maxSlope : 0.0f;
        const auto *edgeStyle = edgeSub ? edgeSub->edgeStyle() : nullptr;
        const bool useSlopeWidth = edgeStyle ? edgeStyle->useSlopeDrivenWidth() : true;
        float slopeBreak = edgeStyle ? float(edgeStyle->slopeBreak()) : 0.35f;
        QColor thinColor = edgeStyle ? edgeStyle->color() : QColor(0, 0, 0, 130);
        QColor wideColor = edgeStyle ? edgeStyle->wideColor() : QColor(0, 0, 0, 210);
        // Match the GPU path's existing two-tier slope classification.
        if (edgeStyle) {
            const auto &scheme = edgeStyle->scheme();
            const bool customized =
                scheme.mode() == OpenSWMM::Render::ClassificationScheme::ClassMode::Classified &&
                (scheme.classCount() != 2 ||
                 scheme.method() != OpenSWMM::Render::BinMethod::Manual);
            if (customized && scheme.classCount() >= 2) {
                const auto levels = scheme.levelEdges(0.0, 1.0, {});
                if (levels.size() >= 3)
                    slopeBreak = float(levels[1]);
                thinColor = scheme.colorForClass(0, scheme.classCount());
                wideColor = scheme.colorForClass(scheme.classCount() - 1, scheme.classCount());
            }
        }

        // BC state (Pass 2b parity with SWMM2DMeshQSGRenderer): the CPU
        // fallback previously ignored the Boundary Conditions sublayer
        // entirely, so BC styling looked dead whenever the QSG renderer did
        // not own the layer. Same slot-vector guard as the QSG path — a
        // short/absent slot vector (progressive load) means every edge is
        // *unknown*, not Wall.
        const auto *bcSub = m_layer->meshBcSublayer();
        const auto *bcStyle = bcSub ? bcSub->bcStyle() : nullptr;
        const bool bcVisible = bcSub && bcSub->isVisible() && bcStyle;
        const qreal bcOpacity = bcSub ? bcSub->opacity() : 1.0;
        const auto &edgeSlots = m_layer->m_sceneEdgeSlot;
        const auto &edgeBCs = m_layer->edgeBCs();
        const bool slotsUsable =
            bcVisible && edgeSlots.size() == edges.size() && !edgeBCs.isEmpty();
        constexpr int kBcTypes = OpenSWMM::Render::MeshBcStyle::kBcTypeCount;

        if (edgesVisible && !useLod) {
            // The BC Wall color marks walls on the mesh BOUNDARY only (GPU parity,
            // owner 2026-11-13); interior edges keep the Mesh Edges colors.
            const bool wallRecolour = slotsUsable && bcStyle->wallVisible();
            QPen thinPen(withOpacity(thinColor, edgeOpacity));
            thinPen.setWidthF(edgeStyle ? edgeStyle->lineWidthPx() : 0.35);
            thinPen.setCosmetic(true);
            if (edgeStyle)
                thinPen.setStyle(edgeStyle->dashPattern());
            QPen widePen(thinPen);
            widePen.setColor(withOpacity(wideColor, edgeOpacity));
            widePen.setWidthF(edgeStyle ? edgeStyle->wideWidthPx() : 0.9);
            QPen wallThinPen(thinPen), wallWidePen(widePen);
            if (bcStyle) {
                wallThinPen.setColor(withOpacity(bcStyle->wallColor(), bcOpacity));
                wallWidePen.setColor(withOpacity(bcStyle->wallColor(), bcOpacity));
            }
            for (int i = 0; i < edgeCount; ++i) {
                const int ei = useEdgeIdx ? visibleEdges[i] : i;
                const SWMM2DMeshLayer::SceneEdge &e = edges[ei];

                // BC-typed edges are drawn by the ring pass below (a hidden
                // BC type degrades to a plain wireframe edge, QSG parity).
                bool boundaryWall = false;
                if (slotsUsable) {
                    const qint32 slot = edgeSlots[ei];
                    const int t =
                        (slot >= 0 && slot < edgeBCs.size()) ? int(edgeBCs[slot].type) : 0;
                    if (t > 0 && t < kBcTypes && bcStyle->bcTypeVisible(t))
                        continue;
                    boundaryWall = wallRecolour && t == 0 && slot >= 0 &&
                                   m_layer->isBoundaryEdge(slot / mesh::kEdgeStride,
                                                           slot % mesh::kEdgeStride);
                }

                const bool wide = useSlopeWidth && hasElev && (e.slope * invSlope > slopeBreak);
                p->setPen(boundaryWall ? (wide ? wallWidePen : wallThinPen)
                                       : (wide ? widePen : thinPen));
                p->setBrush(Qt::NoBrush);
                p->drawLine(e.line);
            }
        }

        // ---- Pass 2b: boundary-condition ring (MeshBcSublayer) ---------------
        // Drawn even when the wireframe is zoom-gated or LOD-suppressed:
        // the ring is O(boundary) and carries the information the user
        // turned the sublayer ON to see (QSG-renderer parity).
        if (slotsUsable) {
            p->setBrush(Qt::NoBrush);
            int lastType = -1;
            for (const qint32 ei : m_layer->bcSceneEdges()) {
                if (ei < 0 || ei >= edges.size())
                    continue;
                const qint32 slot = edgeSlots[ei];
                const int t = (slot >= 0 && slot < edgeBCs.size()) ? int(edgeBCs[slot].type) : 0;
                if (t <= 0 || t >= kBcTypes || !bcStyle->bcTypeVisible(t))
                    continue;
                if (t != lastType) {
                    QPen pen(withOpacity(bcStyle->bcColorForType(t), bcOpacity));
                    pen.setWidthF(bcStyle->bcWidthForType(t));
                    pen.setCosmetic(true);
                    p->setPen(pen);
                    lastType = t;
                }
                p->drawLine(edges[ei].line);
            }
        }

        // ---- Pass 3: bed-elevation iso-lines (IsolineSublayer) ---------------
        // Marching-triangles, N evenly-spaced levels in [zMin, zMax]. Off by
        // default; line color / width / count come from IsolineStyle.
        if (hasElev && isoVisible) {
            const auto *isoStyle = isoSub->isolineStyle();
            const double widthPx = isoStyle ? isoStyle->lineWidthPx() : 1.0;
            const QColor lineCol = isoStyle ? isoStyle->color() : QColor(10, 10, 10, 220);

            const auto &contourTris = useLod ? overview : tris;

            // Slice US.3 — interior levels from the isoline ClassificationScheme.
            std::vector<double> levels;
            if (isoStyle) {
                QVector<double> zSamples;
                const auto m = isoStyle->scheme().method();
                if (m == OpenSWMM::Render::BinMethod::Quantile ||
                    m == OpenSWMM::Render::BinMethod::NaturalBreaks ||
                    m == OpenSWMM::Render::BinMethod::StdDev) {
                    SWMM2DMeshLayer::appendVertexElevationSamples(contourTris, zSamples);
                }
                const auto lv = isoStyle->levelsForRange(zMin, zMax, zSamples);
                levels.assign(lv.cbegin(), lv.cend());
            } else {
                levels = OpenSWMM::Contour::evenlySpacedLevels(zMin, zMax, 8);
            }

            const auto extract = [](const SWMM2DMeshLayer::SceneTri &t, QPointF &p0, QPointF &p1,
                                    QPointF &p2, double &v0, double &v1, double &v2) {
                p0 = t.a;
                p1 = t.b;
                p2 = t.c;
                v0 = t.z0;
                v1 = t.z1;
                v2 = t.z2;
            };
            const auto segs = OpenSWMM::Contour::marchingTriangles(contourTris, levels, extract);

            QPen pen(withOpacity(lineCol, isoSub->opacity()));
            pen.setWidthF(widthPx);
            pen.setCosmetic(true);
            pen.setCapStyle(Qt::RoundCap);
            p->setPen(pen);
            p->setBrush(Qt::NoBrush);
            for (const auto &s : segs)
                p->drawLine(s.a, s.b);

            // Pass 3b: one label per level at the centroid of its segments, white halo
            // (QSG parity: same text, font and placement).
            if (isoStyle && isoStyle->labels() && !segs.empty()) {
                QHash<double, QPair<QPointF, int>> byLevel;
                for (const auto &s : segs) {
                    auto &acc = byLevel[s.level];
                    acc.first += 0.5 * (s.a + s.b);
                    ++acc.second;
                }
                QFont font;
                font.setPointSizeF(9.0);
                font.setBold(true);
                p->save();
                const QTransform toDevice = p->worldTransform();
                p->resetTransform();
                p->setRenderHint(QPainter::Antialiasing, true);
                p->setOpacity(p->opacity() * qBound(0.0, isoSub->opacity(), 1.0));
                QPen halo(QColor(255, 255, 255, 230));
                halo.setWidthF(3.0);
                halo.setJoinStyle(Qt::RoundJoin);
                for (auto it = byLevel.cbegin(); it != byLevel.cend(); ++it) {
                    QPainterPath path;
                    path.addText(0, 0, font, QString::number(it.key(), 'g', 4));
                    path.translate(toDevice.map(it.value().first / it.value().second) -
                                   path.boundingRect().center());
                    p->strokePath(path, halo);
                    p->fillPath(path, lineCol);
                }
                p->restore();
            }
        }

        // ---- Pass 5: mesh-vertex markers (MeshNodeSublayer) + ----------------
        // ---- Pass 5b: SWMM-coupled markers (CoupledNodeSublayer) -------------
        // Marker radius is specified in pixels, so convert to scene units via
        // the painter's current scale. A coupled vertex is drawn by the
        // coupled pass only (the base marker beneath would just muddy the
        // alpha).
        if ((nodesVisible || coupledVisible) && !useLod) {
            const auto &nodes = m_layer->m_sceneNodes;
            const auto *nodeStyle = nodeSub ? nodeSub->nodeStyle() : nullptr;
            const auto *coupledStyle = coupledSub ? coupledSub->coupledStyle() : nullptr;
            const QColor baseC = nodeStyle ? nodeStyle->color() : QColor(40, 40, 40, 220);
            const QColor coupledC =
                coupledStyle ? coupledStyle->color() : QColor(0xff, 0x8c, 0x00, 235);
            const double baseSzPx = nodeStyle ? nodeStyle->markerSizePx() : 3.0;
            const double coupledSzPx = coupledStyle ? coupledStyle->markerSizePx() : 5.0;
            const qreal nodeOp = nodeSub ? nodeSub->opacity() : 1.0;
            const qreal coupledOp = coupledSub ? coupledSub->opacity() : 1.0;

            const QTransform wt = p->worldTransform();
            const double scale = wt.m11();
            const double pxToScene = (scale > 0.0) ? (1.0 / scale) : 1.0;
            const QColor baseUsed = withOpacity(baseC, nodeOp);
            const QColor coupledUsed = withOpacity(coupledC, coupledOp);

            // The style's shape and outline (GPU parity); coupled vertices share the shape.
            const auto shape = static_cast<OpenSWMM::Render::MarkerShape>(
                nodeStyle ? int(nodeStyle->shape()) : 0); // same values 0..3
            QPen outline(Qt::NoPen);
            if (nodeStyle && nodeStyle->outlineWidthPx() > 0.0 &&
                nodeStyle->outlineColor().alpha() > 0) {
                outline = QPen(withOpacity(nodeStyle->outlineColor(), nodeOp));
                outline.setCosmetic(true);
                outline.setWidthF(nodeStyle->outlineWidthPx());
            }
            for (const SWMM2DMeshLayer::SceneNode &n : nodes) {
                if (haveExposed && !exposed.contains(n.pt))
                    continue;
                const bool coupled = coupledVisible && n.tagged;
                if (!coupled && !nodesVisible)
                    continue;
                OpenSWMM::Render::drawMarkerShape(
                    p, shape, n.pt, (coupled ? coupledSzPx : baseSzPx) * pxToScene,
                    coupled ? coupledUsed : baseUsed, coupled ? QPen(Qt::NoPen) : outline);
            }
        }

        // Direct cell couplings stay visible independently of terrain/vertex LOD.
        if (const auto *sub = m_layer->coupledCellSublayer(); sub && sub->isVisible()) {
            const auto *style = sub->coupledStyle();
            QPen outline(withOpacity(style->outlineColor(), sub->opacity()));
            outline.setCosmetic(true);
            outline.setWidthF(style->outlineWidthPx());
            p->setPen(outline);
            p->setBrush(withOpacity(style->fillColor(), sub->opacity()));
            QSet<int> drawn;
            for (const auto &row : m_layer->cellCouplings()) {
                if (row.nodeId.isEmpty() || drawn.contains(row.tri) || row.tri < 0 ||
                    row.tri >= m_layer->mesh().triangles.size())
                    continue;
                drawn.insert(row.tri);
                const auto &cell = m_layer->mesh().triangles[row.tri];
                QPolygonF polygon;
                for (int k = 0; k < cell.vertexCount(); ++k) {
                    const int vertex = cell.vertex(k);
                    if (vertex < 0 || vertex >= m_layer->m_sceneNodes.size())
                        break;
                    polygon.append(m_layer->m_sceneNodes[vertex].pt);
                }
                if (polygon.size() == cell.vertexCount() &&
                    (!haveExposed || exposed.intersects(polygon.boundingRect())))
                    p->drawPolygon(polygon);
            }
        }

        // ---- Pass 5c: groundwater sources / aquifer node beds (R7) ------------
        // A handful of markers: drawn at every zoom (no vertex LOD gate).
        // Sources are squares, beds diamonds; an EXCHANGE NO bed is gray.
        if (const auto *gwSub = m_layer->groundwaterMarkerSublayer();
            gwSub && gwSub->isVisible() && !m_layer->groundwaterSceneMarkers().isEmpty()) {
            using Kind = OpenSWMMVis::Groundwater::GroundwaterMapMarker::Kind;
            const auto *gwStyle = gwSub->markerStyle();
            const double scale = p->worldTransform().m11();
            const double r = 0.5 * gwStyle->markerSizePx() / (scale > 0.0 ? scale : 1.0);
            QPen outline(QColor(255, 255, 255, 230));
            outline.setCosmetic(true);
            outline.setWidthF(1.0);
            p->setPen(outline);
            for (const auto &m : m_layer->groundwaterSceneMarkers()) {
                const QColor c = m.kind == Kind::Source    ? gwStyle->sourceColor()
                                 : m.kind == Kind::NodeBed ? gwStyle->bedColor()
                                                           : gwStyle->noExchangeColor();
                p->setBrush(withOpacity(c, gwSub->opacity()));
                if (m.kind == Kind::Source)
                    p->drawRect(QRectF(m.pt.x() - r, m.pt.y() - r, 2 * r, 2 * r));
                else
                    p->drawPolygon(QPolygonF({QPointF(m.pt.x(), m.pt.y() - r),
                                              QPointF(m.pt.x() + r, m.pt.y()),
                                              QPointF(m.pt.x(), m.pt.y() + r),
                                              QPointF(m.pt.x() - r, m.pt.y())}));
            }
        }

        // ---- Pass 3: selection highlight (cells / edges / vertices) ----------
        // Cyan, drawn on top of fill + edges. This is the active render path
        // (the QSG renderer is currently inactive), so all mesh-element
        // highlights are rendered here.
        const auto &nodes = m_layer->m_sceneNodes;
        const QSet<int> &selT = m_layer->highlightedTriangles();
        const QSet<int> &selE = m_layer->highlightedEdges();
        const QSet<int> &selV = m_layer->highlightedVertices();

        if (!selT.isEmpty()) {
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(0, 200, 255, 110));
            // Cell → fan (one or two SceneTris) via the CSR map.
            const auto &cellStart = m_layer->m_cellSceneStart;
            const int nc = cellStart.size() - 1;
            for (int c : selT) {
                if (c < 0 || c >= nc)
                    continue;
                for (int i = cellStart[c]; i < cellStart[c + 1]; ++i) {
                    const SWMM2DMeshLayer::SceneTri &tr = tris[i];
                    const QPointF pts[3] = {tr.a, tr.b, tr.c};
                    p->drawConvexPolygon(pts, 3);
                }
            }
        }

        if (!selE.isEmpty()) {
            QPen epen(QColor(0, 200, 255, 235));
            epen.setWidthF(2.6);
            epen.setCosmetic(true);
            epen.setCapStyle(Qt::RoundCap);
            p->setPen(epen);
            p->setBrush(Qt::NoBrush);
            const auto &cells = m_layer->mesh().triangles;
            const int nc = cells.size();
            for (int flat : selE) {
                const int c = mesh::slotCell(flat), e = mesh::slotLocal(flat);
                if (c < 0 || c >= nc || e >= cells[c].vertexCount())
                    continue;
                int va = -1, vb = -1;
                mesh::edgeEndpoints(cells[c], e, va, vb);
                if (va < 0 || vb < 0 || va >= nodes.size() || vb >= nodes.size())
                    continue;
                p->drawLine(nodes[va].pt, nodes[vb].pt);
            }
        }

        if (!selV.isEmpty()) {
            const QTransform wt = p->worldTransform();
            const double scale = wt.m11();
            const double r = (scale > 0.0) ? (5.0 / scale) : 1.0; // ~5 px
            p->setPen(QPen(QColor(0, 120, 200, 240), (scale > 0.0) ? 1.5 / scale : 1.0));
            p->setBrush(QColor(0, 200, 255, 200));
            for (int vi : selV) {
                if (vi < 0 || vi >= nodes.size())
                    continue;
                p->drawEllipse(nodes[vi].pt, r, r);
            }
        }

        p->restore();
    }

private:
    SWMM2DMeshLayer *m_layer;
};

// ---------------------------------------------------------------------------
// SWMM2DMeshLayer
// ---------------------------------------------------------------------------

SWMM2DMeshLayer::SWMM2DMeshLayer(mesh::MeshResult result, const QString &sourcePath,
                                 OpenSWMMVisWorkspace *parent, bool deferHeavyGeometry)
    : OpenSWMMVisLayer(parent), m_mesh(std::move(result)), m_sourcePath(sourcePath)
{
    setLayerType(OpenSWMMVisLayer::SWMM2DMeshLayer);
    setName(sourcePath.isEmpty() ? QStringLiteral("Mesh") : sourcePath);

    // Slice BI Phase 8.13.6.6 — renderer plumbing.  Default to a
    // SingleSymbolRenderer so renderer() never returns null.  Paint loop
    // still uses the hillshade ramp directly; refactor deferred to
    // 8.13.6.4.
    m_renderer = std::make_unique<OpenSWMM::Render::SingleSymbolRenderer>();

    // Sublayer mix. QObject parent-child keeps them alive for the layer's
    // lifetime; sublayers() returns them in paint order. Defaults preserve
    // the historic visual: fill + edges on, nodes/contours/bands off.
    m_meshFillSublayer = new OpenSWMM::Render::MeshFillSublayer(QStringLiteral("mesh.fill"), this);
    m_meshEdgeSublayer = new OpenSWMM::Render::MeshEdgeSublayer(QStringLiteral("mesh.edges"), this);
    m_meshBcSublayer = new OpenSWMM::Render::MeshBcSublayer(QStringLiteral("mesh.bc"), this);
    // Seed BC styling from user preferences. This only sets the starting
    // point for a style nobody has configured yet — a project or
    // .swmm-style.json load overwrites it right after, and any per-layer edit
    // is persisted, so the preference never fights an explicit choice. Same
    // relationship nodePen()/linkPen() have with object symbology. The old
    // "color by BC type" preference now seeds the sublayer's visibility.
    if (auto *bs = m_meshBcSublayer->bcStyle()) {
        auto *pm = PreferencesManager::instance();
        m_meshBcSublayer->setVisible(pm->meshBcColorByType());
        for (int t = 0; t < OpenSWMM::Render::MeshBcStyle::kBcTypeCount; ++t) {
            bs->setBcColor(t, pm->meshBcColor(t));
            if (t > 0)
                bs->setBcWidth(t, pm->meshBcWidthPx(t));
        }
    }
    // Live preference propagation: BC default edits in the Preferences
    // dialog re-seed open layers whose BC style the user has NOT edited
    // directly (isCustomized()); "Color by type" toggles the sublayer's
    // visibility unconditionally — it's an explicit show/hide action.
    connect(PreferencesManager::instance(), &PreferencesManager::preferenceChanged, this,
            [this](const QString &group, const QString &key) {
                if (group != QLatin1String("Mesh2D") || !m_meshBcSublayer)
                    return;
                auto *bs = m_meshBcSublayer->bcStyle();
                auto *pm = PreferencesManager::instance();
                if (key == QLatin1String("BcColorByType")) {
                    m_meshBcSublayer->setVisible(pm->meshBcColorByType());
                    return;
                }
                if (!bs || bs->isCustomized())
                    return;
                if (key.startsWith(QLatin1String("BcColor/")) ||
                    key.startsWith(QLatin1String("BcWidthPx/"))) {
                    for (int t = 0; t < OpenSWMM::Render::MeshBcStyle::kBcTypeCount; ++t) {
                        bs->setBcColor(t, pm->meshBcColor(t));
                        if (t > 0)
                            bs->setBcWidth(t, pm->meshBcWidthPx(t));
                    }
                }
            });
    m_meshNodeSublayer =
        new OpenSWMM::Render::MeshNodeSublayer(QStringLiteral("mesh.vertices"), this);
    m_coupledNodeSublayer =
        new OpenSWMM::Render::CoupledNodeSublayer(QStringLiteral("mesh.coupledNodes"), this);
    m_coupledCellSublayer =
        new OpenSWMM::Render::CoupledCellSublayer(QStringLiteral("mesh.coupledCells"), this);
    m_gwMarkerSublayer = new OpenSWMM::Render::GroundwaterMarkerSublayer(
        QStringLiteral("mesh.groundwaterMarkers"), this);
    m_contourBandSublayer =
        new OpenSWMM::Render::ContourBandSublayer(QStringLiteral("mesh.contourBands"), this);
    m_isolineSublayer =
        new OpenSWMM::Render::IsolineSublayer(QStringLiteral("mesh.isolines"), this);

    // Mesh vertices default ON: the renderers' LOD gates
    // (kMarkerMinCellAreaPx — cells ≥ ~14 px across) mean the dots only
    // materialize once the user zooms in close enough to work with
    // individual vertices, so the historic "off to avoid noise" default is
    // superseded by the zoom gate.
    m_meshNodeSublayer->setVisible(true);

    // Seed the fill style's hillshade strength so hillshadeZExag()
    // (= strength × 10) defaults to 3.0 — the historic vertical-exaggeration
    // constant the paint path used before it became theme-driven (Slice
    // AC.4). Without this seed the sublayer default of 0.5 would render relief
    // at zExag=5.0, diverging from the legacy appearance.
    if (auto *fs = m_meshFillSublayer->fillStyle())
        fs->setHillshadeStrength(0.3);

    // Bind contour/isoline attribute to elevation so the dialog shows a
    // meaningful default and the renderer pulls z values when iterating
    // SceneTri.
    if (auto *bs = m_contourBandSublayer->bandStyle())
        bs->setAttribute(QStringLiteral("elevation"));
    if (auto *is = m_isolineSublayer->isolineStyle()) {
        is->setAttribute(QStringLiteral("elevation"));
        is->setColor(QColor(0x1a, 0x1a, 0x1a, 200));
    }

    // Route any sublayer (visibility / style) change to the renderer.
    // repaintRequested() is what the QSG renderer connects to in
    // SWMM2DMeshQSGRenderer::setLayer, so this single hop covers every
    // sublayer state mutation.
    auto wire = [this](OpenSWMM::Render::ISublayer *s) {
        if (!s)
            return;
        QObject::connect(s, &OpenSWMM::Render::ISublayer::invalidated, this,
                         [this]() { emit repaintRequested(); });
    };
    wire(m_meshFillSublayer);
    wire(m_meshEdgeSublayer);
    wire(m_meshBcSublayer);
    wire(m_meshNodeSublayer);
    wire(m_coupledNodeSublayer);
    wire(m_coupledCellSublayer);
    wire(m_gwMarkerSublayer);
    wire(m_contourBandSublayer);
    wire(m_isolineSublayer);
    // Category legend rows (infiltration method, cell tag) follow the
    // "Color by" choice, not only attribute edits.
    if (auto *fs = m_meshFillSublayer->fillStyle())
        QObject::connect(fs, &OpenSWMM::Render::SublayerStyle::styleChanged, this,
                         [this]() { scheduleLegendInputRefresh(); });
    // The BC legend's Wall row is drawn at the wireframe width.
    if (auto *es = m_meshEdgeSublayer ? m_meshEdgeSublayer->edgeStyle() : nullptr)
        QObject::connect(es, &OpenSWMM::Render::SublayerStyle::styleChanged, this,
                         [this]() { scheduleLegendInputRefresh(); });

    if (!m_mesh.vertices.isEmpty()) {
        const auto &v0 = m_mesh.vertices.first();
        double minX = v0.xy.x(), maxX = v0.xy.x();
        double minY = v0.xy.y(), maxY = v0.xy.y();
        for (const auto &v : m_mesh.vertices) {
            if (v.xy.x() < minX)
                minX = v.xy.x();
            if (v.xy.x() > maxX)
                maxX = v.xy.x();
            if (v.xy.y() < minY)
                minY = v.xy.y();
            if (v.xy.y() > maxY)
                maxY = v.xy.y();
        }
        setExtent(MapExtent(minX, minY, maxX, maxY));
    }
    if (deferHeavyGeometry) {
        // Progressive load (Mesh Tiled LOD P1.2): build only what the fill
        // needs to draw — the renderers fall back to the LOD pyramid until
        // finishSceneGeometryAsync() delivers edges/grids/adjacency/BCs.
        rebuildSceneGeometryLight();
    } else {
        rebuildSceneGeometry();
        resizeBCsToMesh();
        rebuildVertexAdjacency();
    }
}

SWMM2DMeshLayer::~SWMM2DMeshLayer()
{
    OGRCoordinateTransformation::DestroyCT(m_transform);
}

QString SWMM2DMeshLayer::sourcePath() const
{
    // Absolute path so the Properties window shows the full on-disk
    // mesh location.
    return m_sourcePath.isEmpty() ? m_sourcePath : QFileInfo(m_sourcePath).absoluteFilePath();
}

QString SWMM2DMeshLayer::sourceDescription() const
{
    const QString path = sourcePath();
    return path.isEmpty() ? tr("(generated mesh)") : path;
}

QVector<QPair<QString, QString>> SWMM2DMeshLayer::extendedMetadata() const
{
    QVector<QPair<QString, QString>> md;
    const QLocale loc;

    md.append({tr("Vertices"), loc.toString(vertexCount())});
    const int nQuads = quadCount();
    md.append({tr("Cells (triangles)"), loc.toString(triangleCount() - nQuads)});
    if (nQuads > 0)
        md.append({tr("Cells (quads)"), loc.toString(nQuads)});
    md.append({tr("Edges (total)"), loc.toString(edgeCount())});
    md.append({tr("Boundary edges"), loc.toString(boundaryEdgeCount())});

    // Cell-area statistics (Part A, MESH_DECOUPLED_1D2D_REMAP_PLAN).
    const mesh::CellAreaStats as = mesh::computeCellAreaStats(m_mesh);
    if (as.count > 0) {
        md.append({tr("Cell area (min)"), QString::number(as.min, 'g', 4)});
        md.append({tr("Cell area (max)"), QString::number(as.max, 'g', 4)});
        md.append({tr("Cell area (mean)"), QString::number(as.mean, 'g', 4)});
        md.append({tr("Cell area (median)"), QString::number(as.median, 'g', 4)});
    }
    if (nQuads > 0) {
        const mesh::QuadStats qs = mesh::computeQuadStats(m_mesh);
        md.append({tr("Quad angle (min / max)"), QStringLiteral("%1° / %2°")
                                                     .arg(qs.minAngleDeg, 0, 'f', 1)
                                                     .arg(qs.maxAngleDeg, 0, 'f', 1)});
        md.append(
            {tr("Quad bed non-planarity (max)"), QString::number(qs.maxNonPlanarity, 'g', 4)});
    }

    md.append({tr("Bed elevation (min / max)"),
               QStringLiteral("%1 / %2").arg(zMin(), 0, 'f', 3).arg(zMax(), 0, 'f', 3)});

    md.append({tr("Max edge slope"), QString::number(maxSlope(), 'f', 4)});

    // Manning's n range — per-triangle, skipping NaN/unset cells.
    double nMin = std::numeric_limits<double>::infinity();
    double nMax = -std::numeric_limits<double>::infinity();
    int nWith = 0;
    for (const auto &t : m_mesh.triangles) {
        if (std::isnan(t.mannings))
            continue;
        nMin = std::min(nMin, t.mannings);
        nMax = std::max(nMax, t.mannings);
        ++nWith;
    }
    if (nWith > 0)
        md.append({tr("Manning's n (min / max)"),
                   QStringLiteral("%1 / %2").arg(nMin, 0, 'g', 4).arg(nMax, 0, 'g', 4)});

    // Vertices coupled to a 1D SWMM node.
    int coupled = 0;
    for (const auto &v : m_mesh.vertices)
        if (!v.coupledNode.isEmpty())
            ++coupled;
    md.append({tr("Coupled vertices"), loc.toString(coupled)});
    if (!m_mesh.cellCouplings.isEmpty())
        md.append({tr("Coupled cells (rows)"), loc.toString(m_mesh.cellCouplings.size())});

    const MapExtent e = extent();
    if (e.isValid())
        md.append({tr("Extent (xmin, ymin → xmax, ymax)"), QStringLiteral("%1, %2 → %3, %4")
                                                               .arg(e.xMin(), 0, 'f', 2)
                                                               .arg(e.yMin(), 0, 'f', 2)
                                                               .arg(e.xMax(), 0, 'f', 2)
                                                               .arg(e.yMax(), 0, 'f', 2)});

    return md;
}

// ---------------------------------------------------------------------------
// Renderer (Slice BI Phase 8.13.6.6)
// ---------------------------------------------------------------------------

bool SWMM2DMeshLayer::legendNumberFormat(OpenSWMM::Render::NumberLabelFormat *out) const
{
    return legendNumberFormatOf({renderer()}, out);
}

bool SWMM2DMeshLayer::setLegendNumberFormat(const OpenSWMM::Render::NumberLabelFormat &f)
{
    return setLegendNumberFormatOn({renderer()}, f);
}

OpenSWMM::Render::IFeatureRenderer *SWMM2DMeshLayer::renderer() const
{
    return m_renderer.get();
}

void SWMM2DMeshLayer::setRenderer(std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> r)
{
    if (!r)
        return;
    if (r.get() == m_renderer.get())
        return;
    m_renderer = std::move(r);
    emit rendererChanged();
}

// ---------------------------------------------------------------------------
// Scene-geometry helpers — pure functions of their inputs so the same code
// serves the synchronous full rebuild and the deferred background build
// (progressive load, Mesh Tiled LOD P1.2).
// ---------------------------------------------------------------------------

namespace
{

/*! The heavy scene-side products: deduplicated wireframe edges + bbox
 *  arrays + spatial culling grids. Dominates the build time on multi-
 *  million-triangle meshes (a hash probe per triangle edge). */
struct MeshHeavyGeom {
    QVector<SWMM2DMeshLayer::SceneEdge> sceneEdges;
    QVector<qint32> sceneEdgeSlot; ///< parallel: mesh::edgeSlot(cell, edgeLocal)
    QVector<QRectF> triBBoxes;
    QVector<QRectF> edgeBBoxes;
    MeshSpatialGrid triGrid;
    MeshSpatialGrid edgeGrid;
    float maxSlope = 0.0f;
};

/*! True when every vertex id of \p t is in range (the "degenerate" skip
 *  predicate shared by the scene build, the attribute cache and the picks).
 * @param[in] t Original triangle/quad cell.
 * @param[in] nVerts Number of readable vertices.
 * @return True when every active vertex ordinal lies in[0,nVerts); does not test distinctness, finite XY/Z, area/convexity or diagonal quality.
 */
inline bool cellVerticesValid(const mesh::MeshTriangle &t, int nVerts)
{
    const int nv = t.vertexCount();
    for (int k = 0; k < nv; ++k) {
        const int v = t.vertex(k);
        if (v < 0 || v >= nVerts)
            return false;
    }
    return true;
}

/*! Fill the fan SceneTris of cell \p ci into \p out[0..] — one entry for a
 *  triangle, two for a quad (mesh::cellGeom decides the diagonal).
 *  \p scenePt maps a vertex id to its scene-space point. Returns the number
 *  written. */
template <typename ScenePtFn>
/**
 * @param[in] meshData Stable mesh with valid cell/subtriangle indices.
 * @param[in] scenePt Callable accepting each original vertex ID and returning finite scene XY.
 * @param[in] ci Valid original cell index.
 * @param[out] out Required writable capacity for up to two SceneTris.
 * @return Number of display halves written, from mesh::cellGeom(). Z values are narrowed to float and averaged; each half retains original cell ID. No input validation/allocation inside the write.
 */
int writeCellSceneTris(const mesh::MeshResult &meshData, ScenePtFn &&scenePt, int ci,
                       SWMM2DMeshLayer::SceneTri *out)
{
    const mesh::CellGeom g = mesh::cellGeom(meshData.vertices, meshData.triangles[ci]);
    for (int s = 0; s < g.nSub; ++s) {
        const int a = g.sub[s][0], b = g.sub[s][1], c = g.sub[s][2];
        SWMM2DMeshLayer::SceneTri &st = out[s];
        st.a = scenePt(a);
        st.b = scenePt(b);
        st.c = scenePt(c);
        st.z0 = static_cast<float>(meshData.vertices[a].z);
        st.z1 = static_cast<float>(meshData.vertices[b].z);
        st.z2 = static_cast<float>(meshData.vertices[c].z);
        st.zAvg = (st.z0 + st.z1 + st.z2) / 3.0f;
        st.cell = ci;
    }
    return g.nSub;
}

/*! Append the sub-triangle fan of every valid mesh cell (shared by the
 *  light and full builds; skips out-of-range vertex indices exactly as
 *  before). \p cellStart receives the CSR cell → fan map (n_cells + 1).
 * @param[in] meshData Stable original mesh/connectivity.
 * @param[in] scenePts Point array covering every original vertex.
 * @param[in,out] out Existing fan entries retained and extended; usual rebuild passes a cleared vector.
 * @param[out] cellStart Replaced CSR offsets of lengthcellCount+one indexing appended ranges in out.
 * @note Invalid vertex-index cells emit empty range; other degeneracy follows cellGeom(). Allocates owned output, no caller cache mutation beyond destinations.
 */
void appendSceneTris(const mesh::MeshResult &meshData, const QVector<QPointF> &scenePts,
                     QVector<SWMM2DMeshLayer::SceneTri> &out, QVector<qint32> &cellStart)
{
    const int nVerts = meshData.vertices.size();
    const int nCells = meshData.triangles.size();
    out.reserve(nCells);
    cellStart.resize(nCells + 1);
    for (int ci = 0; ci < nCells; ++ci) {
        cellStart[ci] = out.size();
        if (!cellVerticesValid(meshData.triangles[ci], nVerts))
            continue;
        SWMM2DMeshLayer::SceneTri fan[2];
        const int n = writeCellSceneTris(meshData, [&](int v) { return scenePts[v]; }, ci, fan);
        for (int s = 0; s < n; ++s)
            out.append(fan[s]);
    }
    cellStart[nCells] = out.size();
}

/**
 * @param[in] meshData Stable original mesh with finite practical coordinates/Z; invalid-index cells skipped.
 * @param[in] scenePts Point array covering original vertices, already transformed/Y-flipped.
 * @param[in] sceneTris Stable fan geometry supplying display triangle bboxes.
 * @return Owned unique-edge/first-slot/bbox/spatial-grid products and maximum native slope. Quad split diagonal is excluded; first original cell/local edge wins shared pair identity.
 * @note Worker-safe with private immutable snapshots. Uses endpoint-pair hashing and bbox grids; no source/layer references retained or layer/Qt signals touched.
 */
MeshHeavyGeom buildMeshHeavyGeom(const mesh::MeshResult &meshData, const QVector<QPointF> &scenePts,
                                 const QVector<SWMM2DMeshLayer::SceneTri> &sceneTris)
{
    using SceneEdge = SWMM2DMeshLayer::SceneEdge;
    MeshHeavyGeom out;
    const int nVerts = meshData.vertices.size();

    QSet<QPair<int, int>> seen;
    seen.reserve(meshData.triangles.size() * 3);
    out.sceneEdges.reserve(meshData.triangles.size() * 3);
    out.sceneEdgeSlot.reserve(meshData.triangles.size() * 3);

    // First-writer-wins on the dedup, which is exactly right for BC slots: a
    // boundary edge belongs to exactly one triangle, so it is pushed once and
    // keeps its own slot. Only interior edges are pushed twice, and both of
    // their slots are Wall by construction (resizeBCsToMesh defaults them and
    // the engine ignores interior slots).
    auto pushEdge = [&](int a, int b, qint32 slot) {
        if (a == b)
            return;
        const QPair<int, int> key = (a < b) ? qMakePair(a, b) : qMakePair(b, a);
        if (seen.contains(key))
            return;
        seen.insert(key);

        const double za = meshData.vertices[a].z;
        const double zb = meshData.vertices[b].z;
        const double dx = meshData.vertices[a].xy.x() - meshData.vertices[b].xy.x();
        const double dy = meshData.vertices[a].xy.y() - meshData.vertices[b].xy.y();
        const double dist = std::sqrt(dx * dx + dy * dy);
        const float slope = (dist > 1e-9) ? static_cast<float>(std::abs(za - zb) / dist) : 0.0f;
        if (slope > out.maxSlope)
            out.maxSlope = slope;

        SceneEdge e;
        e.line = QLineF(scenePts[a], scenePts[b]);
        e.zAvg = static_cast<float>((za + zb) * 0.5);
        e.slope = slope;
        out.sceneEdges.append(e);
        out.sceneEdgeSlot.append(slot);
    };

    // Local-edge convention (mesh::edgeEndpoints — matches buildBoundaryFlags
    // / findEdgeNeighbour): edge k = (v[(k+1)%nv], v[(k+2)%nv]), i.e. for a
    // triangle edge 0 = (v1, v2), edge 1 = (v2, v0), edge 2 = (v0, v1). The
    // walk starts at the last local edge so the push order stays (v0,v1),
    // (v1,v2), … — the historic 2, 0, 1 order for triangles. A quad pushes
    // its four true polygon edges; the fan diagonal is never an edge.
    //
    // The slot must use the *mesh* cell index, because m_bc is sized
    // edgeSlotCount(nCells) over meshData.triangles — sceneTris is the fan
    // and skips degenerate cells, so it is a different index space.
    const int nTri = meshData.triangles.size();
    for (int ti = 0; ti < nTri; ++ti) {
        const auto &t = meshData.triangles[ti];
        if (!cellVerticesValid(t, nVerts))
            continue;
        const int nv = t.vertexCount();
        for (int j = 0; j < nv; ++j) {
            const int k = (j + nv - 1) % nv;
            int a = -1, b = -1;
            mesh::edgeEndpoints(t, k, a, b);
            pushEdge(a, b, qint32(mesh::edgeSlot(ti, k)));
        }
    }

    // Spatial grids over the bbox sets — O(visible) paint-time culling.
    out.triBBoxes.resize(sceneTris.size());
    for (int i = 0; i < sceneTris.size(); ++i) {
        const auto &t = sceneTris[i];
        const double minX = std::min({t.a.x(), t.b.x(), t.c.x()});
        const double maxX = std::max({t.a.x(), t.b.x(), t.c.x()});
        const double minY = std::min({t.a.y(), t.b.y(), t.c.y()});
        const double maxY = std::max({t.a.y(), t.b.y(), t.c.y()});
        out.triBBoxes[i] = QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
    }
    out.edgeBBoxes.resize(out.sceneEdges.size());
    for (int i = 0; i < out.sceneEdges.size(); ++i) {
        const QLineF &ln = out.sceneEdges[i].line;
        const double x0 = qMin(ln.x1(), ln.x2()), x1 = qMax(ln.x1(), ln.x2());
        const double y0 = qMin(ln.y1(), ln.y2()), y1 = qMax(ln.y1(), ln.y2());
        out.edgeBBoxes[i] = QRectF(QPointF(x0, y0), QPointF(x1, y1));
    }
    out.triGrid.rebuild(out.triBBoxes);
    out.edgeGrid.rebuild(out.edgeBBoxes);
    return out;
}

/*! CSR vertex→triangle adjacency (verbatim logic of the former member-only
 *  implementation; the member now delegates here).
 * @param[in] meshData Stable original mesh; invalid vertex incidences ignored, repeated valid incidences retained.
 * @param[out] ptr Replaced CSR offsets, lengthvertexCount+one.
 * @param[out] idx Replaced original-cell incidence sequence in original cell/local order.
 * @note Destinations must not alias and need exclusive access; allocates, retains no mesh reference and touches no QObject.
 */
void buildVertexAdjacency(const mesh::MeshResult &meshData, QVector<int> &ptr, QVector<int> &idx)
{
    const int nv = meshData.vertices.size();
    const int nt = meshData.triangles.size();

    QVector<int> counts(nv, 0);
    for (const auto &tri : meshData.triangles) {
        const int n = tri.vertexCount();
        for (int k = 0; k < n; ++k) {
            const int v = tri.vertex(k);
            if (v >= 0 && v < nv)
                ++counts[v];
        }
    }

    ptr.resize(nv + 1);
    ptr[0] = 0;
    for (int v = 0; v < nv; ++v)
        ptr[v + 1] = ptr[v] + counts[v];

    idx.resize(ptr[nv]);
    QVector<int> cursor = ptr;
    for (int t = 0; t < nt; ++t) {
        const auto &tri = meshData.triangles[t];
        const int n = tri.vertexCount();
        for (int k = 0; k < n; ++k) {
            const int v = tri.vertex(k);
            if (v >= 0 && v < nv)
                idx[cursor[v]++] = t;
        }
    }
}

/*! Per-(cell,edgeLocal) boundary flags from cell adjacency (verbatim
 *  logic of resizeBCsToMesh's second half; the member delegates here).
 *  Sized mesh::edgeSlotCount(nCells); a triangle's unused slot 3 is false.
 * @param[in] meshData Stable mesh with valid practical endpoint identities; boundary markers supply optional forced boundary pairs.
 * @return Owned stride-four flags true for endpoint pairs used at most once OR present in explicit boundary markers; triangle padding false. No geometric area/engine-neighbor test or source mutation.
 */
QVector<bool> buildBoundaryFlags(const mesh::MeshResult &meshData)
{
    const int nt = meshData.triangles.size();
    QHash<QPair<int, int>, int> edgeUseCount;
    edgeUseCount.reserve(nt * 3);
    for (int t = 0; t < nt; ++t) {
        const auto &tri = meshData.triangles[t];
        const int nv = tri.vertexCount();
        for (int e = 0; e < nv; ++e) {
            int va = -1, vb = -1;
            mesh::edgeEndpoints(tri, e, va, vb);
            const QPair<int, int> key = (va < vb) ? qMakePair(va, vb) : qMakePair(vb, va);
            ++edgeUseCount[key];
        }
    }

    QSet<QPair<int, int>> markerBoundary;
    for (const auto &e : meshData.boundaryEdges) {
        const QPair<int, int> key = (e.v0 < e.v1) ? qMakePair(e.v0, e.v1) : qMakePair(e.v1, e.v0);
        markerBoundary.insert(key);
    }

    QVector<bool> flags(mesh::edgeSlotCount(nt), false);
    for (int t = 0; t < nt; ++t) {
        const auto &tri = meshData.triangles[t];
        const int nv = tri.vertexCount();
        for (int e = 0; e < nv; ++e) {
            int va = -1, vb = -1;
            mesh::edgeEndpoints(tri, e, va, vb);
            const QPair<int, int> key = (va < vb) ? qMakePair(va, vb) : qMakePair(vb, va);
            const int uses = edgeUseCount.value(key, 0);
            if (uses <= 1 || markerBoundary.contains(key))
                flags[mesh::edgeSlot(t, e)] = true;
        }
    }
    return flags;
}

} // namespace

// ---------------------------------------------------------------------------
// rebuildSceneGeometry — populates all scene caches from m_mesh
// ---------------------------------------------------------------------------

void SWMM2DMeshLayer::rebuildSceneGeometry()
{
    const int nVerts = m_mesh.vertices.size();

    m_sceneTris.clear();
    m_cellSceneStart.clear();
    m_sceneEdges.clear();
    m_sceneEdgeSlot.clear();
    m_sceneNodes.clear();
    m_triBBoxes.clear();
    m_edgeBBoxes.clear();
    m_triGrid.clear();
    m_edgeGrid.clear();
    m_sceneBBox = QRectF();
    m_zMin = std::numeric_limits<double>::max();
    m_zMax = std::numeric_limits<double>::lowest();
    m_maxSlope = 0.0f;

    if (nVerts == 0 || m_mesh.triangles.isEmpty()) {
        ++m_geomRevision;
        invalidateSurfaceOwnership();
        return;
    }

    bool hasElevation = false;
    for (const auto &v : m_mesh.vertices)
        if (v.z != 0.0) {
            hasElevation = true;
            break;
        }

    // ── Scene-space vertex positions (with OGR reprojection + Y-flip) ──────
    // Batched reprojection (see rebuildSceneGeometryLight) — one OGR call per
    // 64k vertices rather than one per vertex.
    QVector<QPointF> scenePts;
    scenePts.resize(nVerts);
    {
        std::vector<double> bx(nVerts), by(nVerts);
        for (int i = 0; i < nVerts; ++i) {
            const auto &v = m_mesh.vertices[i];
            bx[i] = v.xy.x();
            by[i] = v.xy.y();
            if (hasElevation) {
                if (v.z < m_zMin)
                    m_zMin = v.z;
                if (v.z > m_zMax)
                    m_zMax = v.z;
            }
        }
        CRSReproject::transformPointsInPlace(m_transform, bx.data(), by.data(), nVerts);
        for (int i = 0; i < nVerts; ++i)
            scenePts[i] = QPointF(bx[i], -by[i]); // Y-flip: scene grows downward
    }
    if (!hasElevation) {
        m_zMin = 0.0;
        m_zMax = 0.0;
    }

    // ── Node dots ────────────────────────────────────────────────────────────
    m_sceneNodes.reserve(nVerts);
    bool first = true;
    for (int i = 0; i < nVerts; ++i) {
        SceneNode n;
        n.pt = scenePts[i];
        n.z = static_cast<float>(m_mesh.vertices[i].z);
        n.tagged = !m_mesh.vertices[i].coupledNode.isEmpty();
        m_sceneNodes.append(n);

        if (first) {
            m_sceneBBox = QRectF(n.pt, QSizeF(0, 0));
            first = false;
        } else {
            if (n.pt.x() < m_sceneBBox.left())
                m_sceneBBox.setLeft(n.pt.x());
            if (n.pt.x() > m_sceneBBox.right())
                m_sceneBBox.setRight(n.pt.x());
            if (n.pt.y() < m_sceneBBox.top())
                m_sceneBBox.setTop(n.pt.y());
            if (n.pt.y() > m_sceneBBox.bottom())
                m_sceneBBox.setBottom(n.pt.y());
        }
    }

    // ── Triangles ───────────────────────────────────────────────────────────
    appendSceneTris(m_mesh, scenePts, m_sceneTris, m_cellSceneStart);

    // ── Edges + spatial grids (the heavy tail — shared with the deferred
    //    background build; see buildMeshHeavyGeom below) ─────────────────────
    MeshHeavyGeom heavy = buildMeshHeavyGeom(m_mesh, scenePts, m_sceneTris);
    m_sceneEdges = std::move(heavy.sceneEdges);
    m_sceneEdgeSlot = std::move(heavy.sceneEdgeSlot);
    m_triBBoxes = std::move(heavy.triBBoxes);
    m_edgeBBoxes = std::move(heavy.edgeBBoxes);
    m_triGrid = std::move(heavy.triGrid);
    m_edgeGrid = std::move(heavy.edgeGrid);
    m_maxSlope = heavy.maxSlope;

    // ── LOD overview for far-zoom rendering ──────────────────────────────────
    rebuildOverview();

    ++m_geomRevision;
    invalidateSurfaceOwnership();
    refreshSublayerLegendInputs();

    // Notify the graphics item (if any) that its geometry changed.
    if (m_graphicsItem)
        m_graphicsItem->geometryChanged();
}

// ---------------------------------------------------------------------------
// Progressive load (Mesh Tiled LOD P1.2)
// ---------------------------------------------------------------------------

void SWMM2DMeshLayer::rebuildSceneGeometryLight()
{
    const int nVerts = m_mesh.vertices.size();

    m_sceneTris.clear();
    m_cellSceneStart.clear();
    m_sceneEdges.clear();
    m_sceneEdgeSlot.clear();
    m_sceneNodes.clear();
    m_triBBoxes.clear();
    m_edgeBBoxes.clear();
    m_triGrid.clear();
    m_edgeGrid.clear();
    m_sceneBBox = QRectF();
    m_zMin = std::numeric_limits<double>::max();
    m_zMax = std::numeric_limits<double>::lowest();
    m_maxSlope = 0.0f;
    m_sceneGeomComplete = false;

    if (nVerts == 0 || m_mesh.triangles.isEmpty()) {
        m_sceneGeomComplete = true;
        ++m_geomRevision;
        invalidateSurfaceOwnership();
        return;
    }

    bool hasElevation = false;
    for (const auto &v : m_mesh.vertices)
        if (v.z != 0.0) {
            hasElevation = true;
            break;
        }

    // Batched reprojection — one OGR call per 64k vertices instead of one per
    // vertex. At 750k vertices (and 4.7M on the user's real deck) the per-point
    // form dominated this function.
    QVector<QPointF> scenePts;
    scenePts.resize(nVerts);
    {
        std::vector<double> bx(nVerts), by(nVerts);
        for (int i = 0; i < nVerts; ++i) {
            const auto &v = m_mesh.vertices[i];
            bx[i] = v.xy.x();
            by[i] = v.xy.y();
            if (hasElevation) {
                if (v.z < m_zMin)
                    m_zMin = v.z;
                if (v.z > m_zMax)
                    m_zMax = v.z;
            }
        }
        CRSReproject::transformPointsInPlace(m_transform, bx.data(), by.data(), nVerts);
        for (int i = 0; i < nVerts; ++i)
            scenePts[i] = QPointF(bx[i], -by[i]);
    }
    if (!hasElevation) {
        m_zMin = 0.0;
        m_zMax = 0.0;
    }

    m_sceneNodes.reserve(nVerts);
    bool first = true;
    for (int i = 0; i < nVerts; ++i) {
        SceneNode n;
        n.pt = scenePts[i];
        n.z = static_cast<float>(m_mesh.vertices[i].z);
        n.tagged = !m_mesh.vertices[i].coupledNode.isEmpty();
        m_sceneNodes.append(n);

        if (first) {
            m_sceneBBox = QRectF(n.pt, QSizeF(0, 0));
            first = false;
        } else {
            if (n.pt.x() < m_sceneBBox.left())
                m_sceneBBox.setLeft(n.pt.x());
            if (n.pt.x() > m_sceneBBox.right())
                m_sceneBBox.setRight(n.pt.x());
            if (n.pt.y() < m_sceneBBox.top())
                m_sceneBBox.setTop(n.pt.y());
            if (n.pt.y() > m_sceneBBox.bottom())
                m_sceneBBox.setBottom(n.pt.y());
        }
    }

    appendSceneTris(m_mesh, scenePts, m_sceneTris, m_cellSceneStart);

    // Keep the (implicitly shared) scene points so the background heavy
    // build doesn't have to re-project; freed on adoption.
    m_pendingScenePts = scenePts;

    // The LOD pyramid IS the progressive-first render — build it now so the
    // layer draws the coarse levels the moment it joins the canvas.
    rebuildOverview();

    ++m_geomRevision;
    invalidateSurfaceOwnership();
    if (m_graphicsItem)
        m_graphicsItem->geometryChanged();
}

void SWMM2DMeshLayer::finishSceneGeometryAsync()
{
    if (m_sceneGeomComplete || m_heavyBuildRunning)
        return;
    m_heavyBuildRunning = true;

    // Snapshots are implicitly shared; a concurrent GUI edit detaches the
    // layer's copy, so the worker always sees a consistent state.
    const mesh::MeshResult meshSnap = m_mesh;
    QVector<QPointF> ptsSnap = m_pendingScenePts;
    const QVector<SceneTri> trisSnap = m_sceneTris;
    const quint64 revAtLaunch = m_geomRevision;

    if (ptsSnap.isEmpty()) {
        // Rare re-run path (e.g. a CRS change forced a full synchronous
        // rebuild mid-defer): re-project here so the worker matches the
        // current transform.
        const int nv = meshSnap.vertices.size();
        ptsSnap.resize(nv);
        std::vector<double> bx(nv), by(nv);
        for (int i = 0; i < nv; ++i) {
            bx[i] = meshSnap.vertices[i].xy.x();
            by[i] = meshSnap.vertices[i].xy.y();
        }
        CRSReproject::transformPointsInPlace(m_transform, bx.data(), by.data(), nv);
        for (int i = 0; i < nv; ++i)
            ptsSnap[i] = QPointF(bx[i], -by[i]);
    }

    struct DeferredGeom {
        MeshHeavyGeom heavy;
        QVector<int> vertTriPtr;
        QVector<int> vertTriIdx;
        QVector<bool> isBoundary;
        QVector<mesh::MeshEdgeBC> bcDefaults;
    };

    auto *watcher = new QFutureWatcher<QSharedPointer<DeferredGeom>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, revAtLaunch]() {
        // result() rethrows any exception the worker stored (std::bad_alloc
        // on a huge mesh) — uncaught in a slot, that is std::terminate.
        QSharedPointer<DeferredGeom> d;
        try {
            d = watcher->result();
        } catch (const std::exception &e) {
            watcher->deleteLater();
            m_heavyBuildRunning = false;
            qWarning("SWMM2DMeshLayer: deferred scene-geometry build failed "
                     "(%s) — mesh interaction stays limited to the light "
                     "geometry.",
                     e.what());
            return;
        }
        watcher->deleteLater();
        m_heavyBuildRunning = false;

        // Stale result (geometry re-projected mid-build) — rebuild again.
        if (revAtLaunch != m_geomRevision) {
            if (!m_sceneGeomComplete)
                finishSceneGeometryAsync();
            return;
        }

        m_sceneEdges = std::move(d->heavy.sceneEdges);
        m_sceneEdgeSlot = std::move(d->heavy.sceneEdgeSlot);
        m_triBBoxes = std::move(d->heavy.triBBoxes);
        m_edgeBBoxes = std::move(d->heavy.edgeBBoxes);
        m_triGrid = std::move(d->heavy.triGrid);
        m_edgeGrid = std::move(d->heavy.edgeGrid);
        m_maxSlope = d->heavy.maxSlope;
        m_vertTriPtr = std::move(d->vertTriPtr);
        m_vertTriIdx = std::move(d->vertTriIdx);
        m_isBoundary = std::move(d->isBoundary);
        m_boundaryGraph = mesh::MeshBoundaryGraph();
        m_boundaryGraphValid = false;
        // BCs loaded from the file (already correctly sized) win; otherwise
        // adopt the default-Wall slots built on the worker.
        if (m_bc.size() != d->bcDefaults.size())
            m_bc = std::move(d->bcDefaults);
        m_pendingScenePts = QVector<QPointF>();
        m_sceneGeomComplete = true;
        // Edges (and therefore BC-colored edges) only exist from here on the
        // progressive path — refresh the legend inputs now, not in the light
        // build, which has no edges at all.
        refreshSublayerLegendInputs();

        emit sceneGeometryReady();
        if (m_graphicsItem)
            m_graphicsItem->geometryChanged();
        emit repaintRequested();
    });
    watcher->setFuture(
        QtConcurrent::run([meshSnap, ptsSnap, trisSnap]() -> QSharedPointer<DeferredGeom> {
            auto d = QSharedPointer<DeferredGeom>::create();
            d->heavy = buildMeshHeavyGeom(meshSnap, ptsSnap, trisSnap);
            buildVertexAdjacency(meshSnap, d->vertTriPtr, d->vertTriIdx);
            d->isBoundary = buildBoundaryFlags(meshSnap);
            d->bcDefaults.resize(mesh::edgeSlotCount(meshSnap.triangles.size()));
            return d;
        }));
}

// ---------------------------------------------------------------------------
// rebuildOverview — coarse LOD decimation for far-zoom rendering
// ---------------------------------------------------------------------------
//
// Bins triangle centroids into a fixed-resolution grid (~15k cells), averages
// elevation per cell, and emits one quad (two SceneTris) per occupied cell.
// Corner heights are averaged from the up-to-4 neighboring cell means so the
// existing hillshade face-normal still produces relief on the coarse mesh.
// Empty cells (holes in the source mesh) emit nothing, so the overview keeps
// the mesh's outline. Cost is one O(triangles) binning pass at load time.
namespace
{

/*! One overview ("pyramid") bake. Extracted from rebuildOverview() so
 *  the same code serves the synchronous load-time build and the
 *  background rebuild (SWMM2DMeshLayer::rebuildOverviewAsync). Pure
 *  function of its inputs — safe to run on a worker thread against
 *  detached (implicitly-shared) snapshots of the scene caches. */
struct MeshOverviewData {
    QVector<SWMM2DMeshLayer::SceneTri> overviewTris;
    QVector<int> trisBySizeDesc;
    double nativeTriSpan = 0.0;
};

/**
 * @param[in] sceneTris Stable finite scene fan triangles with finitefloat Z.
 * @param[in] sceneBBox Finite positive scene bbox.
 * @return Owned representative native-span estimate and, for at least200000fan triangles, coarse fill/descending-area index. Empty/invalid shape returns defaults; small mesh only computes native span.
 * @note Approximately60000grid cells accumulate all overlapping triangle bboxes (not exact triangle clipping), so overview can broaden outline/hole edges. Corner heights average adjacent bin means. Worker-safe snapshots, no source/layer state or IO; equal-area index order unspecified.
 */
MeshOverviewData buildMeshOverviewData(const QVector<SWMM2DMeshLayer::SceneTri> &sceneTris,
                                       const QRectF &sceneBBox)
{
    using SceneTri = SWMM2DMeshLayer::SceneTri;
    MeshOverviewData out;

    const int nTri = sceneTris.size();
    if (nTri == 0 || sceneBBox.isNull())
        return out;

    const double bw = sceneBBox.width();
    const double bh = sceneBBox.height();
    const double area = bw * bh;
    if (area <= 0.0)
        return out;

    // Representative native triangle edge length (scene units). sqrt(area /
    // triCount) is the side of an equal-area square per triangle — close
    // enough for the painter's pixel-size LOD test.
    out.nativeTriSpan = std::sqrt(area / double(nTri));

    // Small meshes draw full-res fast enough that an overview would only add
    // zoom popping; skip it for them.
    constexpr int kOverviewMinTris = 200000;
    if (nTri < kOverviewMinTris)
        return out;

    // Aim for ~60k cells (~120k overview triangles) regardless of source
    // size. Still trivially cheap on the QSG path (a few MB of vertices) and
    // acceptable on the QPainter fallback, while quartering the on-screen
    // block size vs the original 15k bake (~5 px instead of ~10 px cells on a
    // full-screen zoom-to-extent) — the coarse bake read as "jagged /
    // truncated" at full extent.
    constexpr int kTargetCells = 60000;
    // Clamp in DOUBLE space before narrowing: a sliver bbox (bh ~ 1e-12 —
    // plausible when a mostly-NoData DEM leaves a thin usable strip) drives
    // aspect ~1e18 and sqrt(kTargetCells * aspect) past int range. The
    // out-of-range double->int cast is UB and SATURATES on ARM64, making
    // cols = INT_MAX and the zsum allocation below ~17 GB. Bounding both
    // dims to kTargetCells keeps cols*rows <= kTargetCells^2 well inside
    // qsizetype and the grid itself never larger than intended.
    const double aspect = (bh > 0.0) ? (bw / bh) : 1.0;
    const double colsD = std::round(std::sqrt(double(kTargetCells) * aspect));
    const int cols = int(qBound(1.0, colsD, double(kTargetCells)));
    const int rows = qMax(1, int(std::round(double(kTargetCells) / double(cols))));

    const double cw = bw / double(cols);
    const double ch = bh / double(rows);
    const double ox = sceneBBox.left();
    const double oy = sceneBBox.top();
    if (cw <= 0.0 || ch <= 0.0)
        return out;

    // Accumulate by *bbox coverage*, not centroid: a cell receives every
    // triangle whose bounding box overlaps it. A large triangle therefore
    // fills all the overview cells it spans (centroid binning would fill only
    // one and leave holes under the rest), so the overview is a gap-free floor.
    QVector<double> zsum(cols * rows, 0.0);
    QVector<int> cnt(cols * rows, 0);
    for (const SceneTri &t : sceneTris) {
        const double minX = std::min({t.a.x(), t.b.x(), t.c.x()});
        const double maxX = std::max({t.a.x(), t.b.x(), t.c.x()});
        const double minY = std::min({t.a.y(), t.b.y(), t.c.y()});
        const double maxY = std::max({t.a.y(), t.b.y(), t.c.y()});
        const int ci0 = qBound(0, int((minX - ox) / cw), cols - 1);
        const int ci1 = qBound(0, int((maxX - ox) / cw), cols - 1);
        const int cj0 = qBound(0, int((minY - oy) / ch), rows - 1);
        const int cj1 = qBound(0, int((maxY - oy) / ch), rows - 1);
        for (int cj = cj0; cj <= cj1; ++cj)
            for (int ci = ci0; ci <= ci1; ++ci) {
                const int k = cj * cols + ci;
                zsum[k] += t.zAvg;
                ++cnt[k];
            }
    }

    auto cellMean = [&](int i, int j, double &out) -> bool {
        if (i < 0 || j < 0 || i >= cols || j >= rows)
            return false;
        const int k = j * cols + i;
        if (cnt[k] == 0)
            return false;
        out = zsum[k] / double(cnt[k]);
        return true;
    };
    // Corner height = mean of the up-to-4 surrounding cell means.
    auto cornerZ = [&](int i, int j) -> float {
        double s = 0.0;
        int n = 0;
        double m = 0.0;
        for (int dj = -1; dj <= 0; ++dj)
            for (int di = -1; di <= 0; ++di)
                if (cellMean(i + di, j + dj, m)) {
                    s += m;
                    ++n;
                }
        return n ? float(s / n) : 0.0f;
    };

    out.overviewTris.reserve(cols * rows * 2);
    for (int j = 0; j < rows; ++j) {
        for (int i = 0; i < cols; ++i) {
            if (cnt[j * cols + i] == 0)
                continue; // hole — emit no fill
            const double x0 = ox + i * cw, x1 = x0 + cw;
            const double y0 = oy + j * ch, y1 = y0 + ch;
            const float z00 = cornerZ(i, j);
            const float z10 = cornerZ(i + 1, j);
            const float z01 = cornerZ(i, j + 1);
            const float z11 = cornerZ(i + 1, j + 1);

            SceneTri t1;
            t1.a = QPointF(x0, y0);
            t1.b = QPointF(x1, y0);
            t1.c = QPointF(x1, y1);
            t1.z0 = z00;
            t1.z1 = z10;
            t1.z2 = z11;
            t1.zAvg = (z00 + z10 + z11) / 3.0f;
            out.overviewTris.append(t1);

            SceneTri t2;
            t2.a = QPointF(x0, y0);
            t2.b = QPointF(x1, y1);
            t2.c = QPointF(x0, y1);
            t2.z0 = z00;
            t2.z1 = z11;
            t2.z2 = z01;
            t2.zAvg = (z00 + z11 + z01) / 3.0f;
            out.overviewTris.append(t2);
        }
    }

    // Size-sorted triangle index for adaptive far-zoom culling (see the
    // header). Sort indices by descending scene-space area so the painter can
    // walk the largest cells first and stop once they fall below the on-screen
    // pixel threshold. Areas are computed into a scratch array and discarded.
    {
        QVector<float> areaTmp(nTri);
        for (int i = 0; i < nTri; ++i) {
            const SceneTri &t = sceneTris[i];
            const double ux = t.b.x() - t.a.x(), uy = t.b.y() - t.a.y();
            const double vx = t.c.x() - t.a.x(), vy = t.c.y() - t.a.y();
            areaTmp[i] = float(0.5 * std::abs(ux * vy - uy * vx));
        }
        out.trisBySizeDesc.resize(nTri);
        for (int i = 0; i < nTri; ++i)
            out.trisBySizeDesc[i] = i;
        std::sort(out.trisBySizeDesc.begin(), out.trisBySizeDesc.end(),
                  [&areaTmp](int p, int q) { return areaTmp[p] > areaTmp[q]; });
    }
    return out;
}

} // namespace

void SWMM2DMeshLayer::rebuildOverview()
{
    MeshOverviewData d = buildMeshOverviewData(m_sceneTris, m_sceneBBox);
    m_overviewTris = std::move(d.overviewTris);
    m_trisBySizeDesc = std::move(d.trisBySizeDesc);
    m_nativeTriSpan = d.nativeTriSpan;
}

void SWMM2DMeshLayer::rebuildOverviewAsync()
{
    if (m_overviewBuildRunning)
        return;
    m_overviewBuildRunning = true;
    emit overviewBuildStarted(name());

    // Snapshot the inputs. QVector is implicitly shared: the worker only
    // reads its own reference, and any concurrent GUI-thread edit (e.g.
    // applyMeshVertexZ) detaches the layer's copy first, so the worker sees
    // a consistent snapshot.
    const QVector<SceneTri> tris = m_sceneTris;
    const QRectF bbox = m_sceneBBox;

    auto *watcher = new QFutureWatcher<MeshOverviewData>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher]() {
        // result() rethrows a worker exception on the GUI thread — convert an
        // overview-build OOM into "no pyramid" instead of std::terminate.
        MeshOverviewData d;
        try {
            d = watcher->result();
        } catch (const std::exception &e) {
            watcher->deleteLater();
            m_overviewBuildRunning = false;
            qWarning("SWMM2DMeshLayer: overview (pyramid) build failed: %s", e.what());
            emit overviewBuildFinished(false);
            return;
        }
        watcher->deleteLater();
        m_overviewTris = std::move(d.overviewTris);
        m_trisBySizeDesc = std::move(d.trisBySizeDesc);
        m_nativeTriSpan = d.nativeTriSpan;
        m_overviewBuildRunning = false;
        emit overviewBuildFinished(true);
        // Both pipelines redraw with the fresh pyramid.
        if (m_graphicsItem)
            m_graphicsItem->geometryChanged();
        emit repaintRequested();
    });
    watcher->setFuture(
        QtConcurrent::run([tris, bbox]() { return buildMeshOverviewData(tris, bbox); }));
}

// MeshSpatialGrid — definitions live in src/layers/meshspatialgrid.cpp so
// the spatial-index logic can be unit-tested without linking the whole
// layer. See include/layers/meshspatialgrid.h for the storage layout and
// threading contract.

// ---------------------------------------------------------------------------
// OpenSWMMVisLayer interface
// ---------------------------------------------------------------------------

void SWMM2DMeshLayer::setActiveMesh(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    emit activeMeshChanged(m_active);
    emit repaintRequested();
}

void SWMM2DMeshLayer::setQsgOwnsRendering(bool own)
{
    if (m_qsgOwnsRendering == own)
        return;
    m_qsgOwnsRendering = own;
    // Both pipelines need a repaint: the CPU item must clear (or redraw)
    // and the canvas must regrab the QSG frame.
    if (m_graphicsItem)
        m_graphicsItem->geometryChanged();
    emit repaintRequested();
}

// ---------------------------------------------------------------------------
// Slice §V.VA — mesh-editing foundation
// ---------------------------------------------------------------------------

void SWMM2DMeshLayer::resizeBCsToMesh()
{
    // NB: `slots` is a Qt keyword macro — pick a different local name.
    const int nt = m_mesh.triangles.size();
    const int nslots = mesh::edgeSlotCount(nt);
    if (m_bc.size() != nslots) {
        m_bc.resize(nslots);
        // Default-constructed MeshEdgeBC == Wall + zero params + empty group.
    }

    // Precompute boundary status from triangle adjacency — logic lives in
    // buildBoundaryFlags so the deferred background build shares it.
    m_isBoundary = buildBoundaryFlags(m_mesh);
    m_boundaryGraph = mesh::MeshBoundaryGraph();
    m_boundaryGraphValid = false;
    ++m_bcRevision;
    refreshSublayerLegendInputs();
}

const QVector<qint32> &SWMM2DMeshLayer::bcSceneEdges() const
{
    if (m_bcSceneEdgesBcRev == m_bcRevision && m_bcSceneEdgesGeomRev == m_geomRevision)
        return m_bcSceneEdges;

    m_bcSceneEdges.clear();
    // Same guard the renderer applies: a short/absent slot vector means the
    // heavy geometry has not landed yet, and every edge is *unknown* rather
    // than Wall.
    if (m_sceneEdgeSlot.size() == m_sceneEdges.size() && !m_bc.isEmpty()) {
        for (qint32 i = 0; i < m_sceneEdgeSlot.size(); ++i) {
            const qint32 slot = m_sceneEdgeSlot[i];
            if (slot >= 0 && slot < m_bc.size() && int(m_bc[slot].type) > 0)
                m_bcSceneEdges.append(i);
        }
    }
    m_bcSceneEdgesBcRev = m_bcRevision;
    m_bcSceneEdgesGeomRev = m_geomRevision;
    return m_bcSceneEdges;
}

void SWMM2DMeshLayer::scheduleLegendInputRefresh()
{
    if (m_legendRefreshQueued)
        return;
    m_legendRefreshQueued = true;
    QMetaObject::invokeMethod(
        this,
        [this]() {
            m_legendRefreshQueued = false;
            refreshSublayerLegendInputs();
        },
        Qt::QueuedConnection);
}

void SWMM2DMeshLayer::refreshSublayerLegendInputs()
{
    if (m_meshBcSublayer) {
        QSet<int> present;
        for (const auto &bc : m_bc) {
            present.insert(int(bc.type));
            // All seven seen — nothing left to learn from the rest of the scan.
            if (present.size() >= OpenSWMM::Render::MeshBcStyle::kBcTypeCount)
                break;
        }
        m_meshBcSublayer->setBcTypesPresent(present);
        // The Wall legend row previews the wireframe width (Wall edges ARE
        // the wireframe).
        if (m_meshEdgeSublayer && m_meshEdgeSublayer->edgeStyle())
            m_meshBcSublayer->setWallLegendWidthPx(m_meshEdgeSublayer->edgeStyle()->lineWidthPx());
    }

    if (m_meshFillSublayer) {
        const auto *st = m_meshFillSublayer->fillStyle();
        const QByteArray key = st ? st->colorByAttributeKey() : QByteArray();
        bool hasData = true;
        double lo = 0.0, hi = 0.0;
        if (st && !st->colorsByElevation())
            hasData = cellAttributeRange(key, &lo, &hi);
        m_meshFillSublayer->setAttributeHasData(hasData);

        // The legend and the style panel are const and context-free, so the
        // model supplies what they list: the categories actually present (one
        // row each, with cell counts) for a categorical attribute, or the
        // observed span and a strided sample (quantile / natural-breaks edges)
        // for a numeric one. cellAttributeValues() was just primed for this key
        // by cellAttributeRange() above, so the scans run over a warm cache.
        QVector<int> present;
        QHash<int, int> counts;
        QStringList names;
        if (st && st->colorsByCategory()) {
            const QVector<float> &vals = cellAttributeValues(key);
            for (int i = 0; i < vals.size(); ++i) {
                // One count per CELL: a quad is two fan entries with the same cell.
                if (i > 0 && m_sceneTris[i].cell == m_sceneTris[i - 1].cell)
                    continue;
                if (std::isfinite(vals[i]))
                    counts[int(std::lround(vals[i]))] += 1;
            }
            present = QVector<int>(counts.keyBegin(), counts.keyEnd());
            std::sort(present.begin(), present.end());
            names = cellAttributeCategoryNames(key);
            m_meshFillSublayer->setAttributeRange(0.0, 0.0, false);
            m_meshFillSublayer->setAttributeSamples({});
        } else if (st && st->colorsByElevation()) {
            const bool hasElev = !m_sceneTris.isEmpty() && std::isfinite(zMin()) &&
                                 std::isfinite(zMax()) && zMax() >= zMin();
            m_meshFillSublayer->setAttributeRange(zMin(), zMax(), hasElev);
            m_meshFillSublayer->setAttributeSamples(hasElev ? elevationSamples()
                                                            : QVector<double>{});
        } else if (st) {
            m_meshFillSublayer->setAttributeRange(lo, hi, hasData);
            m_meshFillSublayer->setAttributeSamples(hasData ? cellAttributeSamples(key)
                                                            : QVector<double>{});
        }
        m_meshFillSublayer->setCategoriesPresent(present);
        m_meshFillSublayer->setCategoryNames(names);
        m_meshFillSublayer->setCategoryCounts(counts);

        if (auto *us = UnitSystem::instance())
            m_meshFillSublayer->setDepthUnitLabel(us->depthLabel());
    }
}

// ---------------------------------------------------------------------------
// Per-cell attribute coloring — values flow through mesh::cellParamValue()
// so a parameter added to the registry lights up here for free.
// ---------------------------------------------------------------------------

const QVector<float> &SWMM2DMeshLayer::cellAttributeValues(const QByteArray &key) const
{
    const bool hit = m_attrCacheKey == key && m_attrCacheGeomRev == m_geomRevision &&
                     m_attrCacheAttrRev == m_attrRevision;
    if (hit)
        return m_attrCacheVals;

    m_attrCacheKey = key;
    m_attrCacheGeomRev = m_geomRevision;
    m_attrCacheAttrRev = m_attrRevision;
    m_attrCacheVals.clear();
    m_attrCacheHasData = false;
    m_attrCacheMin = 0.0;
    m_attrCacheMax = 0.0;

    // The value of one cell, for every catalog key: a registry parameter, a
    // derived cell-table column (Area, Vertices, coupledCount) or a collected
    // string category (tag, ownership text, …), where category i is index i of
    // cellAttributeCategoryNames(key) and an empty text is NaN.
    std::function<double(int)> valueOf;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (isCollectedCategoryKey(key)) {
        const QStringList names = cellAttributeCategoryNames(key);
        QHash<QString, int> index;
        for (int i = 0; i < names.size(); ++i)
            index.insert(names[i], i);
        valueOf = [this, key, index, nan](int cell) {
            const int i = index.value(cellCategoryText(key, cell), -1);
            return i < 0 ? nan : double(i);
        };
    } else if (key == "Area") {
        valueOf = [this](int cell) { return mesh::triangleArea(m_mesh, cell); };
    } else if (key == "coupledCount") {
        QHash<int, int> counts;
        for (const mesh::CellCoupling &c : m_mesh.cellCouplings)
            if (c.tri >= 0 && !c.nodeId.isEmpty())
                counts[c.tri] += 1;
        valueOf = [counts](int cell) { return double(counts.value(cell, 0)); };
    } else if (mesh::cellParamSpec(key)) {
        valueOf = [this, key](int cell) { return mesh::cellParamValue(m_mesh, cell, key); };
    } else {
        return m_attrCacheVals; // unknown key
    }

    // Parallel to m_sceneTris — the sub-triangle fan, which skips degenerate
    // cells and holds two entries per quad. Each fan entry carries its
    // cell's value (SceneTri::cell); indexing by mesh cell index here would
    // silently shift every color.
    m_attrCacheVals.reserve(m_sceneTris.size());

    double lo = std::numeric_limits<double>::max();
    double hi = -std::numeric_limits<double>::max();

    for (const SceneTri &st : m_sceneTris) {
        // The range is taken from the stored float, not the double it came
        // from: the renderer compares the float against the range, and a
        // double minimum would leave its own smallest cell below the range.
        const float v = float(valueOf(st.cell));
        m_attrCacheVals.append(v);
        if (std::isfinite(v)) {
            if (double(v) < lo)
                lo = double(v);
            if (double(v) > hi)
                hi = double(v);
            m_attrCacheHasData = true;
        }
    }

    if (m_attrCacheHasData) {
        m_attrCacheMin = lo;
        m_attrCacheMax = hi;
    }
    return m_attrCacheVals;
}

QStringList SWMM2DMeshLayer::cellTagCategories() const
{
    QSet<QString> seen;
    for (const auto &t : m_mesh.triangles)
        if (!t.tag.isEmpty())
            seen.insert(t.tag);
    QStringList tags(seen.cbegin(), seen.cend());
    tags.sort();
    return tags;
}

bool SWMM2DMeshLayer::isCollectedCategoryKey(const QByteArray &key)
{
    return key == "tag" || key == "Vertices" || key == "ownerSource" || key == "infilOrigin" ||
           key == "infilDestination";
}

QString SWMM2DMeshLayer::cellCategoryText(const QByteArray &key, int cell) const
{
    if (cell < 0 || cell >= m_mesh.triangles.size())
        return {};
    if (key == "tag")
        return m_mesh.triangles[cell].tag;
    if (key == "Vertices")
        return m_mesh.triangles[cell].vertexCount() == 4 ? tr("Quad") : tr("Triangle");
    if (key == "ownerSource")
        return OpenSWMM::Render::cellOwnerSourceText(m_mesh, cell);
    if (key == "infilOrigin")
        return OpenSWMM::Render::cellInfilOriginText(m_mesh, cell);
    if (key == "infilDestination")
        return OpenSWMM::Render::cellInfilDestinationText(m_mesh, cell);
    return {};
}

QStringList SWMM2DMeshLayer::cellAttributeCategoryNames(const QByteArray &key) const
{
    if (const mesh::CellParamSpec *spec = mesh::cellParamSpec(key))
        return spec->kind == mesh::CellParamSpec::Kind::Enum ? spec->enumLabels : QStringList();
    if (key == "tag")
        return cellTagCategories();
    if (key == "Vertices")
        return {tr("Triangle"), tr("Quad")}; // fixed order: 0 = triangle, 1 = quad
    if (!isCollectedCategoryKey(key))
        return {};
    QSet<QString> seen;
    for (int cell = 0; cell < m_mesh.triangles.size(); ++cell) {
        const QString text = cellCategoryText(key, cell);
        if (!text.isEmpty())
            seen.insert(text);
    }
    QStringList names(seen.cbegin(), seen.cend());
    names.sort();
    return names;
}

bool SWMM2DMeshLayer::cellAttributeRange(const QByteArray &key, double *vMin, double *vMax) const
{
    cellAttributeValues(key); // populates the cache + range
    if (!m_attrCacheHasData)
        return false;
    if (vMin)
        *vMin = m_attrCacheMin;
    if (vMax)
        *vMax = m_attrCacheMax;
    return true;
}

QVector<double> SWMM2DMeshLayer::cellAttributeSamples(const QByteArray &key, int maxSamples) const
{
    const QVector<float> &vals = cellAttributeValues(key);
    QVector<double> out;
    const int n = vals.size();
    if (n == 0)
        return out;

    // Same striding contract as elevationSamples(): the classification editor
    // resamples on every keystroke, so a multi-million-cell mesh must not walk
    // the whole vector.
    const int cap = std::max(1, maxSamples);
    const int step = (n > cap) ? (n + cap - 1) / cap : 1;
    out.reserve((n + step - 1) / step);
    for (int i = 0; i < n; i += step) {
        const double v = double(vals[i]);
        if (std::isfinite(v))
            out.push_back(v);
    }
    return out;
}

void SWMM2DMeshLayer::rebuildVertexAdjacency()
{
    // Logic lives in buildVertexAdjacency so the deferred background build
    // (finishSceneGeometryAsync) shares it.
    buildVertexAdjacency(m_mesh, m_vertTriPtr, m_vertTriIdx);
}

int SWMM2DMeshLayer::pickVertexAt(double sx, double sy, double tolPx, double pxPerSceneUnit) const
{
    if (m_sceneNodes.isEmpty() || pxPerSceneUnit <= 0.0)
        return -1;
    const double tolScene = tolPx / pxPerSceneUnit;
    const double tolSq = tolScene * tolScene;
    int best = -1;
    double bestSq = tolSq;
    for (int i = 0; i < m_sceneNodes.size(); ++i) {
        const double dx = m_sceneNodes[i].pt.x() - sx;
        const double dy = m_sceneNodes[i].pt.y() - sy;
        const double d2 = dx * dx + dy * dy;
        if (d2 <= bestSq) {
            bestSq = d2;
            best = i;
        }
    }
    return best;
}

int SWMM2DMeshLayer::pickEdgeAt(double sx, double sy, double tolPx, double pxPerSceneUnit,
                                bool boundaryOnly) const
{
    if (m_sceneNodes.isEmpty() || pxPerSceneUnit <= 0.0)
        return -1;
    const double tolScene = tolPx / pxPerSceneUnit;
    const double tolSq = tolScene * tolScene;

    const int nt = m_mesh.triangles.size();
    int best = -1;
    double bestSq = tolSq;
    for (int t = 0; t < nt; ++t) {
        const auto &tri = m_mesh.triangles[t];
        if (!cellVerticesValid(tri, m_sceneNodes.size()))
            continue;

        // Edge local e = (v[(e+1)%nv], v[(e+2)%nv]) — engine convention.
        const int nv = tri.vertexCount();
        for (int e = 0; e < nv; ++e) {
            const int flat = mesh::edgeSlot(t, e);
            if (boundaryOnly && (flat >= m_isBoundary.size() || !m_isBoundary[flat]))
                continue;
            int va = -1, vb = -1;
            mesh::edgeEndpoints(tri, e, va, vb);
            const QPointF &a = m_sceneNodes[va].pt;
            const QPointF &b = m_sceneNodes[vb].pt;
            const double dx = b.x() - a.x();
            const double dy = b.y() - a.y();
            const double lenSq = dx * dx + dy * dy;
            if (lenSq <= 0.0)
                continue;
            double u = ((sx - a.x()) * dx + (sy - a.y()) * dy) / lenSq;
            u = qBound(0.0, u, 1.0);
            const double px = a.x() + u * dx;
            const double py = a.y() + u * dy;
            const double ex = sx - px, ey = sy - py;
            const double d2 = ex * ex + ey * ey;
            if (d2 <= bestSq) {
                bestSq = d2;
                best = flat;
            }
        }
    }
    return best;
}

int SWMM2DMeshLayer::locateTriangleAt(double sx, double sy) const
{
    const int st = locateSceneTriAt(sx, sy);
    return st < 0 ? -1 : m_sceneTris[st].cell;
}

int SWMM2DMeshLayer::locateSceneTriAt(double sx, double sy) const
{
    // Bbox cull + barycentric point-in-triangle test for one fan triangle
    // index (a quad is hit through either of its two sub-triangles).
    auto hits = [&](int t) -> bool {
        const SceneTri &tri = m_sceneTris[t];
        const double minX = std::min({tri.a.x(), tri.b.x(), tri.c.x()});
        const double maxX = std::max({tri.a.x(), tri.b.x(), tri.c.x()});
        if (sx < minX || sx > maxX)
            return false;
        const double minY = std::min({tri.a.y(), tri.b.y(), tri.c.y()});
        const double maxY = std::max({tri.a.y(), tri.b.y(), tri.c.y()});
        if (sy < minY || sy > maxY)
            return false;

        // Barycentric in (sx,sy):
        const double v0x = tri.c.x() - tri.a.x(), v0y = tri.c.y() - tri.a.y();
        const double v1x = tri.b.x() - tri.a.x(), v1y = tri.b.y() - tri.a.y();
        const double v2x = sx - tri.a.x(), v2y = sy - tri.a.y();
        const double d00 = v0x * v0x + v0y * v0y;
        const double d01 = v0x * v1x + v0y * v1y;
        const double d11 = v1x * v1x + v1y * v1y;
        const double d20 = v2x * v0x + v2y * v0y;
        const double d21 = v2x * v1x + v2y * v1y;
        const double denom = d00 * d11 - d01 * d01;
        if (denom == 0.0)
            return false;
        const double u = (d11 * d20 - d01 * d21) / denom;
        const double v = (d00 * d21 - d01 * d20) / denom;
        const double w = 1.0 - u - v;
        // Tolerate tiny negative on the boundary.
        return (u >= -1e-9 && v >= -1e-9 && w >= -1e-9);
    };

    // Fast path: the spatial grid (already built for paint culling) narrows the
    // search to the one cell containing the point — O(candidates) instead of a
    // full O(n) scan. The containing triangle is guaranteed to be in that cell.
    if (!m_triGrid.isEmpty()) {
        const int *b = nullptr, *e = nullptr;
        m_triGrid.candidatesAtPoint(sx, sy, b, e);
        for (const int *p = b; p < e; ++p)
            if (hits(*p))
                return *p;
        return -1;
    }

    // Fallback: linear scan when the grid isn't built (e.g. degenerate mesh).
    const int nt = m_sceneTris.size();
    for (int t = 0; t < nt; ++t)
        if (hits(t))
            return t;
    return -1;
}

int SWMM2DMeshLayer::pickCellAt(const QPointF &scenePt) const
{
    return locateTriangleAt(scenePt.x(), scenePt.y());
}

namespace
{

/*! Scene-space area centroid of the fan [first, last) of one cell — the
 *  triangle centroid for a single entry, the area-weighted centroid of the
 *  two sub-triangles for a quad.
 * @param[in] tris Stable finite scene-fan vector.
 * @param[in] first,last Nonempty valid half-open range for one cell.
 * @return One triangle centroid or absolute-area weighted fan centroid; zero total area falls back to first triangle centroid. Native scene units, no reprojection/allocation.
 */
QPointF fanCentroid(const QVector<SWMM2DMeshLayer::SceneTri> &tris, int first, int last)
{
    double ax = 0.0, ay = 0.0, aSum = 0.0;
    for (int i = first; i < last; ++i) {
        const auto &t = tris[i];
        const double ux = t.b.x() - t.a.x(), uy = t.b.y() - t.a.y();
        const double vx = t.c.x() - t.a.x(), vy = t.c.y() - t.a.y();
        const double area = 0.5 * std::abs(ux * vy - uy * vx);
        const double cx = (t.a.x() + t.b.x() + t.c.x()) / 3.0;
        const double cy = (t.a.y() + t.b.y() + t.c.y()) / 3.0;
        if (last - first == 1)
            return QPointF(cx, cy);
        ax += area * cx;
        ay += area * cy;
        aSum += area;
    }
    if (aSum > 0.0)
        return QPointF(ax / aSum, ay / aSum);
    const auto &t = tris[first];
    return QPointF((t.a.x() + t.b.x() + t.c.x()) / 3.0, (t.a.y() + t.b.y() + t.c.y()) / 3.0);
}

} // namespace

QVector<int> SWMM2DMeshLayer::pickCellsInRect(const QRectF &sceneRect) const
{
    QVector<int> hits;
    if (sceneRect.isNull() || m_sceneTris.isEmpty())
        return hits;
    hits.reserve(m_sceneTris.size() / 4);
    const int nc = m_cellSceneStart.size() - 1;
    for (int c = 0; c < nc; ++c) {
        const int first = m_cellSceneStart[c], last = m_cellSceneStart[c + 1];
        if (first >= last)
            continue; // degenerate cell — no fan
        if (sceneRect.contains(fanCentroid(m_sceneTris, first, last)))
            hits.push_back(c);
    }
    return hits;
}

QVector<int> SWMM2DMeshLayer::pickCellsInPolygon(const QPolygonF &scenePoly) const
{
    QVector<int> hits;
    if (scenePoly.size() < 3 || m_sceneTris.isEmpty())
        return hits;
    hits.reserve(m_sceneTris.size() / 4);
    const int nc = m_cellSceneStart.size() - 1;
    for (int c = 0; c < nc; ++c) {
        const int first = m_cellSceneStart[c], last = m_cellSceneStart[c + 1];
        if (first >= last)
            continue;
        if (scenePoly.containsPoint(fanCentroid(m_sceneTris, first, last), Qt::OddEvenFill))
            hits.push_back(c);
    }
    return hits;
}

QVector<double> SWMM2DMeshLayer::elevationSamples(int maxSamples) const
{
    const int nv = m_mesh.vertices.size();
    QVector<double> out;
    if (nv == 0)
        return out;

    // Stride so very large meshes stay responsive under a "resample" click;
    // step 1 (every vertex) for small meshes.
    const int cap = std::max(1, maxSamples);
    const int step = (nv > cap) ? (nv + cap - 1) / cap : 1;
    out.reserve((nv + step - 1) / step);
    for (int i = 0; i < nv; i += step) {
        const double z = m_mesh.vertices[i].z;
        if (std::isfinite(z))
            out.push_back(z);
    }
    return out;
}

double SWMM2DMeshLayer::sampleZAt(double sx, double sy) const
{
    const int t = locateSceneTriAt(sx, sy);
    if (t < 0)
        return std::numeric_limits<double>::quiet_NaN();
    const SceneTri &tri = m_sceneTris[t];
    // Recompute barycentric weights and blend Z (planar per sub-triangle —
    // the engine's storage model for a quad; never bilinear).
    const double v0x = tri.c.x() - tri.a.x(), v0y = tri.c.y() - tri.a.y();
    const double v1x = tri.b.x() - tri.a.x(), v1y = tri.b.y() - tri.a.y();
    const double v2x = sx - tri.a.x(), v2y = sy - tri.a.y();
    const double d00 = v0x * v0x + v0y * v0y;
    const double d01 = v0x * v1x + v0y * v1y;
    const double d11 = v1x * v1x + v1y * v1y;
    const double d20 = v2x * v0x + v2y * v0y;
    const double d21 = v2x * v1x + v2y * v1y;
    const double denom = d00 * d11 - d01 * d01;
    if (denom == 0.0)
        return std::numeric_limits<double>::quiet_NaN();
    const double u = (d11 * d20 - d01 * d21) / denom;
    const double v = (d00 * d21 - d01 * d20) / denom;
    const double w = 1.0 - u - v;
    // Weights: a→w, b→v, c→u (mirrors the v0/v1 construction above).
    return w * tri.z0 + v * tri.z1 + u * tri.z2;
}

const mesh::MeshBoundaryGraph &SWMM2DMeshLayer::boundaryGraph()
{
    // Progressive load: m_isBoundary is still empty, so building now would
    // cache an empty graph forever. Stay invalid and retry after
    // sceneGeometryReady() refills the flags.
    if (!m_sceneGeomComplete)
        return m_boundaryGraph;
    if (!m_boundaryGraphValid) {
        m_boundaryGraph = mesh::MeshBoundaryGraph::build(m_mesh, m_isBoundary);
        m_boundaryGraphValid = true;
    }
    return m_boundaryGraph;
}

bool SWMM2DMeshLayer::isBoundaryEdge(int triIdx, int edgeLocal) const
{
    if (triIdx < 0 || edgeLocal < 0 || edgeLocal >= mesh::kEdgeStride)
        return false;
    const int flat = mesh::edgeSlot(triIdx, edgeLocal);
    if (flat < 0 || flat >= m_isBoundary.size())
        return false;
    return m_isBoundary[flat]; // a triangle's slot 3 is never flagged
}

bool SWMM2DMeshLayer::applyMeshVertexZ(int vertexIdx, double z)
{
    if (vertexIdx < 0 || vertexIdx >= m_mesh.vertices.size())
        return false;
    if (m_mesh.vertices[vertexIdx].z == z)
        return true;
    m_mesh.vertices[vertexIdx].z = z;

    // Incremental update. Changing an elevation moves nothing in XY, so the
    // spatial grids, triangle/edge bounding boxes, the area-based size-sorted
    // LOD index and the overview *cell layout* are all unchanged. We only need
    // to refresh the z-dependent fields of the elements incident to this
    // vertex — O(incident) — instead of the full O(N) rebuildSceneGeometry(),
    // which on a multi-million-cell mesh turned one edit (or one per selected
    // vertex) into a multi-second stall. Falls back to a full rebuild if the
    // scene caches aren't in the expected shape (cell → fan map missing).
    // A quad's fan is rewritten whole: its diagonal follows the elevation
    // ordering of its corners (mesh::cellGeom), so a z edit may flip it.
    const bool canIncremental = m_cellSceneStart.size() == m_mesh.triangles.size() + 1 &&
                                vertexIdx < m_sceneNodes.size() &&
                                (vertexIdx + 1) < m_vertTriPtr.size();
    if (canIncremental) {
        m_sceneNodes[vertexIdx].z = float(z);
        const int beg = m_vertTriPtr[vertexIdx];
        const int end = m_vertTriPtr[vertexIdx + 1];
        for (int k = beg; k < end; ++k) {
            const int ti = m_vertTriIdx[k];
            if (ti < 0 || ti + 1 >= m_cellSceneStart.size())
                continue;
            const int first = m_cellSceneStart[ti], last = m_cellSceneStart[ti + 1];
            if (first >= last)
                continue; // skipped as degenerate
            SceneTri fan[2];
            const int n =
                writeCellSceneTris(m_mesh, [&](int v) { return m_sceneNodes[v].pt; }, ti, fan);
            for (int s = 0; s < n && first + s < last; ++s)
                m_sceneTris[first + s] = fan[s];
        }
        // Keep the elevation range a valid superset (expand only). A loosened
        // range slightly compresses the color ramp until the next full
        // rebuild; re-tightening exactly would cost O(N). Incident mesh edges'
        // slope styling and the far-zoom overview color are left until the
        // next full rebuild (both are secondary to the fill/hillshade update).
        if (z < m_zMin)
            m_zMin = z;
        if (z > m_zMax)
            m_zMax = z;
    } else if (!m_sceneGeomComplete) {
        // Progressive load still finishing (no adjacency yet) — refresh the
        // light caches only; the background build delivers the rest.
        rebuildSceneGeometryLight();
        finishSceneGeometryAsync();
    } else {
        rebuildSceneGeometry();
    }

    // The renderer caches shaded per-triangle RGB, isobands and isolines behind
    // a geomRevision-keyed check (SWMM2DMeshQSGRenderer). The incremental
    // branch above changes z0/z1/z2/zAvg — the exact inputs to the hillshade —
    // without going through rebuildSceneGeometry(), which is where the bump
    // normally lives. Without this the caches report a hit and re-upload the
    // pre-edit colors: repaintRequested fires, the frame redraws, and the
    // shading does not change. Unconditional (the rebuild branches bump too);
    // a redundant increment costs nothing but a cache miss.
    ++m_geomRevision;
    invalidateSurfaceOwnership();

    emit attributeChanged(mesh::MeshObjectRef::vertex(m_sourcePath, vertexIdx).name);
    emit repaintRequested();
    return true;
}

bool SWMM2DMeshLayer::applyMeshEdgeBC(int triIdx, int edgeLocal, const mesh::MeshEdgeBC &bc)
{
    if (triIdx < 0 || edgeLocal < 0)
        return false;
    if (triIdx >= m_mesh.triangles.size())
        return false;
    if (edgeLocal >= m_mesh.triangles[triIdx].vertexCount())
        return false;
    const int flat = mesh::edgeSlot(triIdx, edgeLocal);
    if (flat >= m_bc.size())
        return false;
    if (m_bc[flat] == bc)
        return true;
    m_bc[flat] = bc;
    ++m_bcRevision;
    scheduleLegendInputRefresh();
    emit attributeChanged(mesh::MeshObjectRef::edge(m_sourcePath, triIdx, edgeLocal).name);
    emit repaintRequested();
    return true;
}

QPair<int, int> SWMM2DMeshLayer::findEdgeNeighbour(int triIdx, int edgeLocal) const
{
    if (triIdx < 0 || edgeLocal < 0)
        return {-1, -1};
    if (triIdx >= m_mesh.triangles.size())
        return {-1, -1};
    // Progressive load — adjacency not built yet (deferred heavy geometry).
    if (m_vertTriPtr.size() != m_mesh.vertices.size() + 1)
        return {-1, -1};
    const auto &tri = m_mesh.triangles[triIdx];
    if (edgeLocal >= tri.vertexCount())
        return {-1, -1};
    // Local edge convention matches resizeBCsToMesh's edge-use scan
    // (mesh::edgeEndpoints): edge k = (v[(k+1)%nv], v[(k+2)%nv]).
    int va = -1, vb = -1;
    mesh::edgeEndpoints(tri, edgeLocal, va, vb);
    if (va < 0 || vb < 0 || va >= m_vertTriPtr.size() - 1)
        return {-1, -1};
    // Walk cells incident to va; the neighbor must also be incident to vb.
    const int beg = m_vertTriPtr[va];
    const int end = m_vertTriPtr[va + 1];
    for (int k = beg; k < end; ++k) {
        const int t2 = m_vertTriIdx[k];
        if (t2 == triIdx || t2 < 0 || t2 >= m_mesh.triangles.size())
            continue;
        const auto &t = m_mesh.triangles[t2];
        // Edge (va, vb) in t2 — direction doesn't matter.
        const int nv2 = t.vertexCount();
        for (int e2 = 0; e2 < nv2; ++e2) {
            int a2 = -1, b2 = -1;
            mesh::edgeEndpoints(t, e2, a2, b2);
            if ((a2 == va && b2 == vb) || (a2 == vb && b2 == va))
                return {t2, e2};
        }
    }
    return {-1, -1}; // boundary edge — no neighbor
}

bool SWMM2DMeshLayer::applyMeshEdgeConveyance(int triIdx, int edgeLocal, double conveyance)
{
    if (triIdx < 0 || edgeLocal < 0)
        return false;
    if (triIdx >= m_mesh.triangles.size())
        return false;
    if (edgeLocal >= m_mesh.triangles[triIdx].vertexCount())
        return false;
    if (!(conveyance >= 0.0 && conveyance <= 1.0))
        return false;
    const int flat = mesh::edgeSlot(triIdx, edgeLocal);
    if (flat >= m_bc.size())
        return false;

    bool changed = false;
    if (m_bc[flat].conveyance != conveyance) {
        m_bc[flat].conveyance = conveyance;
        changed = true;
    }
    // Mirror to the neighbor slot when this is an interior edge — keeps
    // the GUI in sync with the engine's symmetry invariant (the engine's
    // post-parse drain does the same thing).
    const auto nbr = findEdgeNeighbour(triIdx, edgeLocal);
    if (nbr.first >= 0 && nbr.second >= 0) {
        const int nflat = mesh::edgeSlot(nbr.first, nbr.second);
        if (nflat < m_bc.size() && m_bc[nflat].conveyance != conveyance) {
            m_bc[nflat].conveyance = conveyance;
            changed = true;
        }
    }
    if (!changed)
        return true;
    emit attributeChanged(mesh::MeshObjectRef::edge(m_sourcePath, triIdx, edgeLocal).name);
    emit repaintRequested();
    return true;
}

void SWMM2DMeshLayer::setHighlightedVertices(const QSet<int> &indices)
{
    if (m_selVertices == indices)
        return;
    m_selVertices = indices;
    emit repaintRequested();
}

void SWMM2DMeshLayer::setHighlightedEdges(const QSet<int> &flatIndices)
{
    if (m_selEdges == flatIndices)
        return;
    m_selEdges = flatIndices;
    emit repaintRequested();
}

void SWMM2DMeshLayer::setHighlightedTriangles(const QSet<int> &indices)
{
    if (m_selTriangles == indices)
        return;
    m_selTriangles = indices;
    emit repaintRequested();
}

bool SWMM2DMeshLayer::applyMeshVertexTag(int vertexIdx, const QString &tag)
{
    if (vertexIdx < 0 || vertexIdx >= m_mesh.vertices.size())
        return false;
    if (m_mesh.vertices[vertexIdx].tag == tag)
        return true;
    m_mesh.vertices[vertexIdx].tag = tag;
    emit attributeChanged(mesh::MeshObjectRef::vertex(m_sourcePath, vertexIdx).name);
    emit repaintRequested();
    return true;
}

bool SWMM2DMeshLayer::applyMeshVertexCoupledNode(int vertexIdx, const QString &node)
{
    if (vertexIdx < 0 || vertexIdx >= m_mesh.vertices.size())
        return false;
    if (m_mesh.vertices[vertexIdx].coupledNode == node)
        return true;
    m_mesh.vertices[vertexIdx].coupledNode = node;
    // Clearing the coupling resets Cd/Area so a re-coupled vertex starts
    // from the documented engine defaults.
    if (node.isEmpty()) {
        m_mesh.vertices[vertexIdx].couplingCd = 0.65;
        m_mesh.vertices[vertexIdx].couplingArea = 1.0;
        m_mesh.vertices[vertexIdx].couplingCdSet = true;
        m_mesh.vertices[vertexIdx].couplingAreaSet = true;
    }
    // The scene node "tagged" flag tracks coupling — repaint so the
    // SWMM-coupled-vertex glyph reflects the change.
    if (vertexIdx < m_sceneNodes.size())
        m_sceneNodes[vertexIdx].tagged = !node.isEmpty();
    emit attributeChanged(mesh::MeshObjectRef::vertex(m_sourcePath, vertexIdx).name);
    emit repaintRequested();
    return true;
}

QVector<mesh::CellCoupling>
SWMM2DMeshLayer::applyCellCouplings(const QVector<mesh::CellCoupling> &rows)
{
    QVector<mesh::CellCoupling> previous = m_mesh.cellCouplings;
    QVector<mesh::CellCoupling> cleaned;
    cleaned.reserve(rows.size());
    for (const mesh::CellCoupling &cc : rows) {
        if (cc.tri < 0 || cc.tri >= m_mesh.triangles.size())
            continue;
        if (cc.nodeId.isEmpty())
            continue;
        cleaned.append(cc);
    }
    m_mesh.cellCouplings = cleaned;
    ++m_attrRevision; // Coupling edits must rebuild static overlays even with a selection change.
    emit meshEditsChanged();
    emit repaintRequested();
    return previous;
}

bool SWMM2DMeshLayer::applyMeshVertexCouplingCd(int vertexIdx, double cd)
{
    if (vertexIdx < 0 || vertexIdx >= m_mesh.vertices.size())
        return false;
    if (m_mesh.vertices[vertexIdx].coupledNode.isEmpty())
        return false;
    if (!(cd > 0.0))
        return false;
    // An explicit value authors the token even when it equals the default.
    if (m_mesh.vertices[vertexIdx].couplingCd == cd && m_mesh.vertices[vertexIdx].couplingCdSet)
        return true;
    m_mesh.vertices[vertexIdx].couplingCd = cd;
    m_mesh.vertices[vertexIdx].couplingCdSet = true;
    emit attributeChanged(mesh::MeshObjectRef::vertex(m_sourcePath, vertexIdx).name);
    return true;
}

bool SWMM2DMeshLayer::applyMeshVertexCouplingAuthored(int vertexIdx, bool cdSet, bool areaSet)
{
    if (vertexIdx < 0 || vertexIdx >= m_mesh.vertices.size())
        return false;
    mesh::MeshVertex &v = m_mesh.vertices[vertexIdx];
    if (v.couplingCdSet == cdSet && v.couplingAreaSet == areaSet)
        return true;
    v.couplingCdSet = cdSet;
    v.couplingAreaSet = areaSet;
    emit attributeChanged(mesh::MeshObjectRef::vertex(m_sourcePath, vertexIdx).name);
    return true;
}

bool SWMM2DMeshLayer::applyMeshVertexCouplingArea(int vertexIdx, double area)
{
    if (vertexIdx < 0 || vertexIdx >= m_mesh.vertices.size())
        return false;
    if (m_mesh.vertices[vertexIdx].coupledNode.isEmpty())
        return false;
    if (!(area > 0.0))
        return false;
    if (m_mesh.vertices[vertexIdx].couplingArea == area &&
        m_mesh.vertices[vertexIdx].couplingAreaSet)
        return true;
    m_mesh.vertices[vertexIdx].couplingArea = area;
    m_mesh.vertices[vertexIdx].couplingAreaSet = true;
    emit attributeChanged(mesh::MeshObjectRef::vertex(m_sourcePath, vertexIdx).name);
    return true;
}

bool SWMM2DMeshLayer::applyMeshTriangleMannings(int triIdx, double mannings)
{
    if (triIdx < 0 || triIdx >= m_mesh.triangles.size())
        return false;
    if (!(mannings > 0.0))
        return false;
    if (m_mesh.triangles[triIdx].mannings == mannings)
        return true;
    m_mesh.triangles[triIdx].mannings = mannings;
    ++m_attrRevision;
    scheduleLegendInputRefresh();
    emit attributeChanged(mesh::MeshObjectRef::cell(m_sourcePath, triIdx).name);
    emit repaintRequested();
    return true;
}

bool SWMM2DMeshLayer::clearMeshTriangleParam(int triIdx, const QByteArray &key)
{
    if (triIdx < 0 || triIdx >= m_mesh.triangles.size() ||
        (key != "mannings" && key != "initDepth" && key != "initHgl"))
        return false;
    double &value = key == "mannings"    ? m_mesh.triangles[triIdx].mannings
                    : key == "initDepth" ? m_mesh.triangles[triIdx].initDepth
                                         : m_mesh.triangles[triIdx].initHgl;
    if (std::isnan(value)) return true;
    value = std::numeric_limits<double>::quiet_NaN();
    ++m_attrRevision;
    scheduleLegendInputRefresh();
    emit attributeChanged(mesh::MeshObjectRef::cell(m_sourcePath, triIdx).name);
    emit repaintRequested();
    return true;
}

bool SWMM2DMeshLayer::applyMeshTriangleInitDepth(int triIdx, double depth)
{
    if (triIdx < 0 || triIdx >= m_mesh.triangles.size())
        return false;
    if (!(depth >= 0.0))
        return false;
    if (m_mesh.triangles[triIdx].initDepth == depth)
        return true;
    m_mesh.triangles[triIdx].initDepth = depth;
    ++m_attrRevision;
    scheduleLegendInputRefresh();
    emit attributeChanged(mesh::MeshObjectRef::cell(m_sourcePath, triIdx).name);
    emit repaintRequested();
    return true;
}

bool SWMM2DMeshLayer::applyMeshTriangleInitHgl(int triIdx, double hgl)
{
    if (triIdx < 0 || triIdx >= m_mesh.triangles.size())
        return false;
    if (!std::isfinite(hgl))
        return false;
    if (m_mesh.triangles[triIdx].initHgl == hgl)
        return true;
    m_mesh.triangles[triIdx].initHgl = hgl;
    ++m_attrRevision;
    scheduleLegendInputRefresh();
    emit attributeChanged(mesh::MeshObjectRef::cell(m_sourcePath, triIdx).name);
    emit repaintRequested();
    return true;
}

bool SWMM2DMeshLayer::applyMeshTriangleInitVelocity(int triIdx, double u, double v)
{
    if (triIdx < 0 || triIdx >= m_mesh.triangles.size())
        return false;
    if (!std::isfinite(u) || !std::isfinite(v))
        return false;
    mesh::MeshTriangle &t = m_mesh.triangles[triIdx];
    if (t.initU == u && t.initV == v)
        return true;
    t.initU = u;
    t.initV = v;
    ++m_attrRevision;
    scheduleLegendInputRefresh();
    emit attributeChanged(mesh::MeshObjectRef::cell(m_sourcePath, triIdx).name);
    emit repaintRequested();
    return true;
}

bool SWMM2DMeshLayer::applyMeshTriangleTag(int triIdx, const QString &tag)
{
    if (triIdx < 0 || triIdx >= m_mesh.triangles.size())
        return false;
    if (m_mesh.triangles[triIdx].tag == tag)
        return true;
    m_mesh.triangles[triIdx].tag = tag;
    ++m_attrRevision; // tag categories (fill color, legend) follow the edit
    scheduleLegendInputRefresh();
    emit attributeChanged(mesh::MeshObjectRef::cell(m_sourcePath, triIdx).name);
    emit repaintRequested();
    return true;
}

bool SWMM2DMeshLayer::applyMeshTriangleInfil(int triIdx, const mesh::InfilRow &row)
{
    if (triIdx < 0 || triIdx >= m_mesh.triangles.size())
        return false;
    const auto it = m_mesh.infilOverrides.constFind(triIdx);
    if (it != m_mesh.infilOverrides.constEnd() && it.value() == row)
        return true;
    m_mesh.infilOverrides.insert(triIdx, row);
    ++m_attrRevision;
    scheduleLegendInputRefresh();
    emit attributeChanged(mesh::MeshObjectRef::cell(m_sourcePath, triIdx).name);
    emit repaintRequested();
    return true;
}

bool SWMM2DMeshLayer::clearMeshTriangleInfil(int triIdx)
{
    if (triIdx < 0 || triIdx >= m_mesh.triangles.size())
        return false;
    if (m_mesh.infilOverrides.remove(triIdx) == 0)
        return true; // already inheriting
    ++m_attrRevision;
    scheduleLegendInputRefresh();
    emit attributeChanged(mesh::MeshObjectRef::cell(m_sourcePath, triIdx).name);
    emit repaintRequested();
    return true;
}

/*! Both region-defaults mutators announce themselves the same way: a
 *  layer-scope attributeChanged (no single element moved, but the project is
 *  now dirty and the mesh has diverged from the engine's copy) plus
 *  meshEditsChanged, which the attribute table already treats as "repaint
 *  every row". Views that key off the ref name parse the layer key, fail, and
 *  correctly ignore the first signal. */
void SWMM2DMeshLayer::announceInfilDefaultsChanged()
{
    ++m_attrRevision;             // fill-color cache key — inherited
    scheduleLegendInputRefresh(); // values feed cellAttributeValues()
    emit attributeChanged(mesh::MeshObjectRef::layerKey(m_sourcePath));
    emit meshEditsChanged();
    emit repaintRequested();
}

bool SWMM2DMeshLayer::applyMeshInfilDefault(const QString &tag, const mesh::InfilRow &row)
{
    if (tag.isEmpty())
        return false;
    const int i = mesh::indexOfDefault(m_mesh, tag);
    if (i >= 0) {
        if (m_mesh.infilDefaults[i].row == row)
            return true; // already there
        m_mesh.infilDefaults[i].row = row;
    } else {
        // Appended, never inserted: '*' may sit anywhere in the section and
        // resolveInfil() looks it up by tag, so order carries no meaning
        // beyond keeping a re-saved file close to the one that was read.
        m_mesh.infilDefaults.append(mesh::InfilDefaultRow{tag, row});
    }
    announceInfilDefaultsChanged();
    return true;
}

bool SWMM2DMeshLayer::clearMeshInfilDefault(const QString &tag)
{
    const int i = mesh::indexOfDefault(m_mesh, tag);
    if (i < 0)
        return true; // already absent
    m_mesh.infilDefaults.remove(i);
    announceInfilDefaultsChanged();
    return true;
}

// ---------------------------------------------------------------------------
// Layer-level Q_PROPERTYs are now thin shims onto sublayer state. The
// sublayer's setVisible() / style->setX() emits invalidated(), which the
// ctor wired to repaintRequested(), so external observers continue to
// see exactly one repaint per logical edit.
// ---------------------------------------------------------------------------

bool SWMM2DMeshLayer::showMeshNodes() const
{
    return m_meshNodeSublayer && m_meshNodeSublayer->isVisible();
}

void SWMM2DMeshLayer::setShowMeshNodes(bool show)
{
    if (m_meshNodeSublayer)
        m_meshNodeSublayer->setVisible(show);
}

bool SWMM2DMeshLayer::showEdges() const
{
    return m_meshEdgeSublayer && m_meshEdgeSublayer->isVisible();
}

void SWMM2DMeshLayer::setShowEdges(bool show)
{
    if (m_meshEdgeSublayer)
        m_meshEdgeSublayer->setVisible(show);
}

void SWMM2DMeshLayer::setEdgeZoomMinCellPx(double px)
{
    px = qBound(0.0, px, 500.0);
    if (qFuzzyCompare(m_edgeMinCellPx + 1.0, px + 1.0))
        return;
    m_edgeMinCellPx = px;
    emit repaintRequested();
}

void SWMM2DMeshLayer::setVertexZoomMinCellPx(double px)
{
    px = qBound(0.0, px, 500.0);
    if (qFuzzyCompare(m_vertexMinCellPx + 1.0, px + 1.0))
        return;
    m_vertexMinCellPx = px;
    emit repaintRequested();
}

void SWMM2DMeshLayer::setHillshadeAzimuth(double degrees)
{
    // Wrap into [0, 360) so the UI can spin past the boundary cleanly.
    while (degrees < 0.0)
        degrees += 360.0;
    while (degrees >= 360.0)
        degrees -= 360.0;
    if (qFuzzyCompare(m_hillshadeAz, degrees))
        return;
    m_hillshadeAz = degrees;
    emit repaintRequested();
}

void SWMM2DMeshLayer::setHillshadeAltitude(double degrees)
{
    degrees = qBound(0.0, degrees, 90.0);
    if (qFuzzyCompare(m_hillshadeAlt, degrees))
        return;
    m_hillshadeAlt = degrees;
    emit repaintRequested();
}

// Slice U-? — hillshadeZExag and hillshadeMinLit are stored as a single
// hillshadeStrength on the mesh-fill sublayer style. We map the existing
// (zExag, minLit) API onto two virtual axes of that knob so the existing
// dialog and saved JSON continue to work without exposing two near-
// duplicate sliders. zExag drives visible relief, minLit clamps the
// shadow floor; we round-trip through the style by storing zExag in
// hillshadeStrength (0..1 := zExag/10) and keeping minLit in a local
// shadow field that the renderer reads back from the layer. The shim
// keeps the existing dialog editable while we phase in a richer style.
double SWMM2DMeshLayer::hillshadeZExag() const
{
    if (m_meshFillSublayer && m_meshFillSublayer->fillStyle())
        return m_meshFillSublayer->fillStyle()->hillshadeStrength() * 10.0;
    return 3.0;
}

double SWMM2DMeshLayer::hillshadeMinLit() const
{
    return m_hillshadeMinLit;
}

void SWMM2DMeshLayer::setHillshadeZExag(double factor)
{
    factor = qBound(0.0, factor, 100.0);
    if (m_meshFillSublayer && m_meshFillSublayer->fillStyle())
        m_meshFillSublayer->fillStyle()->setHillshadeStrength(factor / 10.0);
    else
        emit repaintRequested();
}

void SWMM2DMeshLayer::setHillshadeMinLit(double minLit)
{
    minLit = qBound(0.0, minLit, 1.0);
    if (qFuzzyCompare(m_hillshadeMinLit, minLit))
        return;
    // Plain per-layer member. This was a `thread_local` namespace global:
    // the GUI thread's edits were invisible to the scene-graph render
    // thread, so the Shadow-floor control silently never reached the live
    // QSG terrain fill (and all mesh layers shared one value).
    m_hillshadeMinLit = minLit;
    emit repaintRequested();
}

// Bed-elevation contour setters — forward to the isoline sublayer.
bool SWMM2DMeshLayer::showContours() const
{
    return m_isolineSublayer && m_isolineSublayer->isVisible();
}

int SWMM2DMeshLayer::contourIntervalCount() const
{
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle())
        return m_isolineSublayer->isolineStyle()->isoValueCount();
    return 10;
}

QColor SWMM2DMeshLayer::contourColor() const
{
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle())
        return m_isolineSublayer->isolineStyle()->color();
    return QColor(0x1a, 0x1a, 0x1a, 200);
}

double SWMM2DMeshLayer::contourLineWidth() const
{
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle())
        return m_isolineSublayer->isolineStyle()->lineWidthPx();
    return 1.0;
}

void SWMM2DMeshLayer::setShowContours(bool show)
{
    if (m_isolineSublayer)
        m_isolineSublayer->setVisible(show);
}

void SWMM2DMeshLayer::setContourIntervalCount(int n)
{
    n = qBound(1, n, 200);
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle())
        m_isolineSublayer->isolineStyle()->setIsoValueCount(n);
    if (m_contourBandSublayer && m_contourBandSublayer->bandStyle())
        m_contourBandSublayer->bandStyle()->setBandCount(n);
}

void SWMM2DMeshLayer::setContourColor(const QColor &c)
{
    if (!c.isValid())
        return;
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle())
        m_isolineSublayer->isolineStyle()->setColor(c);
}

void SWMM2DMeshLayer::setContourLineWidth(double widthPx)
{
    widthPx = qBound(0.25, widthPx, 10.0);
    if (m_isolineSublayer && m_isolineSublayer->isolineStyle())
        m_isolineSublayer->isolineStyle()->setLineWidthPx(widthPx);
}

// Filled iso-bands — forward to the contour-band sublayer.
bool SWMM2DMeshLayer::filledContours() const
{
    return m_contourBandSublayer && m_contourBandSublayer->isVisible();
}

double SWMM2DMeshLayer::filledContoursOpacity() const
{
    return m_contourBandSublayer ? m_contourBandSublayer->opacity() : 0.55;
}

void SWMM2DMeshLayer::setFilledContours(bool filled)
{
    if (m_contourBandSublayer)
        m_contourBandSublayer->setVisible(filled);
}

void SWMM2DMeshLayer::setFilledContoursOpacity(double a)
{
    a = qBound(0.0, a, 1.0);
    if (m_contourBandSublayer)
        m_contourBandSublayer->setOpacity(a);
}

QList<OpenSWMM::Render::ISublayer *> SWMM2DMeshLayer::sublayers() const
{
    // Paint order is list order (bottom-up):
    //   fill (static)         → terrain base
    //   contour bands         → filled isobands above hillshade
    //   edges                 → mesh wireframe
    //   BC indicators         → boundary-condition ring above the wireframe
    //   isolines              → labeled contour lines
    //   vertex markers        → mesh vertex glyphs
    //   coupled nodes         → SWMM-coupled vertex markers
    //   coupled cells         → direct node-to-cell footprints
    // Slice GUI-2026-05-30 §2 — order is user-customizable and cached in
    // m_sublayerOrder; seeded once from the defaults above.
    if (m_sublayerOrder.isEmpty()) {
        OpenSWMM::Render::ISublayer *defaults[] = {
            m_meshFillSublayer, m_contourBandSublayer, m_meshEdgeSublayer, m_meshBcSublayer,
            m_isolineSublayer, m_meshNodeSublayer, m_coupledNodeSublayer,
            m_coupledCellSublayer, m_gwMarkerSublayer,
        };
        for (auto *s : defaults)
            if (s)
                m_sublayerOrder.append(s);
    }
    return m_sublayerOrder;
}

bool SWMM2DMeshLayer::moveSublayer(int from, int to)
{
    (void)sublayers(); // force lazy seed
    if (from < 0 || from >= m_sublayerOrder.size() || to < 0 || to >= m_sublayerOrder.size() ||
        from == to)
        return false;
    m_sublayerOrder.move(from, to);
    emit repaintRequested();
    return true;
}

void SWMM2DMeshLayer::populateScene(QGraphicsScene *scene, const MapExtent &,
                                    const SpatialReferenceSystem *)
{
    if (!scene || m_graphicsItem)
        return;
    m_graphicsItem = new SWMM2DMeshGraphicsItem(this);
    scene->addItem(m_graphicsItem);
}

void SWMM2DMeshLayer::depopulateScene(QGraphicsScene *scene)
{
    if (!m_graphicsItem)
        return;
    if (scene)
        scene->removeItem(m_graphicsItem);
    delete m_graphicsItem;
    m_graphicsItem = nullptr;
}

void SWMM2DMeshLayer::refreshScene(QGraphicsScene *scene, const MapExtent &extent,
                                   const SpatialReferenceSystem *canvasSRS)
{
    if (!scene)
        return;

    if (!isVisible()) {
        depopulateScene(scene);
        return;
    }

    if (!m_graphicsItem)
        populateScene(scene, extent, canvasSRS);
    else
        m_graphicsItem->update();
}

void SWMM2DMeshLayer::onCanvasCRSChanged(const SpatialReferenceSystem *newCanvasSRS)
{
    OGRCoordinateTransformation::DestroyCT(m_transform);
    m_transform = nullptr;

    if (srs() && newCanvasSRS && srs()->ogrSpatialReference() &&
        newCanvasSRS->ogrSpatialReference() &&
        !srs()->ogrSpatialReference()->IsSame(newCanvasSRS->ogrSpatialReference())) {
        m_transform = OGRCreateCoordinateTransformation(srs()->ogrSpatialReference(),
                                                        newCanvasSRS->ogrSpatialReference());
    }

    rebuildSceneGeometry();
    emit repaintRequested();
}

// ---------------------------------------------------------------------------
// Mesh layer's own Q_PROPERTYs form the first subject (the legacy
// Display/Hillshade/Contours tabs). Each individually-stylable sublayer
// is added as a separate subject so the dialog surfaces its full style
// bag (colors, marker sizes, dash patterns, label toggles, ...) rather
// than just the layer-level boolean shims.
// ---------------------------------------------------------------------------

// ─── Slice B.5b — Rule Model mirror over mesh decoration state ─────────

OpenSWMM::Render::RuleList *SWMM2DMeshLayer::ruleList()
{
    return const_cast<OpenSWMM::Render::RuleList *>(std::as_const(*this).ruleList());
}

const OpenSWMM::Render::RuleList *SWMM2DMeshLayer::ruleList() const
{
    if (!m_ruleList)
        buildRuleListLazy();
    // Whoever opens the rules (the Layer Styling dock, the style manager)
    // sees the live styles.
    for (const auto &binding : std::as_const(m_ruleBindings))
        OpenSWMM::Render::seedRuleFromStyle(*binding);
    return m_ruleList.get();
}

void SWMM2DMeshLayer::buildRuleListLazy() const
{
    using namespace OpenSWMM::Render;

    auto *self = const_cast<SWMM2DMeshLayer *>(this);
    m_ruleList = std::make_unique<RuleList>(self);

    // Seed one Rule per archetype the mesh layer paints. Each Rule
    // wraps a SingleSymbolRenderer whose SymbolStyle layers carry the
    // Z.6 typed spec props. The QSG renderer (Slice Z.6a step 2) reads
    // these as specs from the legacy sublayer style fields each frame;
    // the connect handlers below (Slice Z.6a step 3) translate Rule
    // edits back into those legacy fields so dialog changes drive paint.
    //
    // Six seeds — "Contour bands" and "Contour lines" are separate Rules
    // because the QSG renderer paints them as two passes (filled iso-
    // bands + iso-line strokes), each driven by its own ContourSpec.
    struct Seed {
        const char *name;
        SymbolLayer (*build)();
    };
    const Seed seeds[] = {
        {"Mesh fill", [] { return RasterColorRampSymbolLayerSpec{}.toSymbolLayer(); }},
        {"Hillshade", [] { return HillshadeSymbolLayerSpec{}.toSymbolLayer(); }},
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
    // Each rule mirrors a sublayer style the renderers read. ruleList()
    // reseeds the rules from the live styles, and an edit in the Layer
    // Styling dock writes back only the props it changed (keys as the dock's
    // SymbolStyleAdapters write them, plus the specs' own keys where they
    // differ), so editing one field never resets the others. Renderer swaps
    // (graduated / categorized) write nothing: the mesh decorations draw from
    // the sublayer styles.
    using Props = QVariantMap;
    using Writer = std::function<void(const QString &, const QVariant &)>;
    const auto bind = [this, self, &ruleHandles, &seeds](int index, SymbolLayerKind kind,
                                                        ISublayer *sublayer,
                                                        std::function<Props()> read,
                                                        Writer write) {
        auto b = std::make_shared<RuleStyleBinding>();
        b->rule = ruleHandles[index];
        b->name = ruleHandles[index]->name();
        b->kind = kind;
        b->defaults = seeds[index].build;
        b->read = std::move(read);
        b->write = std::move(write);
        const QPointer<ISublayer> sub(sublayer);
        b->readOpacity = [sub] { return sub ? sub->opacity() : 1.0; };
        b->writeOpacity = [sub](qreal o) {
            if (sub)
                sub->setOpacity(o);
        };
        QObject::connect(ruleHandles[index], &Rule::rendererReplaced, self,
                         [b] { applyRuleEdit(*b); });
        m_ruleBindings.append(b);
        return b;
    };
    const auto rgb = [](const QVariant &v) { return v.value<QColor>(); };
    // The dock's color pickers mean "none" by a fully transparent color.
    const auto optionalColor = [](const QColor &c) { return c.isValid() ? c : QColor(0, 0, 0, 0); };
    const auto fromOptional = [](const QVariant &v) {
        const QColor c = v.value<QColor>();
        return c.isValid() && c.alpha() > 0 ? c : QColor();
    };

    // ── Mesh fill: the fill's attribute and classification (two colors, fixed range, log
    //    scale, colors outside the range) ───────────────────────────────
    bind(0, SymbolLayerKind::RasterColorRamp, m_meshFillSublayer,
         [self, optionalColor] {
             const auto *st = self->m_meshFillSublayer->fillStyle();
             const auto &sc = st->scheme();
             return Props{{QStringLiteral("attribute"), st->colorByAttribute()},
                          {QStringLiteral("lowColor"), sc.lowColor()},
                          {QStringLiteral("highColor"), sc.highColor()},
                          {QStringLiteral("minValue"), sc.rangeMin()},
                          {QStringLiteral("maxValue"), sc.rangeMax()},
                          {QStringLiteral("useLogScale"), sc.logScale()},
                          {QStringLiteral("belowMinColor"), optionalColor(sc.belowColor())},
                          {QStringLiteral("aboveMaxColor"), optionalColor(sc.aboveColor())}};
         },
         [self, rgb, fromOptional](const QString &key, const QVariant &v) {
             auto *st = self->m_meshFillSublayer->fillStyle();
             if (key == QLatin1String("attribute")) {
                 // The cell attribute the fill colors by (elevation, mannings, initDepth, …).
                 st->setColorByAttributeKey(v.toString().trimmed().toUtf8());
                 return;
             }
             auto sc = st->scheme();
             if (key == QLatin1String("useLogScale")) {
                 sc.setLogScale(v.toBool());
             } else if (key == QLatin1String("belowMinColor")) {
                 sc.setBelowColor(fromOptional(v));
             } else if (key == QLatin1String("aboveMaxColor")) {
                 sc.setAboveColor(fromOptional(v));
             } else if (key == QLatin1String("lowColor") || key == QLatin1String("highColor")) {
                 // Picked colors replace a named ramp: the two-color gradient.
                 sc.setRampName(QString());
                 key == QLatin1String("lowColor") ? sc.setLowColor(rgb(v)) : sc.setHighColor(rgb(v));
             } else if (key == QLatin1String("minValue") || key == QLatin1String("maxValue")) {
                 sc.setUseCustomRange(true);
                 key == QLatin1String("minValue") ? sc.setRangeMin(v.toDouble())
                                                  : sc.setRangeMax(v.toDouble());
             } else {
                 return;
             }
             st->setScheme(sc);
         });

    // ── Hillshade: the terrain fill color and the layer's sun ──────────
    bind(1, SymbolLayerKind::Hillshade, m_meshFillSublayer,
         [self] {
             const auto *st = self->m_meshFillSublayer->fillStyle();
             return Props{{QStringLiteral("fillColor"), st->fillColor()},
                          {QStringLiteral("hillshadeStrength"), st->hillshadeStrength()},
                          {QStringLiteral("strength"), st->hillshadeStrength()},
                          {QStringLiteral("useElevationRamp"), st->useElevationRamp()},
                          {QStringLiteral("azimuthDeg"), self->hillshadeAzimuth()},
                          {QStringLiteral("altitudeDeg"), self->hillshadeAltitude()},
                          {QStringLiteral("zExaggeration"), self->hillshadeZExag()},
                          {QStringLiteral("shadowFloor"), self->hillshadeMinLit()}};
         },
         [self, rgb](const QString &key, const QVariant &v) {
             auto *st = self->m_meshFillSublayer->fillStyle();
             if (key == QLatin1String("fillColor"))
                 st->setFillColor(rgb(v));
             else if (key == QLatin1String("hillshadeStrength") || key == QLatin1String("strength"))
                 st->setHillshadeStrength(v.toDouble());
             else if (key == QLatin1String("useElevationRamp"))
                 st->setUseElevationRamp(v.toBool());
             else if (key == QLatin1String("azimuthDeg"))
                 self->setHillshadeAzimuth(v.toDouble());
             else if (key == QLatin1String("altitudeDeg"))
                 self->setHillshadeAltitude(v.toDouble());
             else if (key == QLatin1String("zExaggeration"))
                 self->setHillshadeZExag(v.toDouble());
             else if (key == QLatin1String("shadowFloor"))
                 self->setHillshadeMinLit(v.toDouble());
         });

    // ── Contour bands ───────────────────────────────────────────────────
    bind(2, SymbolLayerKind::Contour, m_contourBandSublayer,
         [self] { return contourBandProps(*self->m_contourBandSublayer->bandStyle()); },
         [self](const QString &key, const QVariant &v) {
             writeContourBandProp(self->m_contourBandSublayer->bandStyle(), key, v);
         })
        ->ignored = {{QStringLiteral("attribute"),
                      tr("The bands contour the bed elevation.")}};

    // ── Contour lines ───────────────────────────────────────────────────
    bind(3, SymbolLayerKind::Contour, m_isolineSublayer,
         [self] { return isolineProps(*self->m_isolineSublayer->isolineStyle()); },
         [self](const QString &key, const QVariant &v) {
             writeIsolineProp(self->m_isolineSublayer->isolineStyle(), key, v);
         })
        ->ignored = {{QStringLiteral("attribute"),
                      tr("The contour lines follow the bed elevation.")}};

    // ── Mesh edges ──────────────────────────────────────────────────────
    bind(4, SymbolLayerKind::MeshEdge, m_meshEdgeSublayer,
         [self] { return meshEdgeProps(*self->m_meshEdgeSublayer->edgeStyle()); },
         [self](const QString &key, const QVariant &v) {
             writeMeshEdgeProp(self->m_meshEdgeSublayer->edgeStyle(), key, v);
         });

    // ── Mesh nodes (MeshNodeStyle draws Circle / Square / Triangle / Diamond)
    //    Tagged vertices are the coupled vertices: the Coupled Vertices row draws them.
    bind(5, SymbolLayerKind::MeshNode, m_meshNodeSublayer,
         [self] {
             Props props = meshNodeProps(*self->m_meshNodeSublayer->nodeStyle());
             if (auto *coupled = self->m_coupledNodeSublayer) {
                 props.insert(QStringLiteral("highlightTagged"), coupled->isVisible());
                 props.insert(QStringLiteral("taggedColor"), coupled->coupledStyle()->color());
                 props.insert(QStringLiteral("taggedSizePx"),
                              coupled->coupledStyle()->markerSizePx());
             }
             return props;
         },
         [self](const QString &key, const QVariant &v) {
             auto *coupled = self->m_coupledNodeSublayer;
             if (coupled && key == QLatin1String("highlightTagged"))
                 coupled->setVisible(v.toBool());
             else if (coupled && key == QLatin1String("taggedColor"))
                 coupled->coupledStyle()->setColor(v.value<QColor>());
             else if (coupled && key == QLatin1String("taggedSizePx"))
                 coupled->coupledStyle()->setMarkerSizePx(v.toDouble());
             else
                 writeMeshNodeProp(self->m_meshNodeSublayer->nodeStyle(), key, v);
         });

    // Style Manager → Apply replaces every rule: bind the loaded ones by name.
    QObject::connect(m_ruleList.get(), &RuleList::ruleListChanged, self, [self] {
        rebindRuleBindings(self->m_ruleList.get(), self->m_ruleBindings, self);
    });
}

std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>> SWMM2DMeshLayer::styleSubjects()
{
    using namespace OpenSWMM::Render;
    using openswmmvis::ui::ILayerStyleSubject;
    using openswmmvis::ui::LayerStyleSubject;
    std::vector<std::unique_ptr<ILayerStyleSubject>> out;

    // Layer-level terrain styling — the hillshade sun (azimuth / altitude /
    // zExag / minLit) lives on the layer's Q_PROPERTYs, so the layer itself
    // stays a subject for the dialog's snapshot/undo machinery. The
    // Swmm2DMeshStylePanel's Terrain Fill tab edits these directly.
    out.push_back(std::make_unique<LayerStyleSubject>(tr("Mesh / TIN"), this,
                                                      QStringLiteral("mesh.layer"), QString()));

    // One subject per sublayer STYLE BAG (results-layer pattern) so dialog
    // Cancel restores every edit and Accept pushes one undo entry covering
    // them all. The tabbed Swmm2DMeshStylePanel is the editor — the old
    // SymbolStyleAdapter/Rule subjects are gone (the adapter path could not
    // carry the classification schemes, the BC fields, or per-type
    // visibility; the Rule specs remain renderer-side inputs only).
    auto add = [&](OpenSWMM::Render::ISublayer *sub) {
        if (!sub || !sub->style())
            return;
        out.push_back(std::make_unique<LayerStyleSubject>(sub->displayName(), sub->style(),
                                                          sub->id(), tr("Sublayers")));
    };
    add(m_meshFillSublayer);
    add(m_contourBandSublayer);
    add(m_meshEdgeSublayer);
    add(m_meshBcSublayer);
    add(m_isolineSublayer);
    add(m_meshNodeSublayer);
    add(m_coupledNodeSublayer);
    add(m_coupledCellSublayer); // was missing: Cancel did not revert its edits
    add(m_gwMarkerSublayer);

    return out;
}

void SWMM2DMeshLayer::saveSublayersJsonState(QJsonObject &j) const
{
    j.insert(QStringLiteral("meshDisplay"),
             QJsonObject{{QStringLiteral("edgeZoomMinCellPx"), m_edgeMinCellPx},
                         {QStringLiteral("vertexZoomMinCellPx"), m_vertexMinCellPx},
                         {QStringLiteral("hillshadeAzimuth"), hillshadeAzimuth()},
                         {QStringLiteral("hillshadeAltitude"), hillshadeAltitude()},
                         {QStringLiteral("hillshadeZExag"), hillshadeZExag()},
                         {QStringLiteral("hillshadeMinLit"), hillshadeMinLit()}});
}

void SWMM2DMeshLayer::onSublayersJsonLoaded(const QJsonObject &sublayersJson)
{
    // Layer-level display settings saved beside the sublayers (absent in older files).
    const QJsonObject display = sublayersJson.value(QStringLiteral("meshDisplay")).toObject();
    const auto restore = [&display](const char *key, auto &&set) {
        const QJsonValue v = display.value(QLatin1String(key));
        if (v.isDouble())
            set(v.toDouble());
    };
    restore("edgeZoomMinCellPx", [this](double v) { setEdgeZoomMinCellPx(v); });
    restore("vertexZoomMinCellPx", [this](double v) { setVertexZoomMinCellPx(v); });
    restore("hillshadeAzimuth", [this](double v) { setHillshadeAzimuth(v); });
    restore("hillshadeAltitude", [this](double v) { setHillshadeAltitude(v); });
    restore("hillshadeZExag", [this](double v) { setHillshadeZExag(v); });
    restore("hillshadeMinLit", [this](double v) { setHillshadeMinLit(v); });

    // Migration for pre-split projects/styles: BC styling used to live on
    // MeshEdgeStyle ("bc*" keys + colorByBC) and coupled-node styling on
    // MeshNodeStyle ("tagged*" keys). A payload that already carries the
    // new sublayer ids is post-split — leave it alone (idempotence), and
    // re-saving writes the new rows so migration completes automatically.
    const QJsonArray arr = sublayersJson.value(QStringLiteral("sublayers")).toArray();
    QHash<QString, QJsonObject> rows;
    for (const QJsonValue &v : arr) {
        const QJsonObject row = v.toObject();
        rows.insert(row.value(QStringLiteral("id")).toString(), row);
    }
    if (rows.isEmpty())
        return; // no sublayer payload at all — nothing to do

    if (!rows.contains(QStringLiteral("mesh.bc")) && m_meshBcSublayer) {
        const QJsonObject edgeStyle =
            rows.value(QStringLiteral("mesh.edges")).value(QStringLiteral("style")).toObject();
        if (edgeStyle.contains(QStringLiteral("colorByBC")) ||
            edgeStyle.contains(QStringLiteral("bcWallColor"))) {
            if (auto *bs = m_meshBcSublayer->bcStyle())
                bs->seedFromLegacyEdgeJson(edgeStyle);
            // Legacy draw condition: the BC ring rendered only when the edge
            // sublayer was visible AND colorByBC was on. The edge row's
            // visibility has already been applied by loadSublayersFromJson.
            const bool edgesVisible = m_meshEdgeSublayer && m_meshEdgeSublayer->isVisible();
            m_meshBcSublayer->setVisible(
                edgeStyle.value(QStringLiteral("colorByBC")).toBool(false) && edgesVisible);
        }
    }

    if (!rows.contains(QStringLiteral("mesh.coupledNodes")) && m_coupledNodeSublayer) {
        const QJsonObject vertStyle =
            rows.value(QStringLiteral("mesh.vertices")).value(QStringLiteral("style")).toObject();
        if (vertStyle.contains(QStringLiteral("highlightTagged")) ||
            vertStyle.contains(QStringLiteral("taggedColor")) ||
            vertStyle.contains(QStringLiteral("taggedSizePx"))) {
            if (auto *cs = m_coupledNodeSublayer->coupledStyle()) {
                const QColor c(vertStyle.value(QStringLiteral("taggedColor")).toString());
                if (c.isValid())
                    cs->setColor(c);
                if (vertStyle.contains(QStringLiteral("taggedSizePx")))
                    cs->setMarkerSizePx(vertStyle.value(QStringLiteral("taggedSizePx"))
                                            .toDouble(cs->markerSizePx()));
            }
            // Legacy draw condition: tagged markers rendered only when the
            // vertex sublayer was visible AND highlightTagged was on.
            const bool vertsVisible = m_meshNodeSublayer && m_meshNodeSublayer->isVisible();
            m_coupledNodeSublayer->setVisible(
                vertStyle.value(QStringLiteral("highlightTagged")).toBool(true) && vertsVisible);
        }
    }
}

void SWMM2DMeshLayer::copyDisplayStateFrom(const SWMM2DMeshLayer &source)
{
    setName(source.name());
    setVisible(source.isVisible());
    setOpacity(source.opacity());
    if (source.renderer())
        setRenderer(source.renderer()->clone());
    OpenSWMM::Render::ISublayerHost::loadSublayersFromJson(
        *this, OpenSWMM::Render::ISublayerHost::saveSublayersToJson(source));
    setEdgeZoomMinCellPx(source.edgeZoomMinCellPx());
    setVertexZoomMinCellPx(source.vertexZoomMinCellPx());
    setHillshadeAzimuth(source.hillshadeAzimuth());
    setHillshadeAltitude(source.hillshadeAltitude());
    setHillshadeZExag(source.hillshadeZExag());
    setHillshadeMinLit(source.hillshadeMinLit());
}

void SWMM2DMeshLayer::setInfiltrationModel(::SWMMModelLayer *model)
{
    if (m_infiltrationModel != model) {
        disconnect(m_ownerClosing);
        disconnect(m_ownerEdited);
        m_infiltrationModel = model;
        if (model) {
            m_ownerClosing = connect(model, &::SWMMModelLayer::engineAboutToClose, this, [this] {
                m_mesh.infiltrationOwner.clear();
                m_mesh.infiltrationConflict.clear();
                m_mesh.infiltrationSource.clear();
                invalidateSurfaceOwnership();
                m_gwMarkers.clear();
                ++m_gwMarkerRevision;
                emit meshEditsChanged();
            });
            m_ownerEdited = connect(model, &::SWMMModelLayer::modelEdited, this, [this] {
                refreshInfiltrationOwnership();
                refreshSurfaceOwnership();
                refreshGroundwaterMarkers();
            });
        }
    }
    refreshInfiltrationOwnership();
    refreshSurfaceOwnership();
    refreshGroundwaterMarkers();
}

void SWMM2DMeshLayer::refreshGroundwaterMarkers()
{
    using OpenSWMMVis::Groundwater::GroundwaterMapMarker;
    const QVector<GroundwaterMapMarker> markers =
        m_infiltrationModel ? OpenSWMMVis::Groundwater::groundwaterMapMarkers(
                                  m_infiltrationModel->engine())
                            : QVector<GroundwaterMapMarker>();
    const auto same = [](const GroundwaterMapMarker &a, const GroundwaterMapMarker &b) {
        return a.kind == b.kind && a.name == b.name && a.hasPoint == b.hasPoint &&
               a.point == b.point && a.cell == b.cell;
    };
    if (markers.size() == m_gwMarkers.size() &&
        std::equal(markers.cbegin(), markers.cend(), m_gwMarkers.cbegin(), same))
        return;
    m_gwMarkers = markers;
    ++m_gwMarkerRevision;
    emit repaintRequested();
}

const QVector<SWMM2DMeshLayer::GroundwaterSceneMarker> &
SWMM2DMeshLayer::groundwaterSceneMarkers() const
{
    if (m_gwSceneGeomRev == m_geomRevision && m_gwSceneMarkerRev == m_gwMarkerRevision)
        return m_gwSceneMarkers;
    m_gwSceneGeomRev = m_geomRevision;
    m_gwSceneMarkerRev = m_gwMarkerRevision;
    m_gwSceneMarkers.clear();
    for (const auto &m : m_gwMarkers) {
        double x = m.point.x(), y = m.point.y();
        if (!m.hasPoint) {
            // A cell row sits at the cell's vertex centroid (model coordinates).
            if (m.cell < 0 || m.cell >= m_mesh.triangles.size())
                continue;
            constexpr double nan = std::numeric_limits<double>::quiet_NaN();
            const auto &cell = m_mesh.triangles[m.cell];
            x = y = 0;
            const int n = cell.vertexCount();
            for (int k = 0; k < n; ++k) {
                const int v = cell.vertex(k);
                const bool valid = v >= 0 && v < m_mesh.vertices.size();
                x += valid ? m_mesh.vertices[v].xy.x() / n : nan;
                y += valid ? m_mesh.vertices[v].xy.y() / n : nan;
            }
        }
        CRSReproject::transformPointsInPlace(m_transform, &x, &y, 1);
        if (std::isfinite(x) && std::isfinite(y))
            m_gwSceneMarkers.append({QPointF(x, -y), m.kind, m.name}); // Y-flip as the scene
    }
    return m_gwSceneMarkers;
}
void SWMM2DMeshLayer::invalidateSurfaceOwnership()
{
    if (m_mesh.surfaceMeshWeatherPercent.isEmpty() &&
        m_mesh.surfaceSourcePerviousPercent.isEmpty() && m_mesh.surfaceOwnershipStatus.isEmpty())
        return;
    m_mesh.surfaceMeshWeatherPercent.clear();
    m_mesh.surfaceSourcePerviousPercent.clear();
    m_mesh.surfaceOwnershipStatus.clear();
    ++m_attrRevision;
    emit meshEditsChanged();
    emit repaintRequested();
}
void SWMM2DMeshLayer::refreshSurfaceOwnership()
{
    QVector<double> weather, pervious;
    QVector<int> status;
    QString error;
    QVector<int> rows;
    auto *model = m_infiltrationModel.data();
    if (model && openswmmvis::assignment::readSurfaceOwners(model->engine(), &rows, &error) &&
        !rows.isEmpty() &&
        openswmmvis::assignment::surfaceOwnershipMeshMatches(model->engine(), this, &error)) {
        const auto p = openswmmvis::assignment::previewSurfaceOwners(model->engine(), rows);
        if (!p.token.isEmpty()) {
            weather.resize(p.meshWeatherArea.size());
            pervious.fill(0, p.meshWeatherArea.size());
            status.fill(p.valid ? 0 : 3, p.meshWeatherArea.size());
            QVector<double> source(p.meshWeatherArea.size(), 0);
            for (const auto &s : p.shares) {
                const auto &o = p.objects[s.subcatch];
                if (o.reviewed) {
                    source[s.cell] += s.weather_area;
                    if (!o.lumped)
                        pervious[s.cell] += s.pervious_area + s.native_lid_area;
                    if (p.valid)
                        status[s.cell] = 1;
                } else if (p.valid)
                    status[s.cell] = 2;
            }
            for (int c = 0; c < weather.size(); ++c) {
                const double area = p.meshWeatherArea[c] + source[c];
                weather[c] = p.valid ? (area > 0 ? 100 * p.meshWeatherArea[c] / area : 0)
                                     : std::numeric_limits<double>::quiet_NaN();
                pervious[c] = p.valid ? (area > 0 ? 100 * pervious[c] / area : 0)
                                      : std::numeric_limits<double>::quiet_NaN();
            }
        }
    }
    if (weather == m_mesh.surfaceMeshWeatherPercent &&
        pervious == m_mesh.surfaceSourcePerviousPercent && status == m_mesh.surfaceOwnershipStatus)
        return;
    m_mesh.surfaceMeshWeatherPercent = weather;
    m_mesh.surfaceSourcePerviousPercent = pervious;
    m_mesh.surfaceOwnershipStatus = status;
    ++m_attrRevision;
    emit meshEditsChanged();
    emit repaintRequested();
}
void SWMM2DMeshLayer::refreshInfiltrationOwnership()
{
    QVector<int> resolvedOwners, resolvedConflicts;
    QStringList resolvedSources;
    const int count = m_mesh.triangles.size();
    QVector<int> owners(count), rows(count), conflicts(count);
    if (m_infiltrationModel && m_infiltrationModel->engine() && count &&
        swmm_infil2d_get_ownership_bulk(m_infiltrationModel->engine(), owners.data(), rows.data(),
                                        conflicts.data(), count, nullptr) == SWMM_OK)
        for (int cell = 0; cell < count; ++cell) {
            const int owner = owners[cell], row = rows[cell];
            int conflict = conflicts[cell];
            // Unsaved mesh edits participate in conflict display immediately.
            if (owner == 2 && m_mesh.infilOverrides.contains(cell) &&
                !m_mesh.infilOverrides[cell].isNone())
                conflict = 1;
            resolvedOwners.append(owner);
            resolvedConflicts.append(conflict);
            resolvedSources.append(owner == 2 ? (row < 0 ? tr("Implicit whole-mesh aquifer default")
                                                         : tr("Aquifer row %1").arg(row + 1))
                                   : owner == 0 ? tr("Infiltration OFF")
                                                : tr("Surface bank"));
        }
    if (m_mesh.infiltrationOwner == resolvedOwners &&
        m_mesh.infiltrationConflict == resolvedConflicts &&
        m_mesh.infiltrationSource == resolvedSources)
        return;
    m_mesh.infiltrationOwner = resolvedOwners;
    m_mesh.infiltrationConflict = resolvedConflicts;
    m_mesh.infiltrationSource = resolvedSources;
    ++m_attrRevision;
    emit meshEditsChanged();
    emit repaintRequested();
}
bool SWMM2DMeshLayer::surfaceInfiltrationEditable(int cell) const
{
    // Owner 2 is the aquifer's: the engine computes infiltration there and ignores per-cell
    // rows. Owner 0 only says [2D_OPTIONS] INFILTRATION is Off for this run ("keep rows, run
    // without infiltration"), so the rows stay authorable and shown.
    return cell < 0 || cell >= m_mesh.infiltrationOwner.size() ||
           m_mesh.infiltrationOwner[cell] != 2;
}

bool SWMM2DMeshLayer::surfaceInfiltrationOff(int cell) const
{
    return cell >= 0 && cell < m_mesh.infiltrationOwner.size() &&
           m_mesh.infiltrationOwner[cell] == 0;
}

void SWMM2DMeshLayer::replaceInfiltrationRows(const QVector<mesh::InfilDefaultRow> &defaults,
                                              const QHash<int, mesh::InfilRow> &overrides)
{
    m_mesh.infilDefaults = defaults;
    m_mesh.infilOverrides = overrides;
    ++m_attrRevision;
    refreshInfiltrationOwnership();
    emit attributeChanged(sourcePath());
    emit meshEditsChanged();
}
