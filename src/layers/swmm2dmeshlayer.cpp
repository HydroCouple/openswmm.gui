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
#include "layers/roofdelivery.h"
#include "layers/swmmmodellayer.h"
#include <openswmm/engine/openswmm_infil2d.h>
#include <openswmm/engine/openswmm_subcatchments.h>

#include "core/unitsystem.h"
#include "mesh/meshcellgeom.h"
#include "mesh/meshcellparams.h"
#include "mesh/meshcellstats.h"
#include "mesh/meshbctype.h"
#include "render/meshattributes.h"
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
#include <QUuid>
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

        using OpenSWMM::Render::MeshEdgeStyle;
        using OpenSWMM::Render::MeshEdgeSublayer;
        using OpenSWMM::Render::MeshFillStyle;
        using OpenSWMM::Render::MeshFillSublayer;
        using OpenSWMM::Render::MeshNodeStyle;
        using OpenSWMM::Render::MeshNodeSublayer;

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
        // below. The mesh draws any number of cell / edge / vertex rows
        // (workplans/MESH_STYLE_ROWS_2026-12-03.md): a cell row is one
        // attribute with fill, filled contours and contour lines as toggles
        // of one style; an edge or vertex row colors (and sizes) by one
        // attribute or keeps the legacy uniform look. Rows paint in
        // sublayers() order — fills under the wireframe, contour lines above
        // the boundary ring, markers last — as the QSG renderer orders them.
        const QList<MeshFillSublayer *> cellRows = m_layer->cellRows();
        const QList<MeshEdgeSublayer *> edgeRowList = m_layer->edgeRows();
        const QList<MeshNodeSublayer *> vertexRowList = m_layer->vertexRows();
        const auto *coupledSub = m_layer->coupledNodeSublayer();
        bool anyEdgeRow = false, anyVertexRow = false;
        for (const auto *row : edgeRowList)
            anyEdgeRow = anyEdgeRow || row->isVisible();
        for (const auto *row : vertexRowList)
            anyVertexRow = anyVertexRow || row->isVisible();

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
        const bool edgesVisible = anyEdgeRow && kCellAreaPx >= m_layer->edgeMinCellAreaPx();
        const bool nodesVisible = anyVertexRow && kCellAreaPx >= m_layer->vertexMinCellAreaPx();
        const bool coupledVisible =
            coupledSub && coupledSub->isVisible() && kCellAreaPx >= m_layer->vertexMinCellAreaPx();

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
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const auto needsSamples = [](const OpenSWMM::Render::ClassificationScheme &s) {
            return s.method() == OpenSWMM::Render::BinMethod::Quantile ||
                   s.method() == OpenSWMM::Render::BinMethod::NaturalBreaks ||
                   s.method() == OpenSWMM::Render::BinMethod::StdDev;
        };
        const SWMM2DMeshLayer::SceneTri *triBase = tris.constData();

        // What a cell row contours: bed elevation from the triangle corners, or a numeric
        // attribute's area-weighted corner values (smooth) / cell value (flat bands); a
        // categorical attribute has no contours. Returns false when the row has no range.
        struct ContourSource {
            bool byElevation = true;
            QByteArray key;
            double lo = 0.0, hi = 0.0;
            const QVector<float> *corners = nullptr;
            const QVector<float> *cells = nullptr;
        };
        const auto contourSourceOf = [&](const MeshFillStyle *st, ContourSource &src) -> bool {
            src.byElevation = st->colorsByElevation();
            src.key = st->colorByAttributeKey();
            if (src.byElevation) {
                src.lo = zMin;
                src.hi = zMax;
                return hasElev;
            }
            if (st->colorsByCategory())
                return false;
            if (!m_layer->cellAttributeRange(src.key, &src.lo, &src.hi) || !(src.hi > src.lo))
                return false;
            src.corners = &m_layer->cellAttributeCornerValues(src.key);
            src.cells = &m_layer->cellAttributeValues(src.key);
            return true;
        };
        const auto extractFor = [&](const ContourSource &src, bool perCorner) {
            return [=](const SWMM2DMeshLayer::SceneTri &t, QPointF &p0, QPointF &p1, QPointF &p2,
                       double &v0, double &v1, double &v2) {
                p0 = t.a;
                p1 = t.b;
                p2 = t.c;
                if (src.byElevation) {
                    v0 = t.z0;
                    v1 = t.z1;
                    v2 = t.z2;
                    return;
                }
                const int idx = int(&t - triBase);
                if (perCorner) {
                    const int k = idx * 3;
                    if (src.corners && k >= 0 && k + 2 < src.corners->size()) {
                        v0 = double((*src.corners)[k]);
                        v1 = double((*src.corners)[k + 1]);
                        v2 = double((*src.corners)[k + 2]);
                    } else {
                        v0 = v1 = v2 = nan;
                    }
                } else {
                    v0 = v1 = v2 = (src.cells && idx >= 0 && idx < src.cells->size())
                                       ? double((*src.cells)[idx])
                                       : nan;
                }
            };
        };
        const auto contourSamples =
            [&](const ContourSource &src, const OpenSWMM::Render::ClassificationScheme &scheme,
                bool perCorner, const QVector<SWMM2DMeshLayer::SceneTri> &from) {
                QVector<double> out;
                if (!needsSamples(scheme))
                    return out;
                if (src.byElevation)
                    SWMM2DMeshLayer::appendVertexElevationSamples(from, out);
                else
                    out = perCorner ? m_layer->cellAttributeCornerSamples(src.key)
                                    : m_layer->cellAttributeSamples(src.key);
                return out;
            };

        // ---- Cell rows: Pass 1 fill, then Pass 4 filled contours, per row in paint order --
        for (const MeshFillSublayer *fillSub : cellRows) {
            if (!fillSub->isVisible())
                continue;
            const MeshFillStyle *fillStyleQ = fillSub->fillStyle();
            const qreal fillOpacity = fillSub->opacity();
            const bool fillVisible = fillStyleQ->fill();

            // Style-driven fill color — parity with the QSG fill's
            // schemeDrivesColor branch: the default "Terrain" ramp keeps the
            // byte-identical legacy path; a user-picked ramp, inversion or
            // Classified mode routes color through the fill sublayer's
            // ClassificationScheme.
            const bool useRampFill = fillStyleQ->useElevationRamp();
            const QColor flatFill = fillStyleQ->fillColor();
            const OpenSWMM::Render::ClassificationScheme fillScheme = fillStyleQ->scheme();
            const bool fillClassified =
                fillScheme.mode() == OpenSWMM::Render::ClassificationScheme::ClassMode::Classified;
            // Color source (QSG parity): bed elevation, or the per-cell attribute the row
            // draws; a categorical attribute takes one palette color per value; a cell
            // without a value takes the no-data color.
            const bool attrMode = useRampFill && !fillStyleQ->colorsByElevation();
            const bool catMode = attrMode && fillStyleQ->colorsByCategory();
            const QByteArray attrKey = attrMode ? fillStyleQ->colorByAttributeKey() : QByteArray();
            // Groundwater cells take their legend's exact colors: opaque and unshaded.
            const bool plain = attrKey.startsWith("gw.");
            const int rowAlpha = plain ? 255 : fillAlpha;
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
            const QColor noDataColor = fillStyleQ->noDataColor();
            const auto fillColorRange = fillScheme.effectiveRange(cMin, cMax);
            const QString fillRampName = fillScheme.rampName();
            const bool fillDefaultRamp =
                fillRampName.isEmpty() ||
                fillRampName.compare(QLatin1String("terrain"), Qt::CaseInsensitive) == 0;
            const bool fillSchemeDrives =
                attrMode || fillClassified || fillScheme.useCustomRange() ||
                fillScheme.invertRamp() || !fillDefaultRamp || fillScheme.logScale() ||
                fillScheme.belowColor().isValid() || fillScheme.aboveColor().isValid();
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
            const bool fillEdgesNeedSamples = fillClassified && needsSamples(fillScheme);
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
                    const float lit =
                        plain ? 1.0f : qBound(kLitMin, nx * kLx + ny * kLy + nz * kLz, 1.0f);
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

            // ---- Pass 1: filled triangles (the row's fill) -----------------------
            p->setPen(Qt::NoPen);
            if (fillVisible && useLod) {
                auto drawTri = [&](const SWMM2DMeshLayer::SceneTri &t, int attrIdx) {
                    int cr, cg, cb, ca;
                    if (!fillColor(t, attrIdx, cr, cg, cb, ca))
                        return;
                    const int fa =
                        qBound(0, int(rowAlpha * fillOpacity * (ca / 255.0) + 0.5), 255);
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
                    if (!fillColor(t, triIdx, cr, cg, cb,
                                   ca)) // style-driven; same math as LOD pass
                        continue;
                    const int fa =
                        qBound(0, int(rowAlpha * fillOpacity * (ca / 255.0) + 0.5), 255);

                    p->setBrush(QColor(cr, cg, cb, fa));
                    const QPointF pts[3] = {t.a, t.b, t.c};
                    p->drawConvexPolygon(pts, 3);
                }
            }

            // ---- Pass 4: filled iso-bands (the row's filled contours) -------------
            // Z-ordered above the hillshade fill and below the wireframe / lines.
            // Marching-triangles over the scene triangles; one fan-triangulated
            // convex polygon per (triangle, band). Off by default.
            ContourSource src;
            if (fillStyleQ->filledContours() && contourSourceOf(fillStyleQ, src)) {
                const auto *bandStyle = fillStyleQ->bandStyle();
                const qreal bandOp = qBound(0.0, fillOpacity, 1.0);
                // "Interpolate band boundaries": off fills each cell flat with its band color.
                const bool smoothBands = bandStyle->smoothBands();

                // At far zoom run marching-triangles over the coarse overview so
                // enabling elevation bands on a multi-million-triangle mesh stays
                // affordable; an attribute row has values on the native cells only.
                const auto &contourTris = (useLod && src.byElevation) ? overview : tris;

                // Slice US.3 — class edges + colors from the band style's
                // ClassificationScheme (method-aware: equal interval matches the
                // legacy even spacing; quantile / Jenks bin the contoured values).
                std::vector<double> levels;
                {
                    const QVector<double> edgesV = bandStyle->scheme().levelEdges(
                        src.lo, src.hi,
                        contourSamples(src, bandStyle->scheme(), smoothBands, contourTris));
                    levels.assign(edgesV.cbegin(), edgesV.cend());
                }
                const int nBands = std::max(1, int(levels.size()) - 1);

                // The scheme's below / above colors: outer bands from the data's minimum to the
                // first level and from the last level to the data's maximum (QSG parity).
                const QColor belowCol = bandStyle->scheme().belowColor();
                const QColor aboveCol = bandStyle->scheme().aboveColor();
                const bool outerBelow =
                    belowCol.isValid() && levels.size() >= 2 && src.lo < levels.front();
                const bool outerAbove =
                    aboveCol.isValid() && levels.size() >= 2 && src.hi > levels.back();
                std::vector<double> marchLevels = levels;
                if (outerBelow)
                    marchLevels.insert(marchLevels.begin(), src.lo);
                if (outerAbove)
                    marchLevels.push_back(src.hi);
                const int marchBands = int(marchLevels.size()) - 1;
                const auto bands =
                    smoothBands ? OpenSWMM::Contour::marchingTrianglesIsobands(
                                      contourTris, marchLevels, extractFor(src, true))
                                : OpenSWMM::Contour::flatTriangleBands(contourTris, marchLevels,
                                                                       extractFor(src, false));

                p->setPen(Qt::NoPen);
                for (const auto &bp : bands) {
                    if (bp.verts.size() < 3)
                        continue;
                    const bool isBelow = outerBelow && bp.bandIndex == 0;
                    const bool isAbove = outerAbove && bp.bandIndex == marchBands - 1;
                    const int idx = std::clamp(bp.bandIndex - (outerBelow ? 1 : 0), 0, nBands - 1);
                    QColor col = isBelow   ? belowCol
                                 : isAbove ? aboveCol
                                           : bandStyle->colorForBand(idx, nBands);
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
        }

        // ---- Pass 2: edge rows (MeshEdgeSublayer) ------------------------------
        const float maxSlope = m_layer->m_maxSlope;
        const float invSlope = (maxSlope > 0.f) ? 1.0f / maxSlope : 0.0f;
        // The legacy look of an unkeyed row: the GPU path's two-tier slope classification.
        struct SlopeLook {
            bool useSlopeWidth = true;
            float split = 0.35f;
            QColor thin{0, 0, 0, 130};
            QColor wide{0, 0, 0, 210};
            double thinWidth = 0.35;
            double wideWidth = 0.9;
            Qt::PenStyle stroke = Qt::SolidLine;
        };
        const auto slopeLookOf = [](const MeshEdgeStyle *st) {
            SlopeLook look;
            if (!st)
                return look;
            look.useSlopeWidth = st->useSlopeDrivenWidth();
            look.split = float(st->slopeBreak());
            look.thin = st->color();
            look.wide = st->wideColor();
            look.thinWidth = st->lineWidthPx();
            look.wideWidth = st->wideWidthPx();
            look.stroke = st->dashPattern();
            const auto &scheme = st->scheme();
            const bool customized =
                scheme.mode() == OpenSWMM::Render::ClassificationScheme::ClassMode::Classified &&
                (scheme.classCount() != 2 ||
                 scheme.method() != OpenSWMM::Render::BinMethod::Manual);
            if (customized && scheme.classCount() >= 2) {
                const auto levels = scheme.levelEdges(0.0, 1.0, {});
                if (levels.size() >= 3)
                    look.split = float(levels[1]);
                look.thin = scheme.colorForClass(0, scheme.classCount());
                look.wide = scheme.colorForClass(scheme.classCount() - 1, scheme.classCount());
            }
            return look;
        };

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
            // One walk classifies every candidate edge: a visible BC type is the ring
            // pass's (below); a boundary Wall draws here in the BC Wall color with the
            // first edge row's pens (GPU parity, owner 2026-11-13: interior edges keep
            // the Mesh Edges colors); everything else is wireframe for the rows.
            const bool wallRecolour = slotsUsable && bcStyle->wallVisible();
            std::vector<int> wireEdges, wallEdges;
            wireEdges.reserve(size_t(edgeCount));
            for (int i = 0; i < edgeCount; ++i) {
                const int ei = useEdgeIdx ? visibleEdges[i] : i;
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
                (boundaryWall ? wallEdges : wireEdges).push_back(ei);
            }
            p->setBrush(Qt::NoBrush);
            const auto *firstEdge = m_layer->meshEdgeSublayer();
            const SlopeLook wallLook = slopeLookOf(firstEdge ? firstEdge->edgeStyle() : nullptr);
            if (!wallEdges.empty() && bcStyle && wallLook.stroke != Qt::NoPen) {
                QPen wallThinPen(withOpacity(bcStyle->wallColor(), bcOpacity));
                wallThinPen.setWidthF(wallLook.thinWidth);
                wallThinPen.setCosmetic(true);
                wallThinPen.setStyle(wallLook.stroke);
                QPen wallWidePen(wallThinPen);
                wallWidePen.setWidthF(wallLook.wideWidth);
                for (const int ei : wallEdges) {
                    const SWMM2DMeshLayer::SceneEdge &e = edges[ei];
                    const bool wide =
                        wallLook.useSlopeWidth && hasElev && (e.slope * invSlope > wallLook.split);
                    p->setPen(wide ? wallWidePen : wallThinPen);
                    p->drawLine(e.line);
                }
            }
            // Every visible edge row over the wireframe edges: the legacy thin / wide
            // slope look, or one pen per edge when the row colors (one palette color
            // per category, else the scheme over the observed range) or sizes (linear
            // between the min / max widths) by an attribute; a value without data
            // takes the no-data color and the base width.
            for (const MeshEdgeSublayer *row : edgeRowList) {
                if (!row->isVisible())
                    continue;
                const MeshEdgeStyle *st = row->edgeStyle();
                if (st->dashPattern() == Qt::NoPen)
                    continue;
                const qreal edgeOpacity = row->opacity();
                const bool keyed = st->colorsByAttribute() || !st->widthByAttributeKey().isEmpty();
                if (!keyed) {
                    const SlopeLook look = slopeLookOf(st);
                    QPen thinPen(withOpacity(look.thin, edgeOpacity));
                    thinPen.setWidthF(look.thinWidth);
                    thinPen.setCosmetic(true);
                    thinPen.setStyle(look.stroke);
                    QPen widePen(thinPen);
                    widePen.setColor(withOpacity(look.wide, edgeOpacity));
                    widePen.setWidthF(look.wideWidth);
                    for (const int ei : wireEdges) {
                        const SWMM2DMeshLayer::SceneEdge &e = edges[ei];
                        const bool wide =
                            look.useSlopeWidth && hasElev && (e.slope * invSlope > look.split);
                        p->setPen(wide ? widePen : thinPen);
                        p->drawLine(e.line);
                    }
                    continue;
                }
                const QByteArray colorKey = st->colorByAttributeKey();
                const QVector<float> *colorVals =
                    colorKey.isEmpty() ? nullptr : &m_layer->edgeAttributeValues(colorKey);
                const bool category = colorVals && st->colorsByCategory();
                double cLo = 0.0, cHi = 1.0;
                if (colorVals && !m_layer->edgeAttributeRange(colorKey, &cLo, &cHi)) {
                    cLo = 0.0;
                    cHi = 1.0;
                }
                if (!(cHi > cLo))
                    cHi = cLo + 1.0;
                const auto &scheme = st->scheme();
                const bool classified =
                    colorVals && !category &&
                    scheme.mode() == OpenSWMM::Render::ClassificationScheme::ClassMode::Classified;
                const QVector<double> classEdges =
                    classified ? scheme.levelEdges(cLo, cHi,
                                                   needsSamples(scheme)
                                                       ? m_layer->edgeAttributeSamples(colorKey)
                                                       : QVector<double>{})
                               : QVector<double>{};
                const QByteArray widthKey = st->widthByAttributeKey();
                const QVector<float> *widthVals =
                    widthKey.isEmpty() ? nullptr : &m_layer->edgeAttributeValues(widthKey);
                double wLo = 0.0, wHi = 1.0;
                const bool widthOn =
                    widthVals && m_layer->edgeAttributeRange(widthKey, &wLo, &wHi) && wHi > wLo;
                QPen pen(withOpacity(st->color(), edgeOpacity));
                pen.setCosmetic(true);
                pen.setStyle(st->dashPattern());
                for (const int ei : wireEdges) {
                    const SWMM2DMeshLayer::SceneEdge &e = edges[ei];
                    QColor c = st->color();
                    if (colorVals) {
                        const float v = ei < colorVals->size()
                                            ? (*colorVals)[ei]
                                            : std::numeric_limits<float>::quiet_NaN();
                        if (!std::isfinite(v)) {
                            c = st->noDataColor();
                        } else if (category) {
                            const int cat = int(std::lround(v));
                            if (!st->categoryVisible(cat))
                                continue; // a hidden category is not drawn
                            c = st->categoryColorForValue(cat);
                        } else {
                            c = classified ? scheme.colorForClassified(double(v), classEdges)
                                           : scheme.colorForValue(double(v), cLo, cHi);
                        }
                    }
                    double widthPx = st->lineWidthPx();
                    if (widthOn && ei < widthVals->size() && std::isfinite((*widthVals)[ei])) {
                        const double t =
                            qBound(0.0, (double((*widthVals)[ei]) - wLo) / (wHi - wLo), 1.0);
                        widthPx = st->widthMinPx() + (st->widthMaxPx() - st->widthMinPx()) * t;
                    }
                    pen.setColor(withOpacity(c, edgeOpacity));
                    pen.setWidthF(widthPx);
                    p->setPen(pen);
                    p->drawLine(e.line);
                }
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

        // ---- Pass 3: contour lines per cell row (the row's isolines) -----------
        // Marching-triangles over the row's contour source; line color / width /
        // levels come from the row's IsolineStyle. Off by default.
        for (const MeshFillSublayer *fillSub : cellRows) {
            ContourSource src;
            if (!fillSub->isVisible() || !fillSub->fillStyle()->isolines() ||
                !contourSourceOf(fillSub->fillStyle(), src))
                continue;
            const auto *isoStyle = fillSub->fillStyle()->isolineStyle();
            const double widthPx = isoStyle->lineWidthPx();
            const QColor lineCol = isoStyle->color();

            const auto &contourTris = (useLod && src.byElevation) ? overview : tris;

            // Slice US.3 — interior levels from the isoline ClassificationScheme.
            std::vector<double> levels;
            {
                const auto lv = isoStyle->levelsForRange(
                    src.lo, src.hi, contourSamples(src, isoStyle->scheme(), true, contourTris));
                levels.assign(lv.cbegin(), lv.cend());
            }
            const auto segs =
                OpenSWMM::Contour::marchingTriangles(contourTris, levels, extractFor(src, true));

            QPen pen(withOpacity(lineCol, fillSub->opacity()));
            pen.setWidthF(widthPx);
            pen.setCosmetic(true);
            pen.setCapStyle(Qt::RoundCap);
            p->setPen(pen);
            p->setBrush(Qt::NoBrush);
            for (const auto &s : segs)
                p->drawLine(s.a, s.b);

            // Pass 3b: one label per level at the centroid of its segments, white halo
            // (QSG parity: same text, font and placement).
            if (isoStyle->labels() && !segs.empty()) {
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
                p->setOpacity(p->opacity() * qBound(0.0, fillSub->opacity(), 1.0));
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

        // ---- Pass 5: vertex rows (MeshNodeSublayer) + -------------------------
        // ---- Pass 5b: SWMM-coupled markers (CoupledNodeSublayer) -------------
        // Marker radius is specified in pixels, so convert to scene units via
        // the painter's current scale. A coupled vertex is drawn by the
        // coupled pass only (a row's marker beneath would just muddy the
        // alpha). Every vertex row colors its markers by its attribute (or
        // uniformly) and may size them by another; the coupled markers take
        // the first vertex row's shape.
        if ((nodesVisible || coupledVisible) && !useLod) {
            const auto &nodes = m_layer->m_sceneNodes;
            const QTransform wt = p->worldTransform();
            const double scale = wt.m11();
            const double pxToScene = (scale > 0.0) ? (1.0 / scale) : 1.0;
            const auto *firstVertex = m_layer->meshNodeSublayer();
            const auto *firstNodeStyle = firstVertex ? firstVertex->nodeStyle() : nullptr;
            const auto coupledShape = static_cast<OpenSWMM::Render::MarkerShape>(
                firstNodeStyle ? int(firstNodeStyle->shape()) : 0); // same values 0..3
            if (nodesVisible) {
                for (const MeshNodeSublayer *row : vertexRowList) {
                    if (!row->isVisible())
                        continue;
                    const MeshNodeStyle *st = row->nodeStyle();
                    const qreal nodeOp = row->opacity();
                    const auto shape = static_cast<OpenSWMM::Render::MarkerShape>(int(st->shape()));
                    QPen outline(Qt::NoPen);
                    if (st->outlineWidthPx() > 0.0 && st->outlineColor().alpha() > 0) {
                        outline = QPen(withOpacity(st->outlineColor(), nodeOp));
                        outline.setCosmetic(true);
                        outline.setWidthF(st->outlineWidthPx());
                    }
                    const QByteArray colorKey = st->colorByAttributeKey();
                    const QVector<float> *colorVals =
                        colorKey.isEmpty() ? nullptr : &m_layer->vertexAttributeValues(colorKey);
                    const bool category = colorVals && st->colorsByCategory();
                    double cLo = 0.0, cHi = 1.0;
                    if (colorVals && !m_layer->vertexAttributeRange(colorKey, &cLo, &cHi)) {
                        cLo = 0.0;
                        cHi = 1.0;
                    }
                    if (!(cHi > cLo))
                        cHi = cLo + 1.0;
                    const auto &scheme = st->scheme();
                    const bool classified =
                        colorVals && !category &&
                        scheme.mode() ==
                            OpenSWMM::Render::ClassificationScheme::ClassMode::Classified;
                    const QVector<double> classEdges =
                        classified
                            ? scheme.levelEdges(cLo, cHi,
                                                needsSamples(scheme)
                                                    ? m_layer->vertexAttributeSamples(colorKey)
                                                    : QVector<double>{})
                            : QVector<double>{};
                    const QByteArray sizeKey = st->sizeByAttributeKey();
                    const QVector<float> *sizeVals =
                        sizeKey.isEmpty() ? nullptr : &m_layer->vertexAttributeValues(sizeKey);
                    double sLo = 0.0, sHi = 1.0;
                    const bool sizeOn =
                        sizeVals && m_layer->vertexAttributeRange(sizeKey, &sLo, &sHi) && sHi > sLo;
                    for (int i = 0; i < nodes.size(); ++i) {
                        const SWMM2DMeshLayer::SceneNode &n = nodes[i];
                        if (haveExposed && !exposed.contains(n.pt))
                            continue;
                        if (coupledVisible && n.tagged)
                            continue; // the coupled pass draws it
                        QColor c = st->color();
                        if (colorVals) {
                            const float v = i < colorVals->size()
                                                ? (*colorVals)[i]
                                                : std::numeric_limits<float>::quiet_NaN();
                            if (!std::isfinite(v)) {
                                c = st->noDataColor();
                            } else if (category) {
                                const int cat = int(std::lround(v));
                                if (!st->categoryVisible(cat))
                                    continue; // a hidden category is not drawn
                                c = st->categoryColorForValue(cat);
                            } else {
                                c = classified ? scheme.colorForClassified(double(v), classEdges)
                                               : scheme.colorForValue(double(v), cLo, cHi);
                            }
                        }
                        double sizePx = st->markerSizePx();
                        if (sizeOn && i < sizeVals->size() && std::isfinite((*sizeVals)[i])) {
                            const double t =
                                qBound(0.0, (double((*sizeVals)[i]) - sLo) / (sHi - sLo), 1.0);
                            sizePx = st->sizeMinPx() + (st->sizeMaxPx() - st->sizeMinPx()) * t;
                        }
                        OpenSWMM::Render::drawMarkerShape(p, shape, n.pt, sizePx * pxToScene,
                                                          withOpacity(c, nodeOp), outline);
                    }
                }
            }
            if (coupledVisible) {
                const auto *coupledStyle = coupledSub->coupledStyle();
                const QColor coupledC =
                    coupledStyle ? coupledStyle->color() : QColor(0xff, 0x8c, 0x00, 235);
                const double coupledSzPx = coupledStyle ? coupledStyle->markerSizePx() : 5.0;
                const QColor coupledUsed = withOpacity(coupledC, coupledSub->opacity());
                for (const SWMM2DMeshLayer::SceneNode &n : nodes) {
                    if (!n.tagged || (haveExposed && !exposed.contains(n.pt)))
                        continue;
                    OpenSWMM::Render::drawMarkerShape(p, coupledShape, n.pt,
                                                      coupledSzPx * pxToScene, coupledUsed,
                                                      QPen(Qt::NoPen));
                }
            }
        }

        // Blown-out sealed lids: drawn at every zoom above the coupled markers (QSG parity).
        if (coupledSub && coupledSub->isVisible()) {
            const QVector<QPointF> blown = m_layer->blownOutMarkerPoints();
            if (!blown.isEmpty()) {
                const auto *style = coupledSub->coupledStyle();
                const double scale = p->worldTransform().m11();
                const double pxToScene = scale > 0.0 ? 1.0 / scale : 1.0;
                const auto *firstVertex = m_layer->meshNodeSublayer();
                const int coupledShape = firstVertex && firstVertex->nodeStyle()
                                             ? int(firstVertex->nodeStyle()->shape())
                                             : 0;
                const auto shape = static_cast<OpenSWMM::Render::MarkerShape>(
                    OpenSWMM::Render::CoupledNodeStyle::blownOutShape(coupledShape));
                QPen ring(withOpacity(QColor(255, 255, 255, 230), coupledSub->opacity()));
                ring.setCosmetic(true);
                ring.setWidthF(1.5);
                const QColor fill = withOpacity(style->blownOutColor(), coupledSub->opacity());
                for (const QPointF &pt : blown)
                    if (!haveExposed || exposed.contains(pt))
                        OpenSWMM::Render::drawMarkerShape(
                            p, shape, pt, style->blownOutSizePx() * pxToScene, fill, ring);
            }
        }

        // Direct cell couplings stay visible independently of terrain/vertex LOD.
        for (const auto *sub : {m_layer->coupledCellSublayer(), m_layer->roofCellSublayer()}) {
            if (!sub || !sub->isVisible())
                continue;
            const auto *style = sub->coupledStyle();
            QPen outline(withOpacity(style->outlineColor(), sub->opacity()));
            outline.setCosmetic(true);
            outline.setWidthF(style->outlineWidthPx());
            p->setPen(outline);
            p->setBrush(withOpacity(style->fillColor(), sub->opacity()));
            for (const int index : m_layer->highlightedCells(sub)) {
                const auto &cell = m_layer->mesh().triangles[index];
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
    // the historic visual: fill + edges on, nodes/contours/bands off. The three
    // legacy rows keep their ids; the row API adds more (see the header).
    auto *fillRow = new OpenSWMM::Render::MeshFillSublayer(QStringLiteral("mesh.fill"), this);
    auto *edgeRow = new OpenSWMM::Render::MeshEdgeSublayer(QStringLiteral("mesh.edges"), this);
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
    auto *vertexRow = new OpenSWMM::Render::MeshNodeSublayer(QStringLiteral("mesh.vertices"), this);
    m_coupledNodeSublayer =
        new OpenSWMM::Render::CoupledNodeSublayer(QStringLiteral("mesh.coupledNodes"), this);
    m_coupledCellSublayer =
        new OpenSWMM::Render::CoupledCellSublayer(QStringLiteral("mesh.coupledCells"), this);
    m_roofCellSublayer = new OpenSWMM::Render::CoupledCellSublayer(
        QStringLiteral("mesh.roofCells"), this, tr("Roof Cells"), tr("Cells receiving roof runoff"));
    m_roofCellSublayer->coupledStyle()->setFillColor(QColor(33, 102, 172, 65));
    m_roofCellSublayer->coupledStyle()->setOutlineColor(QColor(33, 102, 172, 235));
    m_gwMarkerSublayer = new OpenSWMM::Render::GroundwaterMarkerSublayer(
        QStringLiteral("mesh.groundwaterMarkers"), this);
    // Paint order (bottom-up): fill → edges → BC ring → vertices → coupled nodes → coupled
    // cells → roof cells → groundwater markers. Rows added later go on top of their kind (insertMeshRow()).
    m_sublayerOrder = {fillRow,
                       edgeRow,
                       m_meshBcSublayer,
                       vertexRow,
                       m_coupledNodeSublayer,
                       m_coupledCellSublayer,
                       m_roofCellSublayer,
                       m_gwMarkerSublayer};

    // Mesh vertices default ON: the renderers' LOD gates
    // (kMarkerMinCellAreaPx — cells ≥ ~14 px across) mean the dots only
    // materialize once the user zooms in close enough to work with
    // individual vertices, so the historic "off to avoid noise" default is
    // superseded by the zoom gate.
    vertexRow->setVisible(true);

    // Seed the fill style's hillshade strength so hillshadeZExag()
    // (= strength × 10) defaults to 3.0 — the historic vertical-exaggeration
    // constant the paint path used before it became theme-driven (Slice
    // AC.4). Without this seed the sublayer default of 0.5 would render relief
    // at zExag=5.0, diverging from the legacy appearance.
    if (auto *fs = fillRow->fillStyle()) {
        fs->setHillshadeStrength(0.3);
        // The historic isoline color (the embedded styles already contour the row's attribute).
        fs->isolineStyle()->setColor(QColor(0x1a, 0x1a, 0x1a, 200));
    }

    // Route any sublayer (visibility / style) change to the renderer and the row styles' edits
    // to the legend inputs (wireSublayer()).
    for (auto *s : std::as_const(m_sublayerOrder))
        wireSublayer(s);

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
    MeshSpatialGrid pickGrid; ///< point picks (locateSceneTriAt): cells two diagonals wide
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
    out.pickGrid.rebuild(out.triBBoxes, 2.0); // point picks: a few dozen candidates a query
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
    m_pickGrid.clear();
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
    m_pickGrid = std::move(heavy.pickGrid);
    m_maxSlope = heavy.maxSlope;

    // ── LOD overview for far-zoom rendering ──────────────────────────────────
    rebuildOverview();

    ++m_geomRevision;
    invalidateSurfaceOwnership();
    refreshSublayerLegendInputs();
    refreshRoofCells();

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
    m_pickGrid.clear();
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
        m_pickGrid = std::move(d->heavy.pickGrid);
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
    refreshRoofCells();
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
        if (auto *edges = meshEdgeSublayer(); edges && edges->edgeStyle())
            m_meshBcSublayer->setWallLegendWidthPx(edges->edgeStyle()->lineWidthPx());
    }

    // One set of inputs per row: the legend and the style panel are const and context-free,
    // so the model supplies what they list (the categories present with their counts, or the
    // observed span and a strided sample for the quantile / natural-breaks edges).
    for (auto *row : cellRows())
        refreshCellRowLegendInputs(row);
    for (auto *row : edgeRows())
        refreshEdgeRowLegendInputs(row);
    for (auto *row : vertexRows())
        refreshVertexRowLegendInputs(row);
}

namespace
{

/*! Category counts of one value per element (quads: one count per cell when \p cells is given).
 * @param[in] vals One value per element (NaN: no data).
 * @param[in] cells Cell index per element, or null when every element counts once.
 * @param[in,out] in Legend inputs receiving counts and the sorted present values. */
void countCategories(const QVector<float> &vals, const QVector<SWMM2DMeshLayer::SceneTri> *cells,
                     OpenSWMM::Render::AttributeLegendInputs &in)
{
    for (int i = 0; i < vals.size(); ++i) {
        // One count per CELL: a quad is two fan entries with the same cell.
        if (cells && i > 0 && (*cells)[i].cell == (*cells)[i - 1].cell)
            continue;
        if (std::isfinite(vals[i]))
            in.counts[int(std::lround(vals[i]))] += 1;
    }
    in.present = QVector<int>(in.counts.keyBegin(), in.counts.keyEnd());
    std::sort(in.present.begin(), in.present.end());
}

} // namespace

void SWMM2DMeshLayer::refreshCellRowLegendInputs(OpenSWMM::Render::MeshFillSublayer *row)
{
    const auto *st = row ? row->fillStyle() : nullptr;
    if (!st)
        return;
    const QByteArray key = st->colorByAttributeKey();
    OpenSWMM::Render::AttributeLegendInputs in;
    double lo = 0.0, hi = 0.0;
    if (!st->colorsByElevation())
        in.hasData = cellAttributeRange(key, &lo, &hi);
    if (st->colorsByCategory()) {
        countCategories(cellAttributeValues(key), &m_sceneTris, in);
        in.names = cellAttributeCategoryNames(key);
        in.categoryBase = st->categoryBase();
    } else if (st->colorsByElevation()) {
        const bool hasElev = !m_sceneTris.isEmpty() && std::isfinite(zMin()) &&
                             std::isfinite(zMax()) && zMax() >= zMin();
        in.hasRange = hasElev;
        in.lo = zMin();
        in.hi = zMax();
        if (hasElev)
            in.samples = elevationSamples();
    } else {
        in.hasRange = in.hasData;
        in.lo = lo;
        in.hi = hi;
        if (in.hasData)
            in.samples = cellAttributeSamples(key);
    }
    // Mesh lengths are in the mesh's units: meters when it is declared SI, else the project's.
    if (m_meshUnitsSI)
        in.depthUnitLabel = QStringLiteral("m");
    else if (auto *us = UnitSystem::instance())
        in.depthUnitLabel = us->depthLabel();
    row->setLegendInputs(in);
}

void SWMM2DMeshLayer::refreshEdgeRowLegendInputs(OpenSWMM::Render::MeshEdgeSublayer *row)
{
    const auto *st = row ? row->edgeStyle() : nullptr;
    if (!st)
        return;
    OpenSWMM::Render::AttributeLegendInputs in;
    if (st->colorsByAttribute()) {
        const QByteArray key = st->colorByAttributeKey();
        double lo = 0.0, hi = 0.0;
        in.hasData = edgeAttributeRange(key, &lo, &hi);
        if (st->colorsByCategory()) {
            countCategories(edgeAttributeValues(key), nullptr, in);
            in.names = edgeAttributeCategoryNames(key);
            in.categoryBase = st->categoryBase();
        } else {
            in.hasRange = in.hasData;
            in.lo = lo;
            in.hi = hi;
            if (in.hasData)
                in.samples = edgeAttributeSamples(key);
        }
    }
    // Mesh lengths are in the mesh's units: meters when it is declared SI, else the project's.
    if (m_meshUnitsSI)
        in.depthUnitLabel = QStringLiteral("m");
    else if (auto *us = UnitSystem::instance())
        in.depthUnitLabel = us->depthLabel();
    row->setLegendInputs(in);
}

void SWMM2DMeshLayer::refreshVertexRowLegendInputs(OpenSWMM::Render::MeshNodeSublayer *row)
{
    const auto *st = row ? row->nodeStyle() : nullptr;
    if (!st)
        return;
    OpenSWMM::Render::AttributeLegendInputs in;
    if (st->colorsByAttribute()) {
        const QByteArray key = st->colorByAttributeKey();
        double lo = 0.0, hi = 0.0;
        in.hasData = vertexAttributeRange(key, &lo, &hi);
        if (st->colorsByCategory()) {
            countCategories(vertexAttributeValues(key), nullptr, in);
            in.names = vertexAttributeCategoryNames(key);
            in.categoryBase = st->categoryBase();
        } else {
            in.hasRange = in.hasData;
            in.lo = lo;
            in.hi = hi;
            if (in.hasData)
                in.samples = vertexAttributeSamples(key);
        }
    }
    // Mesh lengths are in the mesh's units: meters when it is declared SI, else the project's.
    if (m_meshUnitsSI)
        in.depthUnitLabel = QStringLiteral("m");
    else if (auto *us = UnitSystem::instance())
        in.depthUnitLabel = us->depthLabel();
    row->setLegendInputs(in);
}

// ---------------------------------------------------------------------------
// Per-cell attribute coloring — values flow through mesh::cellParamValue()
// so a parameter added to the registry lights up here for free.
// ---------------------------------------------------------------------------

namespace
{

const QVector<float> &emptyFloatVector()
{
    static const QVector<float> empty;
    return empty;
}

/*! Strided finite sample of \p vals, at most \p maxSamples entries — the elevationSamples()
 *  contract, so a classification editor resampling on every keystroke never walks a
 *  multi-million-entry vector. */
QVector<double> stridedFiniteSamples(const QVector<float> &vals, int maxSamples)
{
    QVector<double> out;
    const int n = vals.size();
    if (n == 0)
        return out;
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

/*! Fill \p out.vals with valueOf(i), i in [0, n), as floats, and take the finite range from the
 *  stored floats: the renderer compares the float against the range, and a double minimum
 *  would leave its own smallest entry below it. */
template <class Cache, class F> void fillAttrValues(Cache &out, int n, F &&valueOf)
{
    out.vals.clear();
    out.vals.reserve(n);
    out.hasData = false;
    double lo = std::numeric_limits<double>::max();
    double hi = -std::numeric_limits<double>::max();
    for (int i = 0; i < n; ++i) {
        const float v = float(valueOf(i));
        out.vals.append(v);
        if (std::isfinite(v)) {
            lo = std::min(lo, double(v));
            hi = std::max(hi, double(v));
            out.hasData = true;
        }
    }
    out.lo = out.hasData ? lo : 0.0;
    out.hi = out.hasData ? hi : 0.0;
}

/*! The sorted distinct texts of \p seen into \p names; returns text → index. */
QHash<QString, int> indexCategoryNames(const QSet<QString> &seen, QStringList &names)
{
    names = QStringList(seen.cbegin(), seen.cend());
    names.sort();
    QHash<QString, int> index;
    for (int i = 0; i < names.size(); ++i)
        index.insert(names[i], i);
    return index;
}

} // namespace

SWMM2DMeshLayer::AttrCache *SWMM2DMeshLayer::attrEntry(OpenSWMM::Render::MeshDomain domain,
                                                       const QByteArray &key) const
{
    // Every entry describes the current geometry, attributes and boundary conditions: when
    // any revision moved, drop them all (a key is rebuilt on its next read).
    if (m_attrCacheGeomRev != m_geomRevision || m_attrCacheAttrRev != m_attrRevision ||
        m_attrCacheBcRev != m_bcRevision) {
        for (auto &cache : m_attrCaches)
            cache.clear();
        m_attrCacheGeomRev = m_geomRevision;
        m_attrCacheAttrRev = m_attrRevision;
        m_attrCacheBcRev = m_bcRevision;
    }
    auto &cache = m_attrCaches[int(domain)];
    const auto found = cache.find(key);
    if (found != cache.end())
        return &found->second;
    AttrCache entry;
    bool known = false;
    switch (domain) {
    case OpenSWMM::Render::MeshDomain::Cell:
        known = buildCellAttrEntry(key, entry);
        break;
    case OpenSWMM::Render::MeshDomain::Edge:
        known = buildEdgeAttrEntry(key, entry);
        break;
    case OpenSWMM::Render::MeshDomain::Vertex:
        known = buildVertexAttrEntry(key, entry);
        break;
    }
    if (!known)
        return nullptr;
    return &cache.emplace(key, std::move(entry)).first->second;
}

bool SWMM2DMeshLayer::buildCellAttrEntry(const QByteArray &key, AttrCache &out) const
{
    // The value of one cell, for every catalog key: a registry parameter, a
    // derived cell-table column (Area, Vertices, coupledCount) or a collected
    // string category (tag, ownership text, …), where category i is index i of
    // cellAttributeCategoryNames(key) and an empty text is NaN.
    std::function<double(int)> valueOf;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (isCollectedCategoryKey(key)) {
        out.names = cellAttributeCategoryNames(key);
        QHash<QString, int> index;
        for (int i = 0; i < out.names.size(); ++i)
            index.insert(out.names[i], i);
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
    } else if (key == "gw.zone") {
        out.names = cellAttributeCategoryNames(key); // in zone order
        valueOf = [this, nan](int cell) {
            return cell < m_gwZones.zoneOfCell.size() ? double(m_gwZones.zoneOfCell[cell]) : nan;
        };
    } else if (key.startsWith("gw.")) {
        valueOf = [this, key](int cell) { return groundwaterCellValue(cell, key); };
    } else if (mesh::cellParamSpec(key)) {
        out.names = cellAttributeCategoryNames(key); // an enumeration's labels; else empty
        valueOf = [this, key](int cell) { return mesh::cellParamValue(m_mesh, cell, key); };
    } else {
        return false; // unknown key
    }

    // Parallel to m_sceneTris — the sub-triangle fan, which skips degenerate
    // cells and holds two entries per quad. Each fan entry carries its
    // cell's value (SceneTri::cell); indexing by mesh cell index here would
    // silently shift every color.
    const QVector<SceneTri> &tris = m_sceneTris;
    fillAttrValues(out, tris.size(), [&tris, &valueOf](int i) { return valueOf(tris[i].cell); });
    return true;
}

void SWMM2DMeshLayer::buildCellCornerValues(AttrCache &entry) const
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const int nv = m_mesh.vertices.size();
    const int nt = m_sceneTris.size();
    entry.vertexVals = QVector<float>(nv, float(nan));
    entry.corners.clear();
    if (nv == 0 || nt == 0 || entry.vals.size() != nt)
        return;

    // Pass 1 — every cell spreads its value (its first fan entry) onto its vertices, weighted
    // by its area; a vertex no finite cell touches stays NaN.
    QVector<double> sum(nv, 0.0), weight(nv, 0.0);
    int prevCell = -1;
    for (int i = 0; i < nt; ++i) {
        const SceneTri &st = m_sceneTris[i];
        if (st.cell == prevCell)
            continue; // a quad's second half
        prevCell = st.cell;
        const double v = double(entry.vals[i]);
        if (!std::isfinite(v) || st.cell < 0 || st.cell >= m_mesh.triangles.size())
            continue;
        const mesh::MeshTriangle &t = m_mesh.triangles[st.cell];
        double area = mesh::triangleArea(m_mesh, st.cell);
        if (!(area > 0.0))
            area = 1.0; // a degenerate cell counts as a plain mean
        for (int k = 0; k < t.vertexCount(); ++k) {
            const int vi = t.vertex(k);
            if (vi >= 0 && vi < nv) {
                sum[vi] += v * area;
                weight[vi] += area;
            }
        }
    }
    for (int vi = 0; vi < nv; ++vi)
        if (weight[vi] > 0.0)
            entry.vertexVals[vi] = float(sum[vi] / weight[vi]);

    // Pass 2 — the corners of every fan triangle, in m_sceneTris order: sub-triangle s of a
    // cell has the vertices mesh::cellGeom().sub[s], exactly as writeCellSceneTris() emitted it.
    entry.corners.resize(3 * nt);
    prevCell = -1;
    int sub = 0;
    mesh::CellGeom g;
    for (int i = 0; i < nt; ++i) {
        const SceneTri &st = m_sceneTris[i];
        const bool valid = st.cell >= 0 && st.cell < m_mesh.triangles.size();
        if (st.cell != prevCell) {
            prevCell = st.cell;
            sub = 0;
            g = valid ? mesh::cellGeom(m_mesh.vertices, m_mesh.triangles[st.cell])
                      : mesh::CellGeom{};
        } else {
            ++sub;
        }
        for (int k = 0; k < 3; ++k) {
            const int vi = valid && sub < g.nSub ? g.sub[size_t(sub)][size_t(k)] : -1;
            entry.corners[3 * i + k] = vi >= 0 && vi < nv ? entry.vertexVals[vi] : float(nan);
        }
    }
}

bool SWMM2DMeshLayer::buildEdgeAttrEntry(const QByteArray &key, AttrCache &out) const
{
    using BCType = mesh::MeshBCTypes::Type;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const int n = m_sceneEdges.size();
    const auto slotOf = [this](int i) -> int {
        return i < m_sceneEdgeSlot.size() ? int(m_sceneEdgeSlot[i]) : -1;
    };
    const auto bcOf = [this, slotOf](int i) -> const mesh::MeshEdgeBC * {
        const int slot = slotOf(i);
        return slot >= 0 && slot < m_bc.size() ? &m_bc[slot] : nullptr;
    };
    const auto stageType = [](BCType t) {
        return t == BCType::SpecifiedStageConst || t == BCType::SpecifiedStageTS;
    };
    const auto flowType = [](BCType t) {
        return t == BCType::SpecifiedFlowConst || t == BCType::SpecifiedFlowTS;
    };
    const auto seriesType = [](BCType t) {
        return t == BCType::SpecifiedStageTS || t == BCType::SpecifiedFlowTS;
    };
    std::function<double(int)> valueOf;
    std::function<QString(int)> textOf; // a collected category key's text; empty = none
    if (key == "Length") {
        valueOf = [this](int i) { return m_sceneEdges[i].line.length(); };
    } else if (key == "terrainSlope") {
        valueOf = [this](int i) { return double(m_sceneEdges[i].slope); };
    } else if (key == "Boundary") {
        out.names = {tr("No"), tr("Yes")}; // the edge table's texts
        valueOf = [this, slotOf](int i) {
            const int slot = slotOf(i);
            return slot >= 0 && slot < m_isBoundary.size() && m_isBoundary[slot] ? 1.0 : 0.0;
        };
    } else if (key == "bcType") {
        for (int t = int(BCType::Wall); t <= int(BCType::RatingCurve); ++t)
            out.names << mesh::MeshBCTypes::label(static_cast<BCType>(t));
        valueOf = [bcOf, nan](int i) {
            const auto *bc = bcOf(i);
            return bc ? double(int(bc->type)) : nan;
        };
    } else if (key == "conveyance") {
        valueOf = [bcOf, nan](int i) {
            const auto *bc = bcOf(i);
            return bc ? bc->conveyance : nan;
        };
    } else if (key == "wallDrag") {
        valueOf = [bcOf, nan](int i) {
            const auto *bc = bcOf(i);
            return bc && bc->type == BCType::Wall ? bc->wallDrag : nan;
        };
    } else if (key == "head") {
        valueOf = [bcOf, stageType, nan](int i) {
            const auto *bc = bcOf(i);
            return bc && stageType(bc->type) ? bc->head : nan;
        };
    } else if (key == "slope") {
        valueOf = [bcOf, nan](int i) {
            const auto *bc = bcOf(i);
            return bc && bc->type == BCType::NormalFlow ? bc->slope : nan;
        };
    } else if (key == "flow") {
        valueOf = [bcOf, flowType, nan](int i) {
            const auto *bc = bcOf(i);
            return bc && flowType(bc->type) ? bc->flow : nan;
        };
    } else if (key == "tseries") {
        textOf = [bcOf, seriesType](int i) {
            const auto *bc = bcOf(i);
            return bc && seriesType(bc->type) ? bc->tseries : QString();
        };
    } else if (key == "curve") {
        textOf = [bcOf](int i) {
            const auto *bc = bcOf(i);
            return bc && bc->type == BCType::RatingCurve ? bc->curve : QString();
        };
    } else if (key == "group") {
        textOf = [bcOf](int i) {
            const auto *bc = bcOf(i);
            return bc ? bc->group : QString();
        };
    } else if (key == "segment") {
        // A boundary edge's named segment, by its vertex pair (the edge table's rule).
        QHash<QPair<int, int>, QString> tags;
        for (const mesh::MeshEdge &be : m_mesh.boundaryEdges)
            if (!be.tag.isEmpty())
                tags.insert({qMin(be.v0, be.v1), qMax(be.v0, be.v1)}, be.tag);
        textOf = [this, slotOf, tags](int i) {
            const int slot = slotOf(i);
            const int cell = slot / mesh::kEdgeStride, e = slot % mesh::kEdgeStride;
            if (slot < 0 || cell >= m_mesh.triangles.size())
                return QString();
            int a = -1, b = -1;
            mesh::edgeEndpoints(m_mesh.triangles[cell], e, a, b);
            return tags.value({qMin(a, b), qMax(a, b)});
        };
    } else {
        return false;
    }
    if (textOf) {
        QSet<QString> seen;
        for (int i = 0; i < n; ++i)
            if (const QString text = textOf(i); !text.isEmpty())
                seen.insert(text);
        const QHash<QString, int> index = indexCategoryNames(seen, out.names);
        valueOf = [textOf, index, nan](int i) {
            const int c = index.value(textOf(i), -1);
            return c < 0 ? nan : double(c);
        };
    }
    fillAttrValues(out, n, valueOf);
    return true;
}

bool SWMM2DMeshLayer::buildVertexAttrEntry(const QByteArray &key, AttrCache &out) const
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const int n = m_sceneNodes.size();
    const int nv = m_mesh.vertices.size();
    const auto vertexOf = [this, nv](int i) -> const mesh::MeshVertex * {
        return i < nv ? &m_mesh.vertices[i] : nullptr;
    };
    std::function<double(int)> valueOf;
    std::function<QString(int)> textOf; // a collected category key's text; empty = none
    if (key == "z") {
        valueOf = [vertexOf, nan](int i) {
            const auto *v = vertexOf(i);
            return v ? v->z : nan;
        };
    } else if (key == "couplingCd") {
        valueOf = [vertexOf, nan](int i) {
            const auto *v = vertexOf(i);
            return v && !v->coupledNode.isEmpty() ? v->couplingCd : nan;
        };
    } else if (key == "couplingArea") {
        valueOf = [vertexOf, nan](int i) {
            const auto *v = vertexOf(i);
            return v && !v->coupledNode.isEmpty() ? v->couplingArea : nan;
        };
    } else if (key == "Marker") {
        // The distinct marker numbers in numeric order; each is its own category.
        QSet<int> markers;
        for (int i = 0; i < n; ++i)
            if (const auto *v = vertexOf(i))
                markers.insert(v->marker);
        QList<int> sorted(markers.cbegin(), markers.cend());
        std::sort(sorted.begin(), sorted.end());
        QHash<int, int> index;
        for (int k = 0; k < sorted.size(); ++k) {
            index.insert(sorted[k], k);
            out.names << QString::number(sorted[k]);
        }
        valueOf = [vertexOf, index, nan](int i) {
            const auto *v = vertexOf(i);
            const int c = v ? index.value(v->marker, -1) : -1;
            return c < 0 ? nan : double(c);
        };
    } else if (key == "tag") {
        textOf = [vertexOf](int i) {
            const auto *v = vertexOf(i);
            return v ? v->tag : QString();
        };
    } else if (key == "coupledNode") {
        textOf = [vertexOf](int i) {
            const auto *v = vertexOf(i);
            return v ? v->coupledNode : QString();
        };
    } else {
        return false;
    }
    if (textOf) {
        QSet<QString> seen;
        for (int i = 0; i < n; ++i)
            if (const QString text = textOf(i); !text.isEmpty())
                seen.insert(text);
        const QHash<QString, int> index = indexCategoryNames(seen, out.names);
        valueOf = [textOf, index, nan](int i) {
            const int c = index.value(textOf(i), -1);
            return c < 0 ? nan : double(c);
        };
    }
    fillAttrValues(out, n, valueOf);
    return true;
}

const QVector<float> &SWMM2DMeshLayer::cellAttributeValues(const QByteArray &key) const
{
    const AttrCache *e = attrEntry(OpenSWMM::Render::MeshDomain::Cell, key);
    return e ? e->vals : emptyFloatVector();
}

const QVector<float> &SWMM2DMeshLayer::cellAttributeCornerValues(const QByteArray &key) const
{
    AttrCache *e = attrEntry(OpenSWMM::Render::MeshDomain::Cell, key);
    if (!e)
        return emptyFloatVector();
    if (e->corners.isEmpty() && !e->vals.isEmpty())
        buildCellCornerValues(*e);
    return e->corners;
}

QVector<double> SWMM2DMeshLayer::cellAttributeCornerSamples(const QByteArray &key,
                                                            int maxSamples) const
{
    AttrCache *e = attrEntry(OpenSWMM::Render::MeshDomain::Cell, key);
    if (!e)
        return {};
    if (e->corners.isEmpty() && !e->vals.isEmpty())
        buildCellCornerValues(*e);
    return stridedFiniteSamples(e->vertexVals, maxSamples);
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
    if (key == "gw.zone") {
        QStringList names;
        for (const auto &zone : m_gwZones.zones)
            names << zone.name;
        return names;
    }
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
    const AttrCache *e = attrEntry(OpenSWMM::Render::MeshDomain::Cell, key);
    if (!e || !e->hasData)
        return false;
    if (vMin)
        *vMin = e->lo;
    if (vMax)
        *vMax = e->hi;
    return true;
}

QVector<double> SWMM2DMeshLayer::cellAttributeSamples(const QByteArray &key, int maxSamples) const
{
    return stridedFiniteSamples(cellAttributeValues(key), maxSamples);
}

const QVector<float> &SWMM2DMeshLayer::edgeAttributeValues(const QByteArray &key) const
{
    const AttrCache *e = attrEntry(OpenSWMM::Render::MeshDomain::Edge, key);
    return e ? e->vals : emptyFloatVector();
}

QStringList SWMM2DMeshLayer::edgeAttributeCategoryNames(const QByteArray &key) const
{
    const AttrCache *e = attrEntry(OpenSWMM::Render::MeshDomain::Edge, key);
    return e ? e->names : QStringList();
}

QVector<double> SWMM2DMeshLayer::edgeAttributeSamples(const QByteArray &key, int maxSamples) const
{
    return stridedFiniteSamples(edgeAttributeValues(key), maxSamples);
}

bool SWMM2DMeshLayer::edgeAttributeRange(const QByteArray &key, double *vMin, double *vMax) const
{
    const AttrCache *e = attrEntry(OpenSWMM::Render::MeshDomain::Edge, key);
    if (!e || !e->hasData)
        return false;
    if (vMin)
        *vMin = e->lo;
    if (vMax)
        *vMax = e->hi;
    return true;
}

const QVector<float> &SWMM2DMeshLayer::vertexAttributeValues(const QByteArray &key) const
{
    const AttrCache *e = attrEntry(OpenSWMM::Render::MeshDomain::Vertex, key);
    return e ? e->vals : emptyFloatVector();
}

QStringList SWMM2DMeshLayer::vertexAttributeCategoryNames(const QByteArray &key) const
{
    const AttrCache *e = attrEntry(OpenSWMM::Render::MeshDomain::Vertex, key);
    return e ? e->names : QStringList();
}

QVector<double> SWMM2DMeshLayer::vertexAttributeSamples(const QByteArray &key, int maxSamples) const
{
    return stridedFiniteSamples(vertexAttributeValues(key), maxSamples);
}

bool SWMM2DMeshLayer::vertexAttributeRange(const QByteArray &key, double *vMin, double *vMax) const
{
    const AttrCache *e = attrEntry(OpenSWMM::Render::MeshDomain::Vertex, key);
    if (!e || !e->hasData)
        return false;
    if (vMin)
        *vMin = e->lo;
    if (vMax)
        *vMax = e->hi;
    return true;
}

void SWMM2DMeshLayer::rebuildVertexAdjacency()
{
    // Logic lives in buildVertexAdjacency so the deferred background build
    // (finishSceneGeometryAsync) shares it.
    buildVertexAdjacency(m_mesh, m_vertTriPtr, m_vertTriIdx);
}

namespace
{

/*! Owner 2026-12-10 (P1): \p f(index) for every entry of the grid cells \p rect touches, read
 *  straight from the CSR arrays (MeshSpatialGrid::query's walk without its result vector or its
 *  visited set): an entry spanning several cells is seen once per cell, which a nearest search
 *  tolerates. Nothing while the grid is unbuilt, for a rectangle off its extent or not finite. */
template <typename F>
void forEachGridCandidate(const MeshSpatialGrid &grid, const QRectF &rect, F f)
{
    if (grid.isEmpty() || !std::isfinite(rect.left()) || !std::isfinite(rect.top()) ||
        !std::isfinite(rect.width()) || !std::isfinite(rect.height()))
        return;
    if (rect.right() < grid.extent.left() || rect.left() > grid.extent.right() ||
        rect.bottom() < grid.extent.top() || rect.top() > grid.extent.bottom())
        return;
    const auto column = [&](double x) {
        return std::clamp(int(std::floor((x - grid.extent.left()) / grid.cellW)), 0, grid.cols - 1);
    };
    const auto row = [&](double y) {
        return std::clamp(int(std::floor((y - grid.extent.top()) / grid.cellH)), 0, grid.rows - 1);
    };
    const int cx0 = column(rect.left());
    const int cx1 = column(rect.right());
    const int cy0 = row(rect.top());
    const int cy1 = row(rect.bottom());
    const int *data = grid.cellIndices.constData();
    for (int cy = cy0; cy <= cy1; ++cy)
        for (int cx = cx0; cx <= cx1; ++cx) {
            const int k = cy * grid.cols + cx;
            for (int p = grid.cellOffsets[k]; p < grid.cellOffsets[k + 1]; ++p)
                f(data[p]);
        }
}

} // namespace

int SWMM2DMeshLayer::pickVertexAt(double sx, double sy, double tolPx, double pxPerSceneUnit) const
{
    if (m_sceneNodes.isEmpty() || pxPerSceneUnit <= 0.0)
        return -1;
    const double tolScene = tolPx / pxPerSceneUnit;
    const double tolSq = tolScene * tolScene;
    int best = -1;
    double bestSq = tolSq;
    // The nearest vertex within the tolerance; among equals the later index (the scan over every
    // vertex kept the last one it met).
    const auto consider = [&](int i) {
        const double dx = m_sceneNodes[i].pt.x() - sx;
        const double dy = m_sceneNodes[i].pt.y() - sy;
        const double d2 = dx * dx + dy * dy;
        if (d2 < bestSq || (d2 == bestSq && i > best)) {
            bestSq = d2;
            best = i;
        }
    };
    // Owner 2026-12-10 (P1): through the paint grid where it is built (the vertices of the cells
    // whose display triangles' boxes meet the tolerance square: a vertex within reach belongs to
    // one), the whole list while it is not (a progressive load).
    if (m_triGrid.isEmpty()) {
        for (int i = 0; i < m_sceneNodes.size(); ++i)
            consider(i);
        return best;
    }
    const QRectF reach(sx - tolScene, sy - tolScene, 2.0 * tolScene, 2.0 * tolScene);
    forEachGridCandidate(m_triGrid, reach, [&](int t) {
        const int cell = t >= 0 && t < m_sceneTris.size() ? m_sceneTris[t].cell : -1;
        if (cell < 0 || cell >= m_mesh.triangles.size())
            return;
        const mesh::MeshTriangle &tri = m_mesh.triangles[cell];
        const int nv = tri.vertexCount();
        for (int k = 0; k < nv; ++k) {
            const int v = tri.vertex(k);
            if (v >= 0 && v < m_sceneNodes.size())
                consider(v);
        }
    });
    return best;
}

int SWMM2DMeshLayer::pickEdgeAt(double sx, double sy, double tolPx, double pxPerSceneUnit,
                                bool boundaryOnly) const
{
    if (m_sceneNodes.isEmpty() || pxPerSceneUnit <= 0.0)
        return -1;
    const double tolScene = tolPx / pxPerSceneUnit;
    const double tolSq = tolScene * tolScene;

    int best = -1;
    double bestSq = tolSq;
    // The nearest edge's slot within the tolerance; among equals the later slot (the scan over
    // every cell's edges kept the last one it met).
    const auto consider = [&](const QPointF &a, const QPointF &b, int flat) {
        const double dx = b.x() - a.x();
        const double dy = b.y() - a.y();
        const double lenSq = dx * dx + dy * dy;
        if (lenSq <= 0.0)
            return;
        double u = ((sx - a.x()) * dx + (sy - a.y()) * dy) / lenSq;
        u = qBound(0.0, u, 1.0);
        const double px = a.x() + u * dx;
        const double py = a.y() + u * dy;
        const double ex = sx - px, ey = sy - py;
        const double d2 = ex * ex + ey * ey;
        if (d2 < bestSq || (d2 == bestSq && flat > best)) {
            bestSq = d2;
            best = flat;
        }
    };
    const auto wanted = [&](int flat) {
        return !boundaryOnly || (flat < m_isBoundary.size() && m_isBoundary[flat]);
    };
    if (m_edgeGrid.isEmpty() || m_sceneEdgeSlot.size() != m_sceneEdges.size()) {
        // Every cell's edges: a progressive load has no grid yet.
        const int nt = m_mesh.triangles.size();
        for (int t = 0; t < nt; ++t) {
            const auto &tri = m_mesh.triangles[t];
            if (!cellVerticesValid(tri, m_sceneNodes.size()))
                continue;

            // Edge local e = (v[(e+1)%nv], v[(e+2)%nv]) — engine convention.
            const int nv = tri.vertexCount();
            for (int e = 0; e < nv; ++e) {
                const int flat = mesh::edgeSlot(t, e);
                if (!wanted(flat))
                    continue;
                int va = -1, vb = -1;
                mesh::edgeEndpoints(tri, e, va, vb);
                consider(m_sceneNodes[va].pt, m_sceneNodes[vb].pt, flat);
            }
        }
    } else {
        // Owner 2026-12-10 (P1): the paint grid's edges whose boxes meet the tolerance square,
        // each edge once under the slot of the first cell that pushed it (buildMeshHeavyGeom);
        // the clicked cell's half of an interior edge comes from the swap below.
        const QRectF reach(sx - tolScene, sy - tolScene, 2.0 * tolScene, 2.0 * tolScene);
        forEachGridCandidate(m_edgeGrid, reach, [&](int i) {
            if (i < 0 || i >= m_sceneEdges.size())
                return;
            const int flat = m_sceneEdgeSlot[i];
            if (flat < 0 || !wanted(flat))
                return;
            const QLineF &line = m_sceneEdges[i].line;
            consider(line.p1(), line.p2(), flat);
        });
    }
    // Owner 2026-12-10 (P3): an interior edge has a half in each of its two cells, and the half
    // in the clicked cell is the side a boundary condition or a flux plot means; the scan above
    // keeps whichever came last. No swap without adjacency (a progressive load: findEdgeNeighbour
    // gives none) or for a click outside every cell.
    if (best >= 0) {
        const int clicked = locateTriangleAt(sx, sy);
        if (clicked >= 0 && clicked != mesh::slotCell(best)) {
            const QPair<int, int> other =
                findEdgeNeighbour(mesh::slotCell(best), mesh::slotLocal(best));
            if (other.first == clicked)
                best = mesh::edgeSlot(other.first, other.second);
        }
    }
    return best;
}

namespace
{

/*! Owner 2026-12-10 (P4): whether scene point (sx, sy) lies in \p tri: a bounding-box cull, then
 *  barycentric coordinates with a tiny tolerance on the sides (locateSceneTriAt's test). */
bool pointInSceneTri(const SWMM2DMeshLayer::SceneTri &tri, double sx, double sy)
{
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
}

/*! Whether segment ab meets \p rect: an end inside, or a crossing of one of its sides
 *  (QLineF::BoundedIntersection; a segment along a side does not count). */
bool segmentIntersectsRect(const QPointF &a, const QPointF &b, const QRectF &rect)
{
    if (rect.contains(a) || rect.contains(b))
        return true;
    const QLineF segment(a, b);
    const QPointF corners[4] = {rect.topLeft(), rect.topRight(), rect.bottomRight(),
                                rect.bottomLeft()};
    for (int i = 0; i < 4; ++i) {
        if (segment.intersects(QLineF(corners[i], corners[(i + 1) % 4])) ==
            QLineF::BoundedIntersection)
            return true;
    }
    return false;
}

/*! Whether \p tri and \p rect overlap: a side of the triangle meets the rectangle, or the
 *  rectangle lies inside the triangle (then so does its first corner). */
bool triIntersectsRect(const SWMM2DMeshLayer::SceneTri &tri, const QRectF &rect)
{
    return segmentIntersectsRect(tri.a, tri.b, rect) || segmentIntersectsRect(tri.b, tri.c, rect) ||
           segmentIntersectsRect(tri.c, tri.a, rect) ||
           pointInSceneTri(tri, rect.left(), rect.top());
}

/*! Whether \p tri and the closed polygon \p poly overlap: a corner of either inside the other, or
 *  a side of the triangle crossing a side of the polygon. */
bool triIntersectsPolygon(const SWMM2DMeshLayer::SceneTri &tri, const QPolygonF &poly)
{
    for (const QPointF &corner : {tri.a, tri.b, tri.c})
        if (poly.containsPoint(corner, Qt::OddEvenFill))
            return true;
    const int n = poly.size();
    for (int i = 0; i < n; ++i) {
        const QPointF &p = poly[i];
        if (pointInSceneTri(tri, p.x(), p.y()))
            return true;
        const QLineF side(p, poly[(i + 1) % n]);
        for (const QLineF &edge :
             {QLineF(tri.a, tri.b), QLineF(tri.b, tri.c), QLineF(tri.c, tri.a)})
            if (side.intersects(edge) == QLineF::BoundedIntersection)
                return true;
    }
    return false;
}

/*! The cells, ascending, with a display-fan triangle that passes \p test, among the triangles
 *  whose bounding boxes meet \p bounds (the paint grid's candidates; every triangle while the
 *  grid is unbuilt, as during a progressive load). */
template <typename Test>
QVector<int> cellsWhere(const QVector<SWMM2DMeshLayer::SceneTri> &tris, const MeshSpatialGrid &grid,
                        int cellCount, const QRectF &bounds, Test test)
{
    std::vector<char> marked(std::size_t(std::max(cellCount, 0)), 0);
    const auto consider = [&](int t) {
        const int cell = tris[t].cell;
        if (cell >= 0 && cell < cellCount && !marked[std::size_t(cell)] && test(tris[t]))
            marked[std::size_t(cell)] = 1;
    };
    if (grid.isEmpty()) {
        for (int t = 0; t < tris.size(); ++t)
            consider(t);
    } else {
        for (int t : grid.query(bounds))
            if (t >= 0 && t < tris.size())
                consider(t);
    }
    QVector<int> hits;
    for (int c = 0; c < cellCount; ++c)
        if (marked[std::size_t(c)])
            hits.push_back(c);
    return hits;
}

} // namespace

int SWMM2DMeshLayer::locateTriangleAt(double sx, double sy) const
{
    const int st = locateSceneTriAt(sx, sy);
    return st < 0 ? -1 : m_sceneTris[st].cell;
}

int SWMM2DMeshLayer::locateSceneTriAt(double sx, double sy) const
{
    // Bbox cull + barycentric point-in-triangle test for one fan triangle
    // index (a quad is hit through either of its two sub-triangles).
    auto hits = [&](int t) -> bool { return pointInSceneTri(m_sceneTris[t], sx, sy); };

    // Fast path: the pick grid (cells two diagonals wide, unlike the culling grid's sixteen)
    // narrows the search to the one cell containing the point — a few dozen candidates
    // instead of a full O(n) scan or the culling grid's thousand (owner 2026-12-11: the 3D
    // view's ray march picks per step). The containing triangle is in that cell.
    if (!m_pickGrid.isEmpty()) {
        const int *b = nullptr, *e = nullptr;
        m_pickGrid.candidatesAtPoint(sx, sy, b, e);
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

QVector<int> SWMM2DMeshLayer::pickCellsInRect(const QRectF &sceneRect) const
{
    // Owner 2026-12-10 (P4): every cell a fan triangle of which overlaps the rectangle, through
    // the paint grid's candidates when it is built (a progressive load has none yet).
    if (sceneRect.isNull() || m_sceneTris.isEmpty())
        return {};
    return cellsWhere(m_sceneTris, m_triGrid, m_mesh.triangles.size(), sceneRect,
                      [&](const SceneTri &tri) { return triIntersectsRect(tri, sceneRect); });
}

QVector<int> SWMM2DMeshLayer::pickCellsInPolygon(const QPolygonF &scenePoly) const
{
    if (scenePoly.size() < 3 || m_sceneTris.isEmpty())
        return {};
    return cellsWhere(m_sceneTris, m_triGrid, m_mesh.triangles.size(), scenePoly.boundingRect(),
                      [&](const SceneTri &tri) { return triIntersectsPolygon(tri, scenePoly); });
}

QVector<int> SWMM2DMeshLayer::pickEdgesInRect(const QRectF &sceneRect, bool boundaryOnly) const
{
    // Owner 2026-12-10 (P4): every edge that meets the rectangle (its segment, not its midpoint),
    // from the cells the rectangle overlaps; both halves of an interior edge, as before.
    QVector<int> found;
    if (sceneRect.isNull() || m_sceneNodes.isEmpty())
        return found;
    for (int c : pickCellsInRect(sceneRect)) {
        const auto &tri = m_mesh.triangles[c];
        if (!cellVerticesValid(tri, m_sceneNodes.size()))
            continue;
        const int nv = tri.vertexCount();
        for (int e = 0; e < nv; ++e) {
            const int flat = mesh::edgeSlot(c, e);
            if (boundaryOnly && (flat >= m_isBoundary.size() || !m_isBoundary[flat]))
                continue;
            int va = -1, vb = -1;
            mesh::edgeEndpoints(tri, e, va, vb);
            if (segmentIntersectsRect(m_sceneNodes[va].pt, m_sceneNodes[vb].pt, sceneRect))
                found.push_back(flat);
        }
    }
    return found;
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

void SWMM2DMeshLayer::setBlownOutNodes(const QSet<QString> &nodes, bool sealedLids)
{
    if (m_coupledNodeSublayer)
        m_coupledNodeSublayer->setSealedLidsPresent(sealedLids || !nodes.isEmpty());
    if (m_blownOutNodes == nodes)
        return;
    m_blownOutNodes = nodes;
    emit repaintRequested();
}

QVector<QPointF> SWMM2DMeshLayer::blownOutMarkerPoints() const
{
    QVector<QPointF> points;
    if (m_blownOutNodes.isEmpty())
        return points;
    QSet<QString> marked;
    const int n = int(std::min<qsizetype>(m_mesh.vertices.size(), m_sceneNodes.size()));
    for (int i = 0; i < n; ++i) {
        if (!m_sceneNodes[i].tagged)
            continue;
        const QString &node = m_mesh.vertices[i].coupledNode;
        if (m_blownOutNodes.contains(node)) {
            points.append(m_sceneNodes[i].pt);
            marked.insert(node);
        }
    }
    for (const auto &row : m_mesh.cellCouplings) {
        if (marked.contains(row.nodeId) || !m_blownOutNodes.contains(row.nodeId) || row.tri < 0 ||
            row.tri >= m_mesh.triangles.size())
            continue;
        const auto &cell = m_mesh.triangles[row.tri];
        QPointF sum;
        int count = 0;
        for (int k = 0; k < cell.vertexCount(); ++k) {
            const int v = cell.vertex(k);
            if (v >= 0 && v < m_sceneNodes.size()) {
                sum += m_sceneNodes[v].pt;
                ++count;
            }
        }
        if (count > 0) {
            points.append(sum / count);
            marked.insert(row.nodeId);
        }
    }
    return points;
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
    ++m_attrRevision; // vertex attribute caches follow the edit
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
    ++m_attrRevision; // vertex attribute caches follow the edit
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
    ++m_attrRevision; // vertex attribute caches follow the edit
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
    const auto *row = meshNodeSublayer();
    return row && row->isVisible();
}

void SWMM2DMeshLayer::setShowMeshNodes(bool show)
{
    if (auto *row = meshNodeSublayer())
        row->setVisible(show);
}

bool SWMM2DMeshLayer::showEdges() const
{
    const auto *row = meshEdgeSublayer();
    return row && row->isVisible();
}

void SWMM2DMeshLayer::setShowEdges(bool show)
{
    if (auto *row = meshEdgeSublayer())
        row->setVisible(show);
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
    if (const auto *row = meshFillSublayer(); row && row->fillStyle())
        return row->fillStyle()->hillshadeStrength() * 10.0;
    return 3.0;
}

double SWMM2DMeshLayer::hillshadeMinLit() const
{
    return m_hillshadeMinLit;
}

void SWMM2DMeshLayer::setHillshadeZExag(double factor)
{
    factor = qBound(0.0, factor, 100.0);
    if (auto *row = meshFillSublayer(); row && row->fillStyle())
        row->fillStyle()->setHillshadeStrength(factor / 10.0);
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

// Contour setters (projectserializer.cpp's legacy keys) — forward to the first cell row's
// contour toggles and embedded styles (workplans/MESH_STYLE_ROWS_2026-12-03.md, Phase 3).
namespace
{

OpenSWMM::Render::MeshFillStyle *firstCellStyle(const SWMM2DMeshLayer &layer)
{
    auto *row = layer.meshFillSublayer();
    return row ? row->fillStyle() : nullptr;
}

} // namespace

bool SWMM2DMeshLayer::showContours() const
{
    const auto *st = firstCellStyle(*this);
    return st && st->isolines();
}

int SWMM2DMeshLayer::contourIntervalCount() const
{
    if (const auto *st = firstCellStyle(*this))
        return st->isolineStyle()->isoValueCount();
    return 10;
}

QColor SWMM2DMeshLayer::contourColor() const
{
    if (const auto *st = firstCellStyle(*this))
        return st->isolineStyle()->color();
    return QColor(0x1a, 0x1a, 0x1a, 200);
}

double SWMM2DMeshLayer::contourLineWidth() const
{
    if (const auto *st = firstCellStyle(*this))
        return st->isolineStyle()->lineWidthPx();
    return 1.0;
}

void SWMM2DMeshLayer::setShowContours(bool show)
{
    if (auto *st = firstCellStyle(*this))
        st->setIsolines(show);
}

void SWMM2DMeshLayer::setContourIntervalCount(int n)
{
    n = qBound(1, n, 200);
    if (auto *st = firstCellStyle(*this)) {
        st->isolineStyle()->setIsoValueCount(n);
        st->bandStyle()->setBandCount(n);
    }
}

void SWMM2DMeshLayer::setContourColor(const QColor &c)
{
    if (!c.isValid())
        return;
    if (auto *st = firstCellStyle(*this))
        st->isolineStyle()->setColor(c);
}

void SWMM2DMeshLayer::setContourLineWidth(double widthPx)
{
    widthPx = qBound(0.25, widthPx, 10.0);
    if (auto *st = firstCellStyle(*this))
        st->isolineStyle()->setLineWidthPx(widthPx);
}

// Filled iso-bands — the first cell row's "filled contours" display. The row's one opacity
// covers its fill, bands and lines.
bool SWMM2DMeshLayer::filledContours() const
{
    const auto *st = firstCellStyle(*this);
    return st && st->filledContours();
}

double SWMM2DMeshLayer::filledContoursOpacity() const
{
    const auto *row = meshFillSublayer();
    return row ? row->opacity() : 0.55;
}

void SWMM2DMeshLayer::setFilledContours(bool filled)
{
    if (auto *st = firstCellStyle(*this))
        st->setFilledContours(filled);
}

void SWMM2DMeshLayer::setFilledContoursOpacity(double a)
{
    a = qBound(0.0, a, 1.0);
    if (auto *row = meshFillSublayer())
        row->setOpacity(a);
}

QList<OpenSWMM::Render::ISublayer *> SWMM2DMeshLayer::sublayers() const
{
    // Paint order is list order (bottom-up); the constructor seeds it (cell rows → edge rows →
    // BC ring → vertex rows → coupled nodes → coupled cells → groundwater markers), the row
    // API inserts into it and moveSublayer() reorders it (Slice GUI-2026-05-30 §2).
    return m_sublayerOrder;
}

bool SWMM2DMeshLayer::moveSublayer(int from, int to)
{
    if (from < 0 || from >= m_sublayerOrder.size() || to < 0 || to >= m_sublayerOrder.size() ||
        from == to)
        return false;
    m_sublayerOrder.move(from, to);
    // The style panel lists the rows in paint order, so a reorder is a row change to it (the
    // results idiom: resultSublayersChanged on every move).
    emit meshSublayersChanged();
    emit repaintRequested();
    return true;
}

// ─── Style rows (workplans/MESH_STYLE_ROWS_2026-12-03.md, Phase 3) ─────────

namespace
{

template <typename Row> Row *firstRowOf(const QList<OpenSWMM::Render::ISublayer *> &order)
{
    for (auto *sub : order)
        if (auto *row = qobject_cast<Row *>(sub))
            return row;
    return nullptr;
}

template <typename Row> QList<Row *> rowsOf(const QList<OpenSWMM::Render::ISublayer *> &order)
{
    QList<Row *> out;
    for (auto *sub : order)
        if (auto *row = qobject_cast<Row *>(sub))
            out.append(row);
    return out;
}

QString meshRowId(const char *prefix, const QString &requested)
{
    if (!requested.isEmpty())
        return requested;
    return QLatin1String(prefix) + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

} // namespace

OpenSWMM::Render::MeshFillSublayer *SWMM2DMeshLayer::meshFillSublayer() const
{
    return firstRowOf<OpenSWMM::Render::MeshFillSublayer>(m_sublayerOrder);
}

OpenSWMM::Render::MeshEdgeSublayer *SWMM2DMeshLayer::meshEdgeSublayer() const
{
    return firstRowOf<OpenSWMM::Render::MeshEdgeSublayer>(m_sublayerOrder);
}

OpenSWMM::Render::MeshNodeSublayer *SWMM2DMeshLayer::meshNodeSublayer() const
{
    return firstRowOf<OpenSWMM::Render::MeshNodeSublayer>(m_sublayerOrder);
}

QList<OpenSWMM::Render::MeshFillSublayer *> SWMM2DMeshLayer::cellRows() const
{
    return rowsOf<OpenSWMM::Render::MeshFillSublayer>(m_sublayerOrder);
}

QList<OpenSWMM::Render::MeshEdgeSublayer *> SWMM2DMeshLayer::edgeRows() const
{
    return rowsOf<OpenSWMM::Render::MeshEdgeSublayer>(m_sublayerOrder);
}

QList<OpenSWMM::Render::MeshNodeSublayer *> SWMM2DMeshLayer::vertexRows() const
{
    return rowsOf<OpenSWMM::Render::MeshNodeSublayer>(m_sublayerOrder);
}

QStringList SWMM2DMeshLayer::sublayerGroups() const
{
    return {tr("Vertices"), tr("Edges"), tr("Cells")};
}

int SWMM2DMeshLayer::sublayerGroup(const OpenSWMM::Render::ISublayer *sublayer) const
{
    if (qobject_cast<const OpenSWMM::Render::MeshNodeSublayer *>(sublayer))
        return 0;
    if (qobject_cast<const OpenSWMM::Render::MeshEdgeSublayer *>(sublayer))
        return 1;
    if (qobject_cast<const OpenSWMM::Render::MeshFillSublayer *>(sublayer))
        return 2;
    return -1;
}

void SWMM2DMeshLayer::wireSublayer(OpenSWMM::Render::ISublayer *sub)
{
    if (!sub)
        return;
    // repaintRequested() is what the QSG renderer connects to in SWMM2DMeshQSGRenderer::setLayer,
    // so this single hop covers every sublayer state mutation.
    QObject::connect(sub, &OpenSWMM::Render::ISublayer::invalidated, this,
                     [this]() { emit repaintRequested(); });
    // A row's legend inputs follow its style (the attribute, the category base, the wireframe
    // width the BC legend's Wall row previews), not only attribute edits.
    if (sublayerGroup(sub) >= 0)
        QObject::connect(sub->style(), &OpenSWMM::Render::SublayerStyle::styleChanged, this,
                         [this]() { scheduleLegendInputRefresh(); });
}

void SWMM2DMeshLayer::insertMeshRow(OpenSWMM::Render::ISublayer *sub)
{
    const int group = sublayerGroup(sub);
    qsizetype at = -1;
    // On top of its own kind …
    for (qsizetype i = m_sublayerOrder.size() - 1; i >= 0 && at < 0; --i)
        if (sublayerGroup(m_sublayerOrder[i]) == group)
            at = i + 1;
    if (at < 0) {
        // … else below whichever comes first of a row of a kind drawn above it and the fixed
        // row that historically followed it (the BC ring, or the coupled nodes for vertices).
        for (qsizetype i = 0; i < m_sublayerOrder.size() && at < 0; ++i)
            if (const int g = sublayerGroup(m_sublayerOrder[i]); g >= 0 && g < group)
                at = i;
        OpenSWMM::Render::ISublayer *anchor =
            group == 0 ? static_cast<OpenSWMM::Render::ISublayer *>(m_coupledNodeSublayer)
                       : static_cast<OpenSWMM::Render::ISublayer *>(m_meshBcSublayer);
        const qsizetype anchorAt = anchor ? m_sublayerOrder.indexOf(anchor) : -1;
        if (anchorAt >= 0 && (at < 0 || anchorAt < at))
            at = anchorAt;
    }
    m_sublayerOrder.insert(at < 0 ? m_sublayerOrder.size() : at, sub);
    emit meshSublayersChanged();
    emit childrenChanged();
    emit repaintRequested();
}

OpenSWMM::Render::MeshFillSublayer *SWMM2DMeshLayer::addCellSublayer(const QByteArray &key,
                                                                     const QString &requestedId)
{
    const QString id = meshRowId("mesh.cell.", requestedId);
    if (OpenSWMM::Render::ISublayerHost::findSublayer(*this, id))
        return nullptr;
    auto *sub = new OpenSWMM::Render::MeshFillSublayer(id, this);
    auto *st = sub->fillStyle();
    st->setColorByAttributeKey(key);
    if (!st->colorsByElevation() && !st->colorsByCategory()) {
        // A numeric attribute reads better on a perceptual ramp than on the elevation's
        // Terrain palette (the single Cell Fill switched to it the same way).
        OpenSWMM::Render::ClassificationScheme s;
        s.setMode(OpenSWMM::Render::ClassificationScheme::ClassMode::Continuous);
        s.setRampName(QStringLiteral("Viridis"));
        s.setClassCount(5);
        st->setScheme(s);
    }
    st->setHillshadeStrength(0.3); // the legacy relief strength (hillshadeZExag() = 3)
    st->isolineStyle()->setColor(QColor(0x1a, 0x1a, 0x1a, 200));
    wireSublayer(sub);
    insertMeshRow(sub);
    refreshCellRowLegendInputs(sub);
    return sub;
}

OpenSWMM::Render::MeshEdgeSublayer *SWMM2DMeshLayer::addEdgeSublayer(const QByteArray &key,
                                                                     const QString &requestedId)
{
    const QString id = meshRowId("mesh.edge.", requestedId);
    if (OpenSWMM::Render::ISublayerHost::findSublayer(*this, id))
        return nullptr;
    auto *sub = new OpenSWMM::Render::MeshEdgeSublayer(id, this);
    sub->edgeStyle()->setColorByAttributeKey(key);
    wireSublayer(sub);
    insertMeshRow(sub);
    refreshEdgeRowLegendInputs(sub);
    return sub;
}

OpenSWMM::Render::MeshNodeSublayer *SWMM2DMeshLayer::addVertexSublayer(const QByteArray &key,
                                                                       const QString &requestedId)
{
    const QString id = meshRowId("mesh.vertex.", requestedId);
    if (OpenSWMM::Render::ISublayerHost::findSublayer(*this, id))
        return nullptr;
    auto *sub = new OpenSWMM::Render::MeshNodeSublayer(id, this);
    sub->nodeStyle()->setColorByAttributeKey(key);
    wireSublayer(sub);
    insertMeshRow(sub);
    refreshVertexRowLegendInputs(sub);
    return sub;
}

bool SWMM2DMeshLayer::removeMeshSublayer(const QString &id)
{
    auto *found = OpenSWMM::Render::ISublayerHost::findSublayer(*this, id);
    if (!found || sublayerGroup(found) < 0)
        return false; // unknown, or one of the fixed rows
    m_sublayerOrder.removeOne(found);
    delete found;
    emit meshSublayersChanged();
    emit childrenChanged();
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
    // The rules edit the FIRST row of each kind (rows the style panel adds are edited there):
    // each binding resolves its row when the dock reads or writes, so a removed or re-added
    // legacy row never leaves a dangling binding (the 2D results idiom).
    using Resolve = std::function<ISublayer *()>;
    const auto bind = [this, self, &ruleHandles,
                       &seeds](int index, SymbolLayerKind kind, Resolve resolve,
                               std::function<Props()> read, Writer write) {
        auto b = std::make_shared<RuleStyleBinding>();
        b->rule = ruleHandles[index];
        b->name = ruleHandles[index]->name();
        b->kind = kind;
        b->defaults = seeds[index].build;
        b->read = std::move(read);
        b->write = std::move(write);
        b->readOpacity = [resolve] {
            auto *sub = resolve();
            return sub ? sub->opacity() : 1.0;
        };
        b->writeOpacity = [resolve](qreal o) {
            if (auto *sub = resolve())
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
    const Resolve firstCell = [self]() -> ISublayer * { return self->meshFillSublayer(); };
    const Resolve firstEdge = [self]() -> ISublayer * { return self->meshEdgeSublayer(); };
    const Resolve firstVertex = [self]() -> ISublayer * { return self->meshNodeSublayer(); };
    const auto cellStyle = [self]() -> MeshFillStyle * {
        auto *row = self->meshFillSublayer();
        return row ? row->fillStyle() : nullptr;
    };
    const auto edgeStyle = [self]() -> MeshEdgeStyle * {
        auto *row = self->meshEdgeSublayer();
        return row ? row->edgeStyle() : nullptr;
    };
    const auto nodeStyle = [self]() -> MeshNodeStyle * {
        auto *row = self->meshNodeSublayer();
        return row ? row->nodeStyle() : nullptr;
    };

    // ── Mesh fill: the fill's attribute and classification (two colors, fixed range, log
    //    scale, colors outside the range) ───────────────────────────────
    bind(
        0, SymbolLayerKind::RasterColorRamp, firstCell,
        [cellStyle, optionalColor] {
            const auto *st = cellStyle();
            if (!st)
                return Props{};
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
        [cellStyle, rgb, fromOptional](const QString &key, const QVariant &v) {
            auto *st = cellStyle();
            if (!st)
                return;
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
    bind(
        1, SymbolLayerKind::Hillshade, firstCell,
        [self, cellStyle] {
            const auto *st = cellStyle();
            if (!st)
                return Props{};
            return Props{{QStringLiteral("fillColor"), st->fillColor()},
                         {QStringLiteral("hillshadeStrength"), st->hillshadeStrength()},
                         {QStringLiteral("strength"), st->hillshadeStrength()},
                         {QStringLiteral("useElevationRamp"), st->useElevationRamp()},
                         {QStringLiteral("azimuthDeg"), self->hillshadeAzimuth()},
                         {QStringLiteral("altitudeDeg"), self->hillshadeAltitude()},
                         {QStringLiteral("zExaggeration"), self->hillshadeZExag()},
                         {QStringLiteral("shadowFloor"), self->hillshadeMinLit()}};
        },
        [self, cellStyle, rgb](const QString &key, const QVariant &v) {
            auto *st = cellStyle();
            if (!st)
                return;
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

    // ── Contour bands: the first cell row's filled contours ────────────
    bind(
        2, SymbolLayerKind::Contour, firstCell,
        [cellStyle] {
            const auto *st = cellStyle();
            return st ? contourBandProps(*st->bandStyle()) : Props{};
        },
        [cellStyle](const QString &key, const QVariant &v) {
            if (auto *st = cellStyle())
                writeContourBandProp(st->bandStyle(), key, v);
        })
        ->ignored = {
        {QStringLiteral("attribute"), tr("The bands contour the Cell Fill row's attribute.")}};

    // ── Contour lines: the first cell row's contour lines ──────────────
    bind(
        3, SymbolLayerKind::Contour, firstCell,
        [cellStyle] {
            const auto *st = cellStyle();
            return st ? isolineProps(*st->isolineStyle()) : Props{};
        },
        [cellStyle](const QString &key, const QVariant &v) {
            if (auto *st = cellStyle())
                writeIsolineProp(st->isolineStyle(), key, v);
        })
        ->ignored = {{QStringLiteral("attribute"),
                      tr("The contour lines follow the Cell Fill row's attribute.")}};

    // ── Mesh edges ──────────────────────────────────────────────────────
    bind(
        4, SymbolLayerKind::MeshEdge, firstEdge,
        [edgeStyle] {
            const auto *st = edgeStyle();
            return st ? meshEdgeProps(*st) : Props{};
        },
        [edgeStyle](const QString &key, const QVariant &v) {
            if (auto *st = edgeStyle())
                writeMeshEdgeProp(st, key, v);
        });

    // ── Mesh nodes (MeshNodeStyle draws Circle / Square / Triangle / Diamond)
    //    Tagged vertices are the coupled vertices: the Coupled Vertices row draws them.
    bind(
        5, SymbolLayerKind::MeshNode, firstVertex,
        [self, nodeStyle] {
            const auto *st = nodeStyle();
            if (!st)
                return Props{};
            Props props = meshNodeProps(*st);
            if (auto *coupled = self->m_coupledNodeSublayer) {
                props.insert(QStringLiteral("highlightTagged"), coupled->isVisible());
                props.insert(QStringLiteral("taggedColor"), coupled->coupledStyle()->color());
                props.insert(QStringLiteral("taggedSizePx"),
                             coupled->coupledStyle()->markerSizePx());
            }
            return props;
        },
        [self, nodeStyle](const QString &key, const QVariant &v) {
            auto *coupled = self->m_coupledNodeSublayer;
            if (coupled && key == QLatin1String("highlightTagged"))
                coupled->setVisible(v.toBool());
            else if (coupled && key == QLatin1String("taggedColor"))
                coupled->coupledStyle()->setColor(v.value<QColor>());
            else if (coupled && key == QLatin1String("taggedSizePx"))
                coupled->coupledStyle()->setMarkerSizePx(v.toDouble());
            else if (auto *st = nodeStyle())
                writeMeshNodeProp(st, key, v);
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
    // Every row and fixed sublayer, in paint order.
    for (auto *sub : sublayers()) {
        if (!sub || !sub->style())
            continue;
        out.push_back(std::make_unique<LayerStyleSubject>(sub->displayName(), sub->style(),
                                                          sub->id(), tr("Sublayers")));
    }

    return out;
}

namespace
{

/*! Snapshot key marking a save made since the cell / edge / vertex rows became dynamic: the
 *  saved row list is then complete (rows it lacks were removed), and the band / isoline rows
 *  of older files have already been folded into the first cell row. */
constexpr QLatin1StringView kMeshRowsMarker("meshRows");

/*! The kind of a saved mesh row by id, or -1 (a fixed row or a foreign id). */
int meshRowKindOfId(const QString &id)
{
    if (id == QLatin1String("mesh.vertices") || id.startsWith(QLatin1String("mesh.vertex.")))
        return 0;
    if (id == QLatin1String("mesh.edges") || id.startsWith(QLatin1String("mesh.edge.")))
        return 1;
    if (id == QLatin1String("mesh.fill") || id.startsWith(QLatin1String("mesh.cell.")))
        return 2;
    return -1;
}

} // namespace

void SWMM2DMeshLayer::prepareSublayersJsonLoad(const QJsonObject &j)
{
    if (!j.value(QStringLiteral("sublayers")).isArray())
        return;
    // Recreate the saved rows (by id, with the saved attribute) so the id-based restore that
    // follows finds them; a snapshot saved with the row marker lists every row, so rows it
    // lacks go. An older snapshot keeps the legacy rows it never recorded as removable.
    const QJsonArray rows = j.value(QStringLiteral("sublayers")).toArray();
    QSet<QString> wanted;
    for (const QJsonValue &entry : rows) {
        const QJsonObject row = entry.toObject();
        const QString id = row.value(QStringLiteral("id")).toString();
        const int kind = meshRowKindOfId(id);
        if (kind < 0 || wanted.contains(id))
            continue;
        wanted.insert(id);
        if (OpenSWMM::Render::ISublayerHost::findSublayer(*this, id))
            continue;
        const QByteArray key = row.value(QStringLiteral("style"))
                                   .toObject()
                                   .value(QStringLiteral("colorByAttribute"))
                                   .toString()
                                   .toUtf8();
        if (kind == 0)
            addVertexSublayer(key, id);
        else if (kind == 1)
            addEdgeSublayer(key, id);
        else
            addCellSublayer(key, id);
    }
    if (!j.contains(kMeshRowsMarker))
        return;
    const auto existing = sublayers();
    for (auto *sub : existing)
        if (sublayerGroup(sub) >= 0 && !wanted.contains(sub->id()))
            removeMeshSublayer(sub->id());
}

void SWMM2DMeshLayer::saveSublayersJsonState(QJsonObject &j) const
{
    j.insert(kMeshRowsMarker, 1);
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

    // Migration for pre-row snapshots (no marker): the filled bands and the isolines were two
    // sublayers of their own ("mesh.contourBands" / "mesh.isolines"); they are now two
    // displays of the first cell row, which keeps its one opacity. Their visibility becomes
    // the row's toggles; the row shows when any of the three showed.
    if (!sublayersJson.contains(kMeshRowsMarker)) {
        auto *fill = meshFillSublayer();
        auto *fs = fill ? fill->fillStyle() : nullptr;
        const QJsonObject bands = rows.value(QStringLiteral("mesh.contourBands"));
        const QJsonObject iso = rows.value(QStringLiteral("mesh.isolines"));
        if (fs && (!bands.isEmpty() || !iso.isEmpty())) {
            bool any = fill->isVisible(); // the fill row's saved visibility, already applied
            fs->setFill(any);
            if (!bands.isEmpty()) {
                if (bands.value(QStringLiteral("style")).isObject())
                    fs->bandStyle()->fromJson(bands.value(QStringLiteral("style")).toObject());
                const bool shown = bands.value(QStringLiteral("visible")).toBool(false);
                fs->setFilledContours(shown);
                any = any || shown;
            }
            if (!iso.isEmpty()) {
                if (iso.value(QStringLiteral("style")).isObject())
                    fs->isolineStyle()->fromJson(iso.value(QStringLiteral("style")).toObject());
                const bool shown = iso.value(QStringLiteral("visible")).toBool(false);
                fs->setIsolines(shown);
                any = any || shown;
            }
            // The embedded styles contour the row's attribute (the saved "attribute" was the
            // elevation, the only field those rows ever contoured).
            fs->bandStyle()->setAttribute(QString::fromUtf8(fs->colorByAttributeKey()));
            fs->isolineStyle()->setAttribute(QString::fromUtf8(fs->colorByAttributeKey()));
            fill->setVisible(any);
        }
    }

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
            const auto *edges = meshEdgeSublayer();
            const bool edgesVisible = edges && edges->isVisible();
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
            const auto *verts = meshNodeSublayer();
            const bool vertsVisible = verts && verts->isVisible();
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
                m_gwRows.clear();
                m_gwRowOfCell.clear();
                m_gwZones = {};
                m_roofsByCell.clear();
                ++m_attrRevision;
                emit meshEditsChanged();
            });
            m_ownerEdited = connect(model, &::SWMMModelLayer::modelEdited, this, [this] {
                refreshInfiltrationOwnership();
                refreshSurfaceOwnership();
                refreshGroundwaterMarkers();
                refreshGroundwaterZones();
                refreshRoofCells();
            });
        }
    }
    refreshInfiltrationOwnership();
    refreshSurfaceOwnership();
    refreshGroundwaterMarkers();
    refreshGroundwaterZones();
    refreshRoofCells();
}

QVector<int>
SWMM2DMeshLayer::highlightedCells(const OpenSWMM::Render::CoupledCellSublayer *row) const
{
    QSet<int> cells;
    if (row == m_coupledCellSublayer) {
        for (const auto &coupling : m_mesh.cellCouplings)
            if (!coupling.nodeId.isEmpty())
                cells.insert(coupling.tri);
    } else if (row == m_roofCellSublayer) {
        for (auto it = m_roofsByCell.cbegin(); it != m_roofsByCell.cend(); ++it)
            cells.insert(it.key());
    }
    QVector<int> valid;
    for (const int cell : std::as_const(cells))
        if (cell >= 0 && cell < m_mesh.triangles.size())
            valid.append(cell);
    return valid;
}

void SWMM2DMeshLayer::refreshRoofCells()
{
    const SWMM_Engine engine = m_infiltrationModel ? m_infiltrationModel->engine() : nullptr;
    // Most model edits move no runoff, and the hole search takes seconds on a large mesh.
    const size_t key = qHashMulti(1, openswmmvis::roof::fingerprint(engine), m_geomRevision,
                                  m_active, quintptr(engine));
    if (key == m_roofKey)
        return;
    m_roofKey = key;
    QMap<int, QStringList> byCell;
    QHash<QString, QVector<QPointF>> ends;
    QVector<int> roofs = openswmmvis::roof::cellOutlets(engine).keys();
    std::sort(roofs.begin(), roofs.end());
    if (!roofs.isEmpty() && !m_mesh.triangles.isEmpty()) {
        const auto receiving = openswmmvis::roof::receivingCells(engine, m_mesh, roofs);
        for (int k = 0; k < roofs.size(); ++k) {
            const QString name = QString::fromUtf8(swmm_subcatch_id(engine, roofs[k]));
            for (const auto &row : receiving[k].cells) {
                if (row.first < 0 || row.first >= m_mesh.triangles.size())
                    continue;
                byCell[row.first].append(name);
                const auto &cell = m_mesh.triangles[row.first];
                QPointF center;
                for (int v = 0; v < cell.vertexCount(); ++v)
                    center += m_mesh.vertices[cell.vertex(v)].xy / cell.vertexCount();
                double x = center.x(), y = center.y();
                CRSReproject::transformPointsInPlace(m_transform, &x, &y, 1);
                if (std::isfinite(x) && std::isfinite(y))
                    ends[name].append(QPointF(x, -y)); // Y-flip as the scene
            }
        }
    }
    if (m_infiltrationModel && m_active) // the runoff goes to the active mesh
        m_infiltrationModel->setRoofOutletEnds(ends);
    if (byCell == m_roofsByCell)
        return;
    m_roofsByCell = byCell;
    ++m_attrRevision; // the map overlay and the cell table follow
    emit repaintRequested();
}

void SWMM2DMeshLayer::refreshGroundwaterZones()
{
    using namespace openswmmvis::assignment;
    const int count = m_mesh.triangles.size();
    SWMM_Engine engine = m_infiltrationModel ? m_infiltrationModel->engine() : nullptr;
    AquiferSnapshot snapshot;
    QVector<int> rowOfCell;
    if (engine && count && readAquiferSnapshot(engine, &snapshot, nullptr) &&
        !snapshot.rows.isEmpty()) {
        int written = 0;
        QVector<int> owners(count), conflicts(count);
        rowOfCell.resize(count);
        // Fewer cells in the engine than here means unsaved mesh edits: no cell can be trusted.
        if (swmm_infil2d_get_ownership_bulk(engine, owners.data(), rowOfCell.data(),
                                            conflicts.data(), count, &written) != SWMM_OK ||
            written != count) {
            rowOfCell.clear();
            snapshot.rows.clear();
        }
    }
    if (snapshot.rows == m_gwRows && rowOfCell == m_gwRowOfCell)
        return;
    m_gwRows = snapshot.rows;
    m_gwRowOfCell = rowOfCell;
    m_gwZones = aquiferZones(m_gwRows, m_gwRowOfCell);
    ++m_attrRevision; // the gw.* cell attributes follow
    scheduleLegendInputRefresh();
    emit repaintRequested();
}

double SWMM2DMeshLayer::groundwaterCellValue(int cell, const QByteArray &key) const
{
    static const QHash<QByteArray, QString> properties{
        {"gw.Ks", "KS"},           {"gw.zs", "ZS"}, {"gw.thetaS", "THETA_S"},
        {"gw.thetaR", "THETA_R"}, {"gw.hg0", "HG0"}};
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const int row = m_gwRowOfCell.value(cell, -1);
    const auto property = properties.constFind(key);
    if (row < 0 || row >= m_gwRows.size() || property == properties.constEnd())
        return nan;
    const double v = openswmmvis::assignment::aquiferValue(m_gwRows[row], *property);
    return *property == QLatin1String("HG0") ? std::max(v, 0.) : v; // blank starts dry
}

QLineF SWMM2DMeshLayer::edgeSceneLine(int cell, int edge) const
{
    int a = -1, b = -1;
    if (cell >= 0 && cell < m_mesh.triangles.size())
        mesh::edgeEndpoints(m_mesh.triangles[cell], edge, a, b);
    if (a < 0 || b < 0 || a >= m_mesh.vertices.size() || b >= m_mesh.vertices.size())
        return {};
    double x[2] = {m_mesh.vertices[a].xy.x(), m_mesh.vertices[b].xy.x()};
    double y[2] = {m_mesh.vertices[a].xy.y(), m_mesh.vertices[b].xy.y()};
    CRSReproject::transformPointsInPlace(m_transform, x, y, 2);
    return std::isfinite(x[0] + y[0] + x[1] + y[1]) ? QLineF(x[0], -y[0], x[1], -y[1]) : QLineF();
}

QVector<QLineF> SWMM2DMeshLayer::groundwaterZoneOutline(int zone) const
{
    QVector<QLineF> lines;
    const auto &zoneOf = m_gwZones.zoneOfCell;
    if (zoneOf.size() != m_mesh.triangles.size())
        return lines;
    for (int c = 0; c < zoneOf.size(); ++c) {
        if (zoneOf[c] != zone)
            continue;
        const auto &cell = m_mesh.triangles[c];
        for (int e = 0, n = cell.vertexCount(); e < n; ++e) {
            const int other = findEdgeNeighbour(c, e).first;
            if (other >= 0 && zoneOf[other] == zone)
                continue;
            if (const QLineF line = edgeSceneLine(c, e); !line.isNull())
                lines.append(line);
        }
    }
    return lines;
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
