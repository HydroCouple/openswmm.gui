#include <openswmm/engine/openswmm_infrastructure.h>
/**
 * @file      swmmlayeritem.cpp
 * @brief     one SWMMModelLayer in a single paint() call.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/swmmlayeritem.h"

#include "core/preferencesmanager.h"
#include "render/selectioncasing.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
// Labeling overhaul — shared screen-space label painter + scale gating.
#include "map/mapcanvas.h"
#include "render/labelpainter.h"
#include "render/linkstroke.h"
#include "render/subcatchmentgeometry.h"
// Slice Z.14-paint — polygon clip mask.
#include "render/maskclipresolver.h"
// Slice Z.5b-paint — perpendicular polyline offset.
#include "render/linesymbollayer.h"
#include "render/markershape.h"
#include "render/polylineoffset.h"
#include "render/renderers/singlesymbolrenderer.h"
#include "render/renderperf.h"
#include "render/symbollayer.h"
#include "render/symbolstyle.h"
#include "ui/linkoffsetdisplay.h" // offset labels in the LINK_OFFSETS convention (plan O4)

#include <QDebug>
#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QGraphicsScene>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QStyleOptionGraphicsItem>

#include <ogr_spatialref.h> // OGRCoordinateTransformation

#include <algorithm>
#include <functional>
#include <array>
#include <QMap>
#include <cmath>
#include <optional>

namespace
{

/*! Scene-space Y-flip helper — matches the legacy toScene(mx, my) in
 *  swmmmodellayer.cpp (scene Y grows downward, map Y grows upward).
 * @param[in] mx Already projected canvas-map X.
 * @param[in] my Already projected canvas-map Y, upward.
 * @return (mx,-my) scene point; no CRS transformation or unit conversion.
 */
inline QPointF toScene(double mx, double my)
{
    return QPointF(mx, -my);
}

/**
 * @brief Restate a link's "inletOffset" / "outletOffset" in @p attrs as the attribute table shows
 *   them in ELEVATION mode: the stored depth plus the end node's invert (plan O4). identifyByName
 *   keeps the depths, which theming and plugins read.
 */
void showOffsetsAsElevations(SWMM_Engine engine, const QString &link, QVariantMap &attrs)
{
    const int idx = swmm_link_index(engine, link.toUtf8().constData());
    double v = 0.0;
    if (attrs.contains(QStringLiteral("inletOffset")) &&
        linkoffsetdisplay::getOffsetUp(engine, idx, &v) == SWMM_OK)
        attrs[QStringLiteral("inletOffset")] = v;
    if (attrs.contains(QStringLiteral("outletOffset")) &&
        linkoffsetdisplay::getOffsetDn(engine, idx, &v) == SWMM_OK)
        attrs[QStringLiteral("outletOffset")] = v;
}

/*! Slice Z.5b-paint — extract the line-symbol-layer offsetPx from a
 *  kind's renderer. Returns 0 for renderer classes / symbol-layer
 *  kinds that don't carry a per-line offset (Graduated/Categorized,
 *  marker / fill layers, empty styles), preserving the legacy "no
 *  shift" paint behavior.
 *
 *  Graduated / Categorized per-class offsets need a per-feature
 *  lookup that this paint loop doesn't have today — the named
 *  Z.5b-paint-graduated follow-up wires that in.
 * @param[in] r Optional borrowed renderer inspected with dynamic_cast, not mutated.
 * @return offsetPx from FIRST SingleSymbol style layer only when SimpleLine/MarkerLine;0null/other
 *   renderer/empty/other first-layer kind. No per-feature offset evaluation here; paint caller
 *   separately handles override caches.
 */
inline qreal lineOffsetForKindRenderer(const OpenSWMM::Render::IFeatureRenderer *r)
{
    using namespace OpenSWMM::Render;
    const auto *single = dynamic_cast<const SingleSymbolRenderer *>(r);
    if (!single)
        return 0.0;
    const SymbolStyle &style = single->symbol();
    if (style.layers.isEmpty())
        return 0.0;
    const SymbolLayer &layer = style.layers.first();
    if (layer.kind != SymbolLayerKind::SimpleLine && layer.kind != SymbolLayerKind::MarkerLine)
        return 0.0;
    return LineSymbolLayerSpec::fromSymbolLayer(layer).offsetPx;
}

/*! Marker radius is a pen/brush-sized dot painted in scene units at a
 *  cosmetic pixel-size. Kept small so nodes stay visually compact at
 *  typical zoom; symbology->size is the designer-set marker diameter.
 * @param[in] s Borrowed legacy symbol whose size is desired pixel diameter.
 * @return Raw size/2, no clamp/finite validation. Caller scales to scene/device units as
 *   appropriate, no painter/model mutation.
 */
inline double markerRadius(const SWMMElementSymbol &s)
{
    return s.size * 0.5;
}

/*! Shape-driven node glyph drawer. Caller has already pushed the brush
 *  and pen onto \p p. Hot shapes (the four legacy SWMM kinds) are
 *  inlined to avoid the brush/pen push that drawMarkerShape() does
 *  internally; the remaining canonical shapes route through
 *  drawMarkerShape() so we cover all 13 entries in the MarkerShape
 *  enum with one code path.
 * @param[in] p Required active painter with desired pen/brush already installed.
 * @param[in] c Marker center in current painter coordinate frame.
 * @param[in] r Raw radius in same coordinates; caller supplies nonnegative finite value.
 * @param[in] shape Canonical marker enum; four common shapes drawn inline, others shared marker
 *   helper.
 * @note Circle/square/diamond/legacy up-triangle body only; cold helper receives diameter2r. No
 *   selection/engine lookup or rotation. Caller owns painter save/restore; primitive paths do not
 *   restore any externally changed state.
 */
void drawNodeGlyph(QPainter *p, const QPointF &c, double r, OpenSWMM::Render::MarkerShape shape)
{
    using Shape = OpenSWMM::Render::MarkerShape;
    switch (shape) {
    case Shape::Circle:
        p->drawEllipse(c, r, r);
        return;
    case Shape::Square:
        p->drawRect(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r));
        return;
    case Shape::Diamond: {
        QPolygonF dia;
        dia << QPointF(c.x(), c.y() - r) << QPointF(c.x() + r, c.y()) << QPointF(c.x(), c.y() + r)
            << QPointF(c.x() - r, c.y());
        p->drawPolygon(dia);
        return;
    }
    case Shape::EquilateralTriangle: {
        // Up-pointing isoceles — same silhouette as the legacy outfall
        // glyph; kept inline so the common kind paths don't churn
        // through drawMarkerShape's save/restore.
        QPolygonF tri;
        tri << QPointF(c.x(), c.y() - r) << QPointF(c.x() - r, c.y() + r * 0.8)
            << QPointF(c.x() + r, c.y() + r * 0.8);
        p->drawPolygon(tri);
        return;
    }
    default:
        break;
    }
    // Cold path — Star / Cross / Plus / XCross / Pentagon / Hexagon /
    // Arrow / HalfCircle / right-pointing Triangle. Use the canonical
    // helper which understands all 13 shapes. drawMarkerShape pushes
    // the caller's brush + pen via painter->save/restore; that's a
    // small extra cost we only pay when the user picks one of these
    // shapes explicitly.
    OpenSWMM::Render::drawMarkerShape(p, shape, c, 2 * r, p->brush(), p->pen());
}

// Slice BI Phase 8.13.8-mini (2026-05-24) — flow-direction arrow head.
// Drawn at the midpoint of the link's visible polyline, rotated to the
// polyline tangent there, in scene-space units (the caller scales the
// pixel size into scene units via invViewScale).
/**
 * @param[in] p Required active painter, caller wraps state and chooses scene/device frame.
 * @param[in] c Arrow anchor/center in current painter coordinates.
 * @param[in] angleRad Counterclockwise mathematical angle radians in current frame.
 * @param[in] lenScene Arrow length in same frame, finite positive expected.
 * @param[in] widthScene Full width in same frame; nonpositive uses1.2×length.
 * @param[in] fill Solid triangle fill/one-unit outline color.
 * @note Rotates local+x triangle about center and draws it; overwrites painter brush/pen without
 *   save/restore, no geometry validation or model mutation. Despite parameter names caller may pass
 *   device pixels.
 */
void drawFlowArrow(QPainter *p, const QPointF &c, double angleRad, double lenScene,
                   double widthScene, const QColor &fill)
{
    // Arrowhead pointing along +x in local frame, then rotated/translated.
    // Triangle vertices (tip ahead, two tail corners). Length (along the
    // link) and width (across it) are independent; a non-positive width
    // falls back to the historic 1.2 x length so old callers/data keep
    // the equilateral look.
    const double w = (widthScene > 0.0 ? widthScene : lenScene * 1.2) * 0.5;
    const double cs = std::cos(angleRad);
    const double sn = std::sin(angleRad);

    auto xform = [&](double lx, double ly) {
        return QPointF(c.x() + lx * cs - ly * sn, c.y() + lx * sn + ly * cs);
    };
    QPolygonF tri;
    tri << xform(lenScene * 0.5, 0.0) << xform(-lenScene * 0.5, w) << xform(-lenScene * 0.5, -w);

    p->setBrush(QBrush(fill));
    p->setPen(QPen(fill, 1.0));
    p->drawPolygon(tri);
}

// Walk a polyline (interleaved xy doubles, count vertices) and return
// the midpoint plus the local tangent angle. Returns true on success;
// false when the polyline has < 2 vertices or is degenerate.
/**
 * @param[in] xy Optional borrowed interleaved double XY array with2*countentries, prepared scene
 *   frame.
 * @param[in] count Vertex count,>=2for eligible polyline.
 * @param[out] midOut Required nonnull destination on success path; untouched on early false.
 * @param[out] angleOut Required nonnull tangent angle radians in supplied coordinate frame;
 *   untouched on early false.
 * @return False null XY/count<2/nonpositive summed Euclidean length; true midpoint at half
 *   arclength and containing segment tangent. If traversal cannot find segment falls back endpoint
 *   midpoint/tangent. Nonfinite coordinates not rejected and can produce true/nonfinite fallback;
 *   no source mutation.
 */
bool polylineMidpoint(const double *xy, uint32_t count, QPointF *midOut, double *angleOut)
{
    if (count < 2 || !xy)
        return false;

    // Total length pass.
    double total = 0.0;
    for (uint32_t i = 1; i < count; ++i) {
        const double dx = xy[i * 2] - xy[(i - 1) * 2];
        const double dy = xy[i * 2 + 1] - xy[(i - 1) * 2 + 1];
        total += std::hypot(dx, dy);
    }
    if (total <= 0.0)
        return false;

    // Find the segment that straddles the half-length mark.
    const double half = total * 0.5;
    double acc = 0.0;
    for (uint32_t i = 1; i < count; ++i) {
        const double x0 = xy[(i - 1) * 2];
        const double y0 = xy[(i - 1) * 2 + 1];
        const double x1 = xy[i * 2];
        const double y1 = xy[i * 2 + 1];
        const double segLen = std::hypot(x1 - x0, y1 - y0);
        if (acc + segLen >= half) {
            const double t = (segLen > 0.0) ? (half - acc) / segLen : 0.0;
            *midOut = QPointF(x0 + t * (x1 - x0), y0 + t * (y1 - y0));
            *angleOut = std::atan2(y1 - y0, x1 - x0);
            return true;
        }
        acc += segLen;
    }
    // Fallback (shouldn't reach here when total > 0).
    *midOut = QPointF((xy[0] + xy[(count - 1) * 2]) * 0.5, (xy[1] + xy[(count - 1) * 2 + 1]) * 0.5);
    *angleOut = std::atan2(xy[(count - 1) * 2 + 1] - xy[1], xy[(count - 1) * 2] - xy[0]);
    return true;
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

SWMMLayerItem::SWMMLayerItem(SWMMModelLayer *layer, QGraphicsItem *parent)
    : QGraphicsItem(parent), m_layer(layer)
{
    // Selection / focus / hover are handled by the layer itself, not the
    // scene's BSP. This item is logically one big canvas-overlay.
    setFlag(QGraphicsItem::ItemIsSelectable, false);
    setFlag(QGraphicsItem::ItemIsMovable, false);
    // exposedRect is set when paint() is called — we rely on it for
    // viewport culling so we never iterate the full SoA on a partial
    // redraw.
    setFlag(QGraphicsItem::ItemUsesExtendedStyleOption, true);
    // NoCache: layer contents are dynamic (edits, result animation,
    // selection); DeviceCoordinateCache would re-tile on every pan.
    setCacheMode(QGraphicsItem::NoCache);
    refreshBoundingRect();
}

// ---------------------------------------------------------------------------
// Bounding-rect cache
// ---------------------------------------------------------------------------

void SWMMLayerItem::refreshBoundingRect()
{
    prepareGeometryChange();
    if (!m_layer) {
        m_boundingRect = QRectF();
        return;
    }

    const auto applyTransform = [this](double &x, double &y) {
        if (m_layer->m_transform)
            m_layer->m_transform->Transform(1, &x, &y);
    };

    QRectF r;
    bool first = true;
    auto extend = [&](const QPointF &p) {
        if (first) {
            r = QRectF(p, QSizeF(0, 0));
            first = false;
        } else {
            if (p.x() < r.left())
                r.setLeft(p.x());
            if (p.x() > r.right())
                r.setRight(p.x());
            if (p.y() < r.top())
                r.setTop(p.y());
            if (p.y() > r.bottom())
                r.setBottom(p.y());
        }
    };

    // rebuildSceneCoords() has already projected every one of these points
    // into scene space and cached them; re-running OGR over the whole model
    // here doubled the projection cost of every open. Read the caches instead
    // — but only when they are demonstrably in step with the SoA arrays, since
    // this also runs from the item ctor. Otherwise fall back to computing.
    const auto &nodePts = m_layer->m_nodeScenePts;
    const auto &gagePts = m_layer->m_gageScenePts;
    const auto &linkBoxes = m_layer->m_linkSceneBBoxes;
    const auto &catchBoxes = m_layer->m_catchSceneBBoxes;
    const bool cachesFresh = nodePts.size() == m_layer->m_nodes.size() &&
                             gagePts.size() == m_layer->m_gages.size() &&
                             linkBoxes.size() == m_layer->m_links.size() &&
                             catchBoxes.size() == m_layer->m_catchments.size();

    if (cachesFresh) {
        for (const QPointF &p : nodePts)
            extend(p);
        for (const QPointF &p : gagePts)
            extend(p);
        // Link boxes span the FULL polyline (endpoints included), a superset of
        // the interior-vertex-only loop below; the endpoints are nodes, already
        // covered, so the union is unchanged.
        for (const QRectF &b : linkBoxes) {
            if (b.isNull())
                continue;
            extend(b.topLeft());
            extend(b.bottomRight());
        }
        for (const QRectF &b : catchBoxes) {
            if (b.isNull())
                continue;
            extend(b.topLeft());
            extend(b.bottomRight());
        }
    } else {
        for (const auto &n : m_layer->m_nodes) {
            double x = n.x, y = n.y;
            applyTransform(x, y);
            extend(toScene(x, y));
        }
        for (const auto &g : m_layer->m_gages) {
            double x = g.x, y = g.y;
            applyTransform(x, y);
            extend(toScene(x, y));
        }
        for (const auto &l : m_layer->m_links) {
            for (QPointF v : l.vertices) {
                double x = v.x(), y = v.y();
                applyTransform(x, y);
                extend(toScene(x, y));
            }
        }
        for (const auto &c : m_layer->m_catchments) {
            for (QPointF v : c.vertices) {
                double x = v.x(), y = v.y();
                applyTransform(x, y);
                extend(toScene(x, y));
            }
        }
    }

    if (first) {
        m_boundingRect = QRectF();
        return;
    }
    // Pad by a conservative marker size so boundingRect() encloses the
    // dot halos even when a node sits exactly on the extent corner.
    const double pad = 16.0;
    m_boundingRect = r.adjusted(-pad, -pad, pad, pad);
}

// ---------------------------------------------------------------------------
// Paint
// ---------------------------------------------------------------------------

void SWMMLayerItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
                          QWidget *widget)
{
    if (!m_layer || !m_layer->isVisible())
        return;

    QElapsedTimer t_total;
    t_total.start();
    painter->setOpacity(m_layer->opacity());

    const QRectF exposed = option->exposedRect;

    // Slice Z.14-paint — install the layer's polygon clip mask. Disabled
    // / unresolvable masks return ok=false so paint continues unclipped.
    // The clip is wrapped in painter->save()/restore() so it tears down
    // even on exceptional exits from the paint loop below.
    painter->save();
    {
        const auto clip = OpenSWMM::Render::resolveMaskClip(m_layer, m_layer->maskSpec());
        if (clip.ok && !clip.path.isEmpty()) {
            if (clip.mode == OpenSWMM::Render::MaskMode::ClipInside) {
                painter->setClipPath(clip.path, Qt::IntersectClip);
            } else {
                QPainterPath all;
                all.addRect(exposed.isNull() ? boundingRect() : exposed);
                painter->setClipPath(all.subtracted(clip.path), Qt::IntersectClip);
            }
        }
    }
    // Phase A.2: read flag arrays indexed by SoA position; no per-link
    // QString hashing on the paint hot path. Maintained by
    // SWMMModelLayer::rebuildFlagArrays() on selection / visibility
    // mutations. The `selected` count is still used for logging.
    const QStringList &selected = m_layer->m_selectedNames;
    const auto &nodeSel = m_layer->m_nodeSelectedFlag;
    const auto &linkSel = m_layer->m_linkSelectedFlag;
    const auto &catchSel = m_layer->m_catchSelectedFlag;
    const auto &gageSel = m_layer->m_gageSelectedFlag;
    const auto &nodeHid = m_layer->m_nodeHiddenFlag;
    const auto &linkHid = m_layer->m_linkHiddenFlag;
    const auto &catchHid = m_layer->m_catchHiddenFlag;
    const auto &gageHid = m_layer->m_gageHiddenFlag;
    const qint64 t_setup = t_total.elapsed();

    // View scale recovery. Node / gage glyphs are sized in PIXELS (so the
    // user sees the same dot diameter at every zoom — matches what
    // ItemIgnoresTransformations gave the old per-node items). To produce
    // a pixel-sized glyph while painting in scene coordinates we divide
    // the pixel radius by the view's horizontal scale factor m11(): after
    // the view's transform paints us, the result back-scales into the
    // original pixel diameter. Guarded against zero to keep paint safe
    // during the first paint before the view has set up its transform.
    const qreal m11 = painter->transform().m11();
    const qreal invViewScale = (m11 > 0.0) ? (1.0 / m11) : 1.0;

    // Scene-space coords are precomputed in SWMMModelLayer::rebuildSceneCoords
    // and refreshed incrementally on edits. paint() reads them directly so
    // there's no per-vertex Transform()/toScene() math on the hot path.

    // §QSG-1: per-kind ownership. A kind is drawn here only if the
    // QSG overlay is NOT claiming it via the layer's qsgRenderKinds
    // scope. The QSG path (mapcanvas paint + SWMMLayerQSGRenderer)
    // uploads empty geometry for kinds outside its scope so exactly
    // one pipeline draws each kind.
    const bool qsgNodes = m_layer->qsgOwnsKind(SWMMModelLayer::QsgNodes);
    const bool qsgLinks = m_layer->qsgOwnsKind(SWMMModelLayer::QsgLinks);
    const bool qsgCatch = m_layer->qsgOwnsKind(SWMMModelLayer::QsgCatch);
    const bool qsgGages = m_layer->qsgOwnsKind(SWMMModelLayer::QsgGages);

    // ---------------------------------------------------------------- Subcatchments
    if (!qsgCatch && m_layer->m_showSubcatchments) {
        const auto &sym = m_layer->m_subcatchSym;
        // Per-kind opacity for subcatchments.
        const qreal kindOp = m_layer->categoryOpacity(SWMMModelLayer::CatSubcatchments);
        auto fade = [kindOp](QColor c) {
            if (kindOp < 1.0 && c.isValid())
                c.setAlphaF(c.alphaF() * kindOp);
            return c;
        };
        QPen pen(fade(sym.outlineColor), sym.outlineWidth);
        pen.setCosmetic(true);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);

        painter->setPen(pen);
        painter->setBrush(QBrush(fade(sym.fillColor)));

        // Phase 8.13.6.4 — when subcatchments use a non-Single renderer,
        // fall through to per-feature setBrush so each polygon gets its
        // own bin / category color. drawPolygon is already per-feature.
        const bool catchOverrides = m_layer->kindUsesOverrides(SWMMModelLayer::CatSubcatchments);

        const auto &cps = m_layer->m_catchScenePts;
        const auto &cboxes = m_layer->m_catchSceneBBoxes;
        for (int i = 0; i < m_layer->m_catchments.size(); ++i) {
            if (size_t(i) < catchHid.size() && catchHid[i])
                continue;
            if (i >= cps.size() || cps[i].isEmpty())
                continue;
            // Viewport cull against the precomputed scene-space bbox.
            if (!exposed.isNull() && i < cboxes.size() && !exposed.intersects(cboxes[i]))
                continue;

            const auto poly = OpenSWMM::Render::SubcatchmentGeometry::path(cps[i]);
            const bool sel = size_t(i) < catchSel.size() && catchSel[i];
            if (sel) {
                painter->setBrush(
                    PreferencesManager::instance()->selectionBrush(QStringLiteral("subcatchment")));
            } else if (catchOverrides) {
                const QColor col = m_layer->featureColor(SWMMModelLayer::CatSubcatchments, i);
                painter->setBrush(QBrush(fade(col.isValid() ? col : sym.fillColor)));
            }
            painter->drawPath(poly);
            if (sel) {
                // A-18 two-tone: a contrasting casing under the selection outline.
                const QPen selPen =
                    PreferencesManager::instance()->selectionPen(QStringLiteral("subcatchment"));
                QPen casingPen(OpenSWMM::Render::selectionCasingColor(selPen.color()),
                               selPen.widthF() + 2.0 * OpenSWMM::Render::kSelectionCasingPx);
                casingPen.setCosmetic(true);
                QPen outlinePen = selPen;
                outlinePen.setCosmetic(true);
                const QPen basePen = painter->pen();
                painter->setBrush(Qt::NoBrush);
                painter->setPen(casingPen);
                painter->drawPath(poly);
                painter->setPen(outlinePen);
                painter->drawPath(poly);
                painter->setPen(basePen);
            }
            if (sel || catchOverrides)
                painter->setBrush(QBrush(fade(sym.fillColor)));
        }

        // ── Outlet connector lines: PIA → outlet node / subcatchment ──
        const auto &outletLines = m_layer->m_catchOutletLines;
        if (!outletLines.isEmpty()) {
            QPen dashPen(QColor(110, 110, 110, 200), 1.0);
            dashPen.setCosmetic(true);
            dashPen.setStyle(Qt::DashLine);
            painter->setPen(dashPen);
            painter->setBrush(Qt::NoBrush);
            for (const auto &ol : outletLines) {
                if (size_t(ol.catchIdx) < catchHid.size() && catchHid[ol.catchIdx])
                    continue;
                // Skip selected here — they get a second, bolder pass below
                // so the highlight isn't drawn under the gray base line.
                if (size_t(ol.catchIdx) < catchSel.size() && catchSel[ol.catchIdx])
                    continue;
                if (!exposed.isNull()) {
                    const QRectF lb = QRectF(ol.line.p1(), ol.line.p2()).normalized();
                    if (!exposed.intersects(lb.adjusted(-1, -1, 1, 1)))
                        continue;
                }
                painter->drawLine(ol.line);
            }

            // Highlight pass for selected subcatchments: bolder dashed
            // connector + dashed ring around the receiving outlet so the
            // user can trace where a clicked subcatchment drains to.
            // Ring radius is in pixels (cosmetic in feel) by scaling with
            // invViewScale — matches the node-marker sizing convention.
            const double ringRadius = 12.0 * invViewScale;
            QPen hiPen(QColor(255, 140, 0, 230), 2.0);
            hiPen.setCosmetic(true);
            hiPen.setStyle(Qt::DashLine);
            for (const auto &ol : outletLines) {
                if (size_t(ol.catchIdx) >= catchSel.size() || !catchSel[ol.catchIdx])
                    continue;
                if (size_t(ol.catchIdx) < catchHid.size() && catchHid[ol.catchIdx])
                    continue;
                painter->setPen(hiPen);
                painter->drawLine(ol.line);
                painter->drawEllipse(ol.line.p2(), ringRadius, ringRadius);
            }
        }
    }

    // ---------------------------------------------------------------- Storage footprints
    // Drawn with the node kinds, under the links and the node's own glyph: the glyph's color (the
    // kind's fill or the feature's thematic color, faded by the kind's opacity) and the storage
    // outline; a selected one takes the polygon selection brush, pen and casing.
    if (!qsgNodes && m_layer->m_showNodes) {
        const auto &sym = m_layer->m_storageSym;
        const qreal kindOp = m_layer->categoryOpacity(SWMMModelLayer::CatStorage);
        auto fade = [kindOp](QColor c) {
            if (kindOp < 1.0 && c.isValid())
                c.setAlphaF(c.alphaF() * kindOp);
            return c;
        };
        QPen pen(fade(sym.outlineColor), sym.outlineWidth);
        pen.setCosmetic(true);
        pen.setJoinStyle(Qt::RoundJoin);
        for (int i = 0; i < m_layer->m_nodes.size(); ++i) {
            const auto &poly = m_layer->m_nodes[i].footprintScene;
            if (poly.size() < 3 || (size_t(i) < nodeHid.size() && nodeHid[i]))
                continue;
            if (!exposed.isNull() && !exposed.intersects(QPolygonF(poly).boundingRect()))
                continue;
            const auto path = OpenSWMM::Render::SubcatchmentGeometry::path(poly);
            if (size_t(i) < nodeSel.size() && nodeSel[i]) {
                const QPen selPen =
                    PreferencesManager::instance()->selectionPen(QStringLiteral("subcatchment"));
                QPen casingPen(OpenSWMM::Render::selectionCasingColor(selPen.color()),
                               selPen.widthF() + 2.0 * OpenSWMM::Render::kSelectionCasingPx);
                casingPen.setCosmetic(true);
                QPen outlinePen = selPen;
                outlinePen.setCosmetic(true);
                painter->setPen(Qt::NoPen);
                painter->setBrush(
                    PreferencesManager::instance()->selectionBrush(QStringLiteral("subcatchment")));
                painter->drawPath(path);
                painter->setBrush(Qt::NoBrush);
                painter->setPen(casingPen);
                painter->drawPath(path);
                painter->setPen(outlinePen);
                painter->drawPath(path);
                continue;
            }
            const QColor ov = m_layer->featureColor(SWMMModelLayer::CatStorage, i);
            painter->setPen(pen);
            painter->setBrush(QBrush(fade(ov.isValid() ? ov : sym.fillColor)));
            painter->drawPath(path);
        }
    }

    // ---------------------------------------------------------------- Links
    if (!qsgLinks && m_layer->m_showLinks) {
        // Per-link-type pen comes from PreferencesManager so color,
        // width and dash are user-tunable from the
        // Preferences dialog's Rendering page. Outlets (case 4) now
        // pull their own pen instead of falling back to the conduit
        // symbol.
        // Pen resolution mirrors the QSG renderer: start from the kind's
        // preference pen, then let the per-kind SWMMElementSymbol override
        // color and width. The old prefs-only read meant thickness /
        // color edits in the style dialog never reached this (CPU) paint
        // path even though the QSG path honored them.
        auto linkPenForType = [this](int linkType) {
            auto *prefs = PreferencesManager::instance();
            QPen pen;
            SWMMElementSymbol sym;
            bool hasSym = true;
            switch (linkType) {
            case 1:
                pen = prefs->linkPen(QStringLiteral("pump"));
                sym = m_layer->pumpSymbol();
                break;
            case 2:
                pen = prefs->linkPen(QStringLiteral("orifice"));
                sym = m_layer->orificeSymbol();
                break;
            case 3:
                pen = prefs->linkPen(QStringLiteral("weir"));
                sym = m_layer->weirSymbol();
                break;
            case 4:
                pen = prefs->linkPen(QStringLiteral("outlet"));
                hasSym = false;
                break; // QSG parity
            default:
                pen = prefs->linkPen(QStringLiteral("conduit"));
                sym = m_layer->conduitSymbol();
                break;
            }
            if (hasSym) {
                if (sym.fillColor.isValid())
                    pen.setColor(sym.fillColor);
                if (sym.size > 0.0)
                    pen.setWidthF(sym.size);
            }
            OpenSWMM::Render::configureLinkStrokePen(pen);
            return pen;
        };

        // Bucket by link type: 0=Conduit, 1=Pump, 2=Orifice, 3=Weir, 4=Outlet.
        std::array<QPainterPath, 5> pathsByType;
        std::array<QPainterPath, 5> selPathsByType;

        // Phase 8.13.6.4 — when a link kind's renderer is Graduated /
        // Categorized, group its paths into color-keyed sub-buckets
        // so drawPath() can still batch per color (5 bins ⇒ 5 sub-
        // buckets per kind). Selected links don't use override colors
        // (the selection halo wins).
        constexpr std::array<SWMMModelLayer::Category, 5> linkTypeToCategory = {
            SWMMModelLayer::CatConduits, SWMMModelLayer::CatPumps,   SWMMModelLayer::CatOrifices,
            SWMMModelLayer::CatWeirs,    SWMMModelLayer::CatOutlets,
        };
        std::array<bool, 5> typeUsesOverrides{};
        for (int t = 0; t < 5; ++t)
            typeUsesOverrides[t] = m_layer->kindUsesOverrides(linkTypeToCategory[t]);
        // Keyed by (color, stroke width) — a Graduated theme can vary
        // BOTH per feature, and bucketing on color alone silently
        // collapsed every width onto the kind's base pen.
        std::array<QMap<quint64, QPainterPath>, 5> overridePathsByType;

        // Slice Z.5b-paint — perpendicular polyline offset per link kind.
        // Read once at setup (cheap — at most 5 SymbolLayer scans), then
        // gated per-link in the inner segment-build loop below. Offset
        // values are stored in SCENE units (offset px × invViewScale) so
        // the on-screen shift stays constant in pixels at every zoom.
        //
        // Slice Z.5b-paint-graduated — typeHasPerFeatureOffset[t] is
        // true when the kind's renderer is Graduated/Categorized AND at
        // least one feature in that kind has a non-zero offset (cached
        // in SWMMModelLayer::m_kindFeatureOffsets via
        // rebuildKindFeatureColors). When set, the segment-build loop
        // takes the per-link slow path; when unset, the legacy fast
        // path runs with the type-uniform offset from the SingleSymbol
        // renderer.
        std::array<qreal, 5> offsetByType{};
        std::array<bool, 5> typeHasPerFeatureOffset{};
        bool anyTypeOffset = false;
        for (int t = 0; t < 5; ++t) {
            const qreal px =
                lineOffsetForKindRenderer(m_layer->kindRenderer(linkTypeToCategory[t]));
            offsetByType[t] = px * invViewScale;
            typeHasPerFeatureOffset[t] = m_layer->kindHasAnyOffset(linkTypeToCategory[t]);
            if (px != 0.0 || typeHasPerFeatureOffset[t])
                anyTypeOffset = true;
        }

        // Phase A.3: consume the flat link scene-coord buffer. One
        // contiguous std::vector<float> of (x, y) pairs, with per-link
        // (offset, count) parallel arrays. Cache-friendly, and the
        // exact buffer the GL pipeline (Phase B) will hand to a VBO.
        const double *flat = m_layer->m_linkSceneFlat.data();
        const uint32_t *offsets = m_layer->m_linkVertexOffset.data();
        const uint32_t *counts = m_layer->m_linkVertexCount.data();
        const int nLinks = m_layer->m_links.size();

        // Spatial-index cull (Phase A.1, docs/RENDERING_5M_PLAN.md). At
        // zoomed-in views the grid returns a small subset of links; at
        // full extent it returns all of them. Either way we skip the
        // per-link bbox-intersect check inside the inner loop.
        QVector<int> visible;
        if (!exposed.isNull() && !m_layer->m_linkGrid.isEmpty())
            visible = m_layer->m_linkGrid.query(exposed);
        const bool useGrid =
            !visible.isEmpty() || (!exposed.isNull() && !m_layer->m_linkGrid.isEmpty());
        const int total = useGrid ? visible.size() : nLinks;

        for (int k = 0; k < total; ++k) {
            const int i = useGrid ? visible[k] : k;
            if (i < 0 || i >= nLinks)
                continue;
            if (size_t(i) < linkHid.size() && linkHid[i])
                continue;
            const uint32_t cnt = counts[i];
            if (cnt < 2)
                continue;
            const uint32_t off = offsets[i];

            const int type = (m_layer->m_links[i].linkType >= 0 && m_layer->m_links[i].linkType < 5)
                                 ? m_layer->m_links[i].linkType
                                 : 0;
            const bool sel = size_t(i) < linkSel.size() && linkSel[i];
            const double *p = flat + size_t(off) * 2;

            // Slice Z.5b-paint — when the kind has a non-zero offset,
            // build an offset polyline once per link and emit segments
            // from the shifted version. Zero offset (the typical case)
            // skips the offset call entirely and uses the legacy
            // flat-array fast path.
            //
            // Slice Z.5b-paint-graduated — when the kind uses Graduated /
            // Categorized AND has any per-feature offset, prefer the
            // per-feature value (sourced from SWMMModelLayer's
            // featureOffset cache). Falls back to the kind-uniform
            // SingleSymbol offset otherwise.
            qreal offsetScene = 0.0;
            if (anyTypeOffset) {
                if (typeHasPerFeatureOffset[size_t(type)]) {
                    const double px = m_layer->featureOffset(linkTypeToCategory[size_t(type)], i);
                    offsetScene = px * invViewScale;
                } else {
                    offsetScene = offsetByType[size_t(type)];
                }
            }
            QPolygonF offsetPoly;
            if (offsetScene != 0.0) {
                QPolygonF input;
                input.reserve(int(cnt));
                for (uint32_t j = 0; j < cnt; ++j)
                    input.append(QPointF(p[j * 2], p[j * 2 + 1]));
                offsetPoly = OpenSWMM::Render::offsetPolyline(input, offsetScene);
            }

            // Keep each link as a connected subpath. Independent QLineFs
            // have end caps at every interior vertex and cannot form joins.
            auto emitPath = [&](QPainterPath &target) {
                if (offsetScene != 0.0) {
                    if (offsetPoly.isEmpty())
                        return;
                    target.moveTo(offsetPoly.front());
                    for (int j = 1; j < offsetPoly.size(); ++j)
                        target.lineTo(offsetPoly[j]);
                } else {
                    target.moveTo(p[0], p[1]);
                    for (uint32_t j = 1; j < cnt; ++j) {
                        target.lineTo(p[j * 2], p[j * 2 + 1]);
                    }
                }
            };

            // Phase 8.13.6.4 — non-selected links in an override-active
            // kind feed the per-color sub-bucket. Selected links bypass
            // overrides so the selection halo paints in its own color.
            if (sel) {
                emitPath(selPathsByType[size_t(type)]);
            } else if (typeUsesOverrides[size_t(type)]) {
                const auto cat = linkTypeToCategory[size_t(type)];
                const QColor col = m_layer->featureColor(cat, i);
                const QRgb rgba = col.isValid() ? col.rgba() : 0u;
                // Line archetypes carry the renderer's width axis in the size
                // channel (see SWMMModelLayer::rebuildKindFeatureColors).
                // Quantize to 1/16 px so near-equal widths still share a pen.
                const double wOv = m_layer->featureSize(cat, i);
                const quint32 wq =
                    (wOv > 0.0) ? quint32(std::lround(std::min(wOv, 256.0) * 16.0)) : 0u;
                const quint64 key = (quint64(wq) << 32) | quint64(rgba);
                emitPath(overridePathsByType[size_t(type)][key]);
            } else {
                emitPath(pathsByType[size_t(type)]);
            }
        }

        painter->setBrush(Qt::NoBrush);
        // Large projected coordinates (e.g. State Plane ~2e6) feed QPainter's
        // raster engine garbage at low zoom — the conduit "flashing lines"
        // bug. Project each path to device pixels in double and stroke with
        // the transform reset, so the rasterizer only ever sees small on-screen
        // coordinates. This is the CPU-path equivalent of the content anchor
        // the QSG renderer already uses.
        const QTransform xf = painter->transform();
        auto drawDevicePath = [&](const QPainterPath &path) {
            if (!path.isEmpty())
                painter->drawPath(xf.map(path));
        };
        painter->save();
        painter->resetTransform(); // draw link strokes in device space
        for (int t = 0; t < 5; ++t) {
            // Per-kind (sub-layer) opacity for this link type.
            const qreal kindOp = m_layer->categoryOpacity(linkTypeToCategory[size_t(t)]);
            auto fade = [kindOp](QColor c) {
                if (kindOp < 1.0 && c.isValid())
                    c.setAlphaF(c.alphaF() * kindOp);
                return c;
            };
            // Legacy fast path — single pen per kind.
            if (!pathsByType[size_t(t)].isEmpty()) {
                QPen pen = linkPenForType(t);
                pen.setColor(fade(pen.color()));
                pen.setCosmetic(true);
                painter->setPen(pen);
                drawDevicePath(pathsByType[size_t(t)]);
            }
            // Phase 8.13.6.4 override path — one pen per unique color
            // within the kind. The pen's width / style / cap / join are
            // inherited from the kind's base pen so Graduated /
            // Categorized stays visually consistent with the kind.
            if (!overridePathsByType[size_t(t)].isEmpty()) {
                const QPen basePen = linkPenForType(t);
                for (auto it = overridePathsByType[size_t(t)].constBegin();
                     it != overridePathsByType[size_t(t)].constEnd(); ++it) {
                    QPen pen = basePen;
                    pen.setCosmetic(true);
                    pen.setColor(fade(QColor::fromRgba(QRgb(it.key() & 0xffffffffULL))));
                    // Upper 32 bits carry the per-feature width in 1/16 px;
                    // 0 means "no override" → keep the kind's base pen width.
                    if (const quint32 wq = quint32(it.key() >> 32); wq != 0u)
                        pen.setWidthF(double(wq) / 16.0);
                    painter->setPen(pen);
                    drawDevicePath(it.value());
                }
            }
        }

        // Selected-link highlight pass. The selection pen drives color
        // and is interpreted ADDITIVELY: its widthF() is added on top
        // of the per-link-type base pen, so the halo always projects
        // beyond the base line regardless of the link's own width. The
        // link's round caps and mitred joins are inherited so the halo
        // follows the same continuous path through interior vertices.
        const QPen selPen = PreferencesManager::instance()->selectionPen(QStringLiteral("link"));
        for (int t = 0; t < 5; ++t) {
            if (selPathsByType[size_t(t)].isEmpty())
                continue;
            QPen hi = linkPenForType(t);
            hi.setColor(selPen.color());
            hi.setWidthF(hi.widthF() + selPen.widthF());
            if (selPen.style() != Qt::SolidLine)
                hi.setStyle(selPen.style());
            hi.setCosmetic(true);
            // A-18 two-tone: a solid contrasting casing just under the halo.
            QPen casing = hi;
            casing.setColor(OpenSWMM::Render::selectionCasingColor(selPen.color()));
            casing.setWidthF(hi.widthF() + 2.0 * OpenSWMM::Render::kSelectionCasingPx);
            casing.setStyle(Qt::SolidLine);
            painter->setPen(casing);
            drawDevicePath(selPathsByType[size_t(t)]);
            painter->setPen(hi);
            drawDevicePath(selPathsByType[size_t(t)]);
        }
        painter->restore(); // back to scene transform

        // ── Flow-direction arrows (Slice BI Phase 8.13.8-mini, 2026-05-24) ──
        // For each link kind whose SWMMElementSymbol::showArrows is true,
        // walk the visible links of that type and draw an arrowhead at
        // the polyline midpoint, pointing along the polyline tangent
        // (upstream → downstream). When arrowOnlyWhenFlowPos is set we
        // short-circuit on swmm_link_get_flow > 0 (Phase 8.13.8-α —
        // sidesteps the BI.2 expression DSL prereq). Arrows draw last
        // so they overlay both the base link and the selection halo.
        struct ArrowCfg {
            const SWMMElementSymbol *sym;
            bool enabled;
        };
        // Slice FX.1 — Outlets now have their own m_outletSym (was aliased
        // to m_conduitSym with enabled=false, which made Outlets uncontrollable).
        const std::array<ArrowCfg, 5> arrowCfg = {{
            {&m_layer->m_conduitSym, m_layer->m_conduitSym.showArrows},
            {&m_layer->m_pumpSym, m_layer->m_pumpSym.showArrows},
            {&m_layer->m_orificeSym, m_layer->m_orificeSym.showArrows},
            {&m_layer->m_weirSym, m_layer->m_weirSym.showArrows},
            {&m_layer->m_outletSym, m_layer->m_outletSym.showArrows},
        }};
        const bool anyArrows = std::any_of(arrowCfg.begin(), arrowCfg.end(),
                                           [](const ArrowCfg &c) { return c.enabled; });
        if (anyArrows) {
            // Same large-coordinate remedy as the link strokes: map the arrow
            // anchor to device pixels and draw with the transform reset, so the
            // arrowheads don't garble/vanish at low zoom with large projected
            // coords. arrowSize is already in pixels, so it IS the device size.
            painter->save();
            painter->resetTransform();
            for (int k = 0; k < total; ++k) {
                const int i = useGrid ? visible[k] : k;
                if (i < 0 || i >= nLinks)
                    continue;
                if (size_t(i) < linkHid.size() && linkHid[i])
                    continue;
                const uint32_t cnt = counts[i];
                if (cnt < 2)
                    continue;

                const int type =
                    (m_layer->m_links[i].linkType >= 0 && m_layer->m_links[i].linkType < 5)
                        ? m_layer->m_links[i].linkType
                        : 0;
                const ArrowCfg &cfg = arrowCfg[size_t(type)];
                if (!cfg.enabled)
                    continue;
                if (cfg.sym->arrowOnlyWhenFlowPos && m_layer->linkFlow(i) <= 0.0)
                    continue;

                const uint32_t off = offsets[i];
                const double *p = flat + size_t(off) * 2;
                QPointF mid;
                double angle = 0.0;
                if (!polylineMidpoint(p, cnt, &mid, &angle))
                    continue;
                // QSG-parity — arrows fade with the kind's (sub-layer)
                // opacity like the base links do.
                QColor ac = cfg.sym->arrowColor;
                const qreal kop = m_layer->categoryOpacity(linkTypeToCategory[size_t(type)]);
                if (kop < 1.0 && ac.isValid())
                    ac.setAlphaF(ac.alphaF() * kop);
                // Re-derive the heading in device space (robust to the view's
                // scale / Y orientation) by mapping the tangent through xf.
                const QPointF devMid = xf.map(mid);
                const QPointF devDir = xf.map(mid + QPointF(std::cos(angle), std::sin(angle)));
                const double devAngle =
                    std::atan2(devDir.y() - devMid.y(), devDir.x() - devMid.x());
                drawFlowArrow(painter, devMid, devAngle, cfg.sym->arrowSize, cfg.sym->arrowWidth,
                              ac);
            }
            painter->restore();
        }
    }

    // ------------------------------------------------ Inlet connectors
    // Dashed host → capture-node relation lines, one per inlet-usage row
    // (§3.2 of INLET_EDITOR_AND_INLET_JUNCTION_GUI_PLAN_2026-09-05.md; legacy
    // parity with TMap.DrawInletSymbol). Painted here — after the link pass,
    // before the node pass — so they sit above links and beneath node glyphs.
    // Non-hydraulic and non-selectable: the capture node is changed from the
    // property panel, never by clicking the line.
    //
    // This is the ONLY path that draws them: the QSG renderer owns no
    // connector buffer, and because the GPU overlay blits over this painter
    // the "beneath nodes" ordering holds on the QSG path too.
    {
        const auto &connectors = m_layer->inletConnectors();
        if (!connectors.isEmpty()) {
            const auto &csym = m_layer->m_inletConnectorSym;
            QPen cpen(csym.fillColor, csym.outlineWidth > 0.0 ? csym.outlineWidth : 1.5,
                      Qt::CustomDashLine);
            cpen.setDashPattern({4.0, 3.0}); // matches profileplotoptions.cpp
            cpen.setCosmetic(true);          // constant width at every zoom
            painter->save();
            painter->setPen(cpen);
            painter->setBrush(Qt::NoBrush);
            // Inflate by a pixel so an axis-aligned connector (zero-height
            // bbox) is not culled by QRectF::intersects, which is false for
            // an empty rect.
            const double pad = invViewScale;
            for (const auto &c : connectors) {
                if (!exposed.isNull() &&
                    !exposed.intersects(
                        QRectF(c.host, c.capture).normalized().adjusted(-pad, -pad, pad, pad)))
                    continue;
                painter->drawLine(c.host, c.capture);
            }
            painter->restore();
        }
    }

    // ---------------------------------------------------------------- Nodes
    // §QSG-1: when QsgNodes is set the GPU overlay owns the node draw,
    // including the yellow selection halo (the QSG renderer's
    // `nodesSel` buffer). Painting again on CPU here would compose the
    // CPU halo BEFORE the GPU base glyphs blit on top, hiding the halo
    // entirely — so the CPU path bows out whenever the kind is owned.
    if (!qsgNodes && m_layer->m_showNodes) {
        // Bucket per node type so pen+brush only switch O(types) times
        // — all junctions draw together, then outfalls, etc. Each bucket
        // also tracks the SoA index alongside the scene point so the
        // per-feature override path (Phase 8.13.6.4) can look up the
        // bin / category color for that specific feature.
        struct Bucket {
            const SWMMElementSymbol *sym;
            int nodeType;
            SWMMModelLayer::Category cat;
            QVector<QPointF> scenePts;
            QVector<int> indices; // SoA index parallel to scenePts
            QVector<QPointF> selPts;
            QVector<int> selIndices;
        };
        // Bucket 4: virtual junctions, bucket 5: inlet junctions — both in
        // the CatJunctions category (D-G1: no persisted 5th category) with
        // distinct marker overrides.
        Bucket buckets[6] = {
            {&m_layer->m_junctionSym, 0, SWMMModelLayer::CatJunctions, {}, {}, {}, {}},
            {&m_layer->m_outfallSym, 1, SWMMModelLayer::CatOutfalls, {}, {}, {}, {}},
            {&m_layer->m_storageSym, 2, SWMMModelLayer::CatStorage, {}, {}, {}, {}},
            {&m_layer->m_dividerSym, 3, SWMMModelLayer::CatDividers, {}, {}, {}, {}},
            {&m_layer->m_virtualJunctionSym, 0, SWMMModelLayer::CatJunctions, {}, {}, {}, {}},
            {&m_layer->m_inletJunctionSym, 0, SWMMModelLayer::CatJunctions, {}, {}, {}, {}},
        };

        // Expand the cull window by the largest marker radius (in scene
        // units at the current zoom) so glyphs whose center sits outside
        // exposedRect but whose body straddles it still draw.
        const double haloScene = 16.0 * invViewScale;

        const auto &nps = m_layer->m_nodeScenePts;
        for (int i = 0; i < m_layer->m_nodes.size(); ++i) {
            const auto &n = m_layer->m_nodes[i];
            if (size_t(i) < nodeHid.size() && nodeHid[i])
                continue;
            if (i >= nps.size())
                continue;
            const QPointF &sp = nps[i];
            if (!exposed.isNull() && !exposed.contains(sp)) {
                QRectF e = exposed.adjusted(-haloScene, -haloScene, haloScene, haloScene);
                if (!e.contains(sp))
                    continue;
            }
            int t = (n.nodeType >= 0 && n.nodeType < 4) ? n.nodeType : 0;
            // An inlet junction is ALSO virtual, so it must be tested first.
            if (t == 0 && n.isInlet)
                t = 5; // inlet-junction override
            else if (t == 0 && n.isVirtual)
                t = 4; // virtual-junction override
            auto &b = buckets[t];
            const bool sel = size_t(i) < nodeSel.size() && nodeSel[i];
            if (sel) {
                b.selPts.append(sp);
                b.selIndices.append(i);
            } else {
                b.scenePts.append(sp);
                b.indices.append(i);
            }
        }

        // Device-space projection (same large-coordinate remedy as the link
        // strokes): map each glyph center to pixels and draw with the transform
        // reset, so node markers don't garble at low zoom with large projected
        // coords. Scene-unit radii are scaled back to pixels via the view scale.
        const QTransform xf = painter->transform();
        const double devScale = (xf.m11() > 0.0) ? xf.m11() : 1.0;
        auto devGlyph = [&](const QPointF &cScene, double rScene,
                            OpenSWMM::Render::MarkerShape shape) {
            drawNodeGlyph(painter, xf.map(cScene), rScene * devScale, shape);
        };
        painter->save();
        painter->resetTransform(); // draw glyphs in device space
        for (const Bucket &b : buckets) {
            if (b.scenePts.isEmpty() && b.selPts.isEmpty())
                continue;
            // Fixed pixel-size glyphs — see the invViewScale comment at
            // the top of paint(). markerRadius returns PIXELS, not scene
            // units, so we scale into scene space for each glyph below.
            const double r = markerRadius(*b.sym) * invViewScale;
            const bool overrides = m_layer->kindUsesOverrides(b.cat);

            const auto kindShape = b.sym->markerShape;
            // Per-kind (sub-layer) opacity — multiplies every glyph's alpha.
            const qreal kindOp = m_layer->categoryOpacity(b.cat);
            auto fade = [kindOp](QColor c) {
                if (kindOp < 1.0 && c.isValid())
                    c.setAlphaF(c.alphaF() * kindOp);
                return c;
            };

            // Base pass.
            if (!b.scenePts.isEmpty()) {
                QPen pen(fade(b.sym->outlineColor), b.sym->outlineWidth);
                pen.setCosmetic(true);
                painter->setPen(pen);
                if (!overrides) {
                    // Legacy bucketed fast path — single brush for the
                    // entire bucket.
                    painter->setBrush(QBrush(fade(b.sym->fillColor)));
                    for (const QPointF &c : b.scenePts)
                        devGlyph(c, r, kindShape);
                } else {
                    // Phase 8.13.6.4 per-feature override path — fill
                    // color comes from the renderer's per-feature
                    // cache. Phase 8.13.43-α extends with per-feature
                    // SIZE override (negative sentinel = no override,
                    // keep kind's default glyph radius).
                    for (int j = 0; j < b.scenePts.size(); ++j) {
                        const QColor col = m_layer->featureColor(b.cat, b.indices[j]);
                        painter->setBrush(QBrush(fade(col.isValid() ? col : b.sym->fillColor)));
                        const double szOverride = m_layer->featureSize(b.cat, b.indices[j]);
                        const double rEff =
                            (szOverride > 0.0) ? (szOverride * 0.5 * invViewScale) : r;
                        // M3 — per-feature marker shape from the renderer
                        // (Categorized / Rule-based); -1 = keep kind base shape.
                        const int fsh = m_layer->featureShape(b.cat, b.indices[j]);
                        const auto shp = (fsh >= 0)
                                             ? static_cast<OpenSWMM::Render::MarkerShape>(fsh)
                                             : kindShape;
                        devGlyph(b.scenePts[j], rEff, shp);
                    }
                }
            }

            // Selection-highlight pass. Pen + brush both come from
            // PreferencesManager. The outline keeps the symbol's own
            // color as a fallback when the user hasn't set a custom
            // pen color (selectionPen("node") otherwise wins).
            if (!b.selPts.isEmpty()) {
                auto *prefs = PreferencesManager::instance();
                QPen pen = prefs->selectionPen(QStringLiteral("node"));
                const QBrush brush = prefs->selectionBrush(QStringLiteral("node"));
                if (pen.color() == brush.color()) // A-18: two-tone unless customized
                    pen.setColor(OpenSWMM::Render::selectionCasingColor(brush.color()));
                pen.setWidthF(std::max(pen.widthF(), 1.5));
                pen.setCosmetic(true);
                painter->setPen(pen);
                painter->setBrush(brush);
                for (const QPointF &c : b.selPts)
                    devGlyph(c, r, kindShape);
            }

            // Virtual-junction mark — a dotted ring encircling the dot with
            // a small gap, in the symbol's own color (D-G1: the glyph body
            // stays the junction blue; the ring is what sets it apart).
            if (b.sym == &m_layer->m_virtualJunctionSym) {
                QPen ring(fade(b.sym->fillColor), 1.0, Qt::DotLine);
                ring.setCosmetic(true);
                painter->setPen(ring);
                painter->setBrush(Qt::NoBrush);
                const double ringDev = r * devScale + 3.0; // glyph px + gap
                for (const QPointF &c : b.scenePts)
                    painter->drawEllipse(xf.map(c), ringDev, ringDev);
                for (const QPointF &c : b.selPts)
                    painter->drawEllipse(xf.map(c), ringDev, ringDev);
            }
        }
        painter->restore(); // back to scene transform
    }

    // A leaf badge identifies LID storage without introducing a node type.
    if (m_layer->m_showNodes && m_layer->engine()) {
        const auto transform = painter->transform();
        painter->save();
        painter->resetTransform();
        painter->setPen(QPen(QColor("#176b35"), 1.0));
        painter->setBrush(QColor("#66ba69"));
        for (int i = 0; i < m_layer->m_nodes.size(); ++i) {
            if (m_layer->m_nodes[i].nodeType != 2 || i >= m_layer->m_nodeScenePts.size() ||
                (size_t(i) < nodeHid.size() && nodeHid[i]))
                continue;
            int control = -1;
            double saturation = 0.0;
            swmm_node_get_lid(m_layer->engine(), i, &control, &saturation);
            if (control < 0)
                continue;
            const auto scene = m_layer->m_nodeScenePts[i];
            if (!exposed.isNull() && !exposed
                                          .adjusted(-16 * invViewScale, -16 * invViewScale,
                                                    16 * invViewScale, 16 * invViewScale)
                                          .contains(scene))
                continue;
            const auto center = transform.map(scene) + QPointF(6, -6);
            painter->drawEllipse(QRectF(center.x() - 3, center.y() - 5, 6, 10));
            painter->drawLine(center + QPointF(0, -3), center + QPointF(0, 4));
        }
        painter->restore();
    }

    // ---------------------------------------------------------------- Rain gages
    // Same §QSG-1 skip as nodes — QSG owns gages when QsgGages is set.
    if (!qsgGages && m_layer->m_showRainGages && !m_layer->m_gages.isEmpty()) {
        const auto &sym = m_layer->m_gageSym;
        // Fixed pixel-size glyph — see invViewScale comment at top.
        const double r = markerRadius(sym) * invViewScale;
        const double haloScene = 16.0 * invViewScale;

        // Bucket the gage pass the same way nodes are bucketed, so
        // selected gages paint yellow on top of the base fill. Without
        // this second pass rain-gage selection looks like a no-op even
        // though the layer's selection set is correctly updated —
        // which is exactly the regression the user reported.
        QVector<QPointF> basePts, selPts;
        QVector<int> baseIdxs; // parallel to basePts (Phase 8.13.6.4 override lookup)
        const auto &gps = m_layer->m_gageScenePts;
        for (int i = 0; i < m_layer->m_gages.size(); ++i) {
            if (size_t(i) < gageHid.size() && gageHid[i])
                continue;
            if (i >= gps.size())
                continue;
            const QPointF &sp = gps[i];
            if (!exposed.isNull() && !exposed.contains(sp)) {
                QRectF e = exposed.adjusted(-haloScene, -haloScene, haloScene, haloScene);
                if (!e.contains(sp))
                    continue;
            }
            const bool sel = size_t(i) < gageSel.size() && gageSel[i];
            if (sel) {
                selPts.append(sp);
            } else {
                basePts.append(sp);
                baseIdxs.append(i);
            }
        }

        const bool gageOverrides = m_layer->kindUsesOverrides(SWMMModelLayer::CatRainGages);

        const auto gageShape = sym.markerShape;

        // Device-space projection (same large-coordinate remedy as links/nodes).
        const QTransform xf = painter->transform();
        const double devScale = (xf.m11() > 0.0) ? xf.m11() : 1.0;
        auto devGlyph = [&](const QPointF &cScene, double rScene,
                            OpenSWMM::Render::MarkerShape shape) {
            drawNodeGlyph(painter, xf.map(cScene), rScene * devScale, shape);
        };
        painter->save();
        painter->resetTransform(); // draw glyphs in device space

        if (!basePts.isEmpty()) {
            QPen pen(sym.outlineColor, sym.outlineWidth);
            pen.setCosmetic(true);
            painter->setPen(pen);
            if (!gageOverrides) {
                painter->setBrush(QBrush(sym.fillColor));
                for (const QPointF &sp : basePts)
                    devGlyph(sp, r, gageShape);
            } else {
                for (int j = 0; j < basePts.size(); ++j) {
                    const QColor col =
                        m_layer->featureColor(SWMMModelLayer::CatRainGages, baseIdxs[j]);
                    painter->setBrush(QBrush(col.isValid() ? col : sym.fillColor));
                    const double szOverride =
                        m_layer->featureSize(SWMMModelLayer::CatRainGages, baseIdxs[j]);
                    const double rEff = (szOverride > 0.0) ? (szOverride * 0.5 * invViewScale) : r;
                    devGlyph(basePts[j], rEff, gageShape);
                }
            }
        }
        if (!selPts.isEmpty()) {
            auto *prefs = PreferencesManager::instance();
            QPen pen = prefs->selectionPen(QStringLiteral("gage"));
            const QBrush brush = prefs->selectionBrush(QStringLiteral("gage"));
            if (pen.color() == brush.color()) // A-18: two-tone unless customized
                pen.setColor(OpenSWMM::Render::selectionCasingColor(brush.color()));
            pen.setWidthF(std::max(pen.widthF(), 1.5));
            pen.setCosmetic(true);
            painter->setPen(pen);
            painter->setBrush(brush);
            for (const QPointF &sp : selPts)
                devGlyph(sp, r, gageShape);
        }
        painter->restore(); // back to scene transform
    }

    // ---------------------------------------------------------------- Labels
    // Labeling overhaul (LAYER_STYLING_LABELING_PLAN_2026-08-16):
    //  * text resolves from LabelConfig::expression ({token} template) or
    //    fieldName, falling back to the object name;
    //  * every visible kind is labeled — nodes, links, subcatchments and
    //    rain gages — with the per-kind SWMMElementSymbol.showLabel /
    //    labelFont / labelColor acting as a per-kind enable + font/color
    //    override on top of the layer-level LabelConfig;
    //  * drawn in DEVICE space through the shared LabelPainter, so the
    //    point size is constant across zoom (screen-space contract);
    //  * honors the min/max scale window (LabelPainter::scaleVisible)
    //    against the owning MapCanvas' scale denominator;
    //  * greedy screen-rect collision pruning, highest priorityField value
    //    first (unset priority = insertion order).
    //
    // QSG contract: this block deliberately does NOT consult qsgOwnsKind —
    // labels are always CPU-painted, even for kinds whose geometry the QSG
    // overlay owns (the QSG renderer has no text pipeline; see the doc atop
    // swmmlayerqsgrenderer.cpp).
    {
        // Scale-window gate — resolve the owning canvas' scale denominator
        // by walking up from the paint widget (viewport → view → MapCanvas).
        double scaleDen = 0.0;
        // QGraphicsScene::render paints into the canvas buffer with no widget.
        if (scene()) {
            if (auto *canvas = qobject_cast<MapCanvas *>(scene()->parent()))
                scaleDen = canvas->scaleDenominator();
        }
        for (const QWidget *w = widget; w; w = w->parentWidget()) {
            if (auto *canvas = qobject_cast<const MapCanvas *>(w)) {
                scaleDen = canvas->scaleDenominator();
                break;
            }
        }

        const QTransform xf = painter->transform();
        paintLabels(*painter, *m_layer, m_labelCache, xf.m11(), scaleDen,
                    [&](const QPointF &scenePoint) -> std::optional<QPointF> {
                        if (!exposed.isNull() && !exposed.contains(scenePoint))
                            return std::nullopt;
                        return xf.map(scenePoint);
                    });
    }

    // Opt-in (openswmm.render.perf) — this used to log unconditionally on
    // every scene paint, which itself cost formatting time per frame.
    qCDebug(lcRenderPerf).noquote()
        << "[SWMMLayerItem::paint] setup_ms=" << t_setup << " total_ms=" << t_total.elapsed()
        << " links=" << m_layer->m_links.size() << " grid="
        << (m_layer->m_linkGrid.isEmpty()
                ? "n/a"
                : QString("%1x%2").arg(m_layer->m_linkGrid.cols).arg(m_layer->m_linkGrid.rows))
        << " nodes=" << m_layer->m_nodes.size() << " selected=" << selected.size()
        << " exposed=" << exposed;

    // Pair with the painter->save() at the top of paint() that installed
    // the Z.14-paint mask clip (if any). Always called, mask or no mask.
    painter->restore();
}

/*
 * The model's labels, shared by the 2D map (paint) and the 3D view's overlay (P4 sub-plan R9):
 * \p toPixel maps a scene-cache point to its device pixel, or to nothing to leave it out.
 */
bool SWMMLayerItem::paintLabels(
    QPainter &painter, const SWMMModelLayer &layer, LabelTextCache &cache, qreal pixelsPerSceneUnit,
    double scaleDen, const std::function<std::optional<QPointF>(const QPointF &)> &toPixel,
    const SWMMResultsLayer *results)
{
    const auto &nodeHid = layer.m_nodeHiddenFlag;
    const auto &linkHid = layer.m_linkHiddenFlag;
    const auto &catchHid = layer.m_catchHiddenFlag;
    const auto &gageHid = layer.m_gageHiddenFlag;
    const auto &labelCfg = layer.labelConfig();
    {
        using OpenSWMM::Render::LabelConfig;
        using OpenSWMM::Render::LabelPainter;

        const bool layerOn = labelCfg.enabled || layer.m_showLabels;
        // C5: a shown results row that labels its kind paints in that kind's place (2D paints the
        // row's labels as its own items beside the model's; one label per anchor here).
        std::array<std::optional<SWMMResultsLayer::RowLabels>, SWMMModelLayer::NumCategories>
            rowLabels;
        if (results && results->isVisible() && results->opacity() > 0.0 &&
            results->modelLayer() == &layer)
            for (int c = 0; c < SWMMModelLayer::NumCategories; ++c)
                rowLabels[size_t(c)] = results->rowLabels(static_cast<SWMMModelLayer::Category>(c));
        const bool modelShown = layer.isVisible();

        auto symForCat = [&](SWMMModelLayer::Category c) -> const SWMMElementSymbol * {
            switch (c) {
            case SWMMModelLayer::CatJunctions:
                return &layer.m_junctionSym;
            case SWMMModelLayer::CatOutfalls:
                return &layer.m_outfallSym;
            case SWMMModelLayer::CatStorage:
                return &layer.m_storageSym;
            case SWMMModelLayer::CatDividers:
                return &layer.m_dividerSym;
            case SWMMModelLayer::CatConduits:
                return &layer.m_conduitSym;
            case SWMMModelLayer::CatPumps:
                return &layer.m_pumpSym;
            case SWMMModelLayer::CatOrifices:
                return &layer.m_orificeSym;
            case SWMMModelLayer::CatWeirs:
                return &layer.m_weirSym;
            case SWMMModelLayer::CatOutlets:
                return &layer.m_outletSym;
            case SWMMModelLayer::CatSubcatchments:
                return &layer.m_subcatchSym;
            case SWMMModelLayer::CatRainGages:
                return &layer.m_gageSym;
            default:
                return nullptr;
            }
        };
        // A kind is labeled when the layer-level config is on, or the
        // kind's own showLabel toggle (Symbology → Labels group) is set.
        auto kindOn = [&](SWMMModelLayer::Category c) {
            if (rowLabels[size_t(c)])
                return true;
            if (!modelShown)
                return false;
            if (layerOn)
                return true;
            const auto *s = symForCat(c);
            return s && s->showLabel;
        };

        bool anyOn = false;
        for (int c = 0; c < SWMMModelLayer::NumCategories && !anyOn; ++c)
            anyOn = kindOn(static_cast<SWMMModelLayer::Category>(c));

        const qreal m11 = pixelsPerSceneUnit;
        const qreal m11Min = PreferencesManager::instance()->labelLodM11Min();

        // The scale window: the layer's, or a labeling row's own (C5).
        const bool layerAtScale = LabelPainter::scaleVisible(labelCfg, scaleDen);
        auto paints = [&](SWMMModelLayer::Category c) {
            if (!kindOn(c))
                return false;
            const auto &row = rowLabels[size_t(c)];
            return row ? LabelPainter::scaleVisible(row->config, scaleDen) : layerAtScale;
        };
        bool anyAtScale = false;
        for (int c = 0; c < SWMMModelLayer::NumCategories && !anyAtScale; ++c)
            anyAtScale = paints(static_cast<SWMMModelLayer::Category>(c));

        if (anyOn && m11 >= m11Min && anyAtScale) {
            // Per-kind effective config: layer LabelConfig with the kind's
            // labelFont / labelColor applied when its showLabel is set
            // (that's the per-kind override contract that makes the
            // Symbology-tab Labels group live UI).
            std::array<LabelConfig, SWMMModelLayer::NumCategories> kindCfg;
            for (int c = 0; c < SWMMModelLayer::NumCategories; ++c) {
                LabelConfig eff = labelCfg;
                const auto *s = symForCat(static_cast<SWMMModelLayer::Category>(c));
                if (const auto &row = rowLabels[size_t(c)]) {
                    eff = row->config; // C5: the row's config, whole.
                } else if (s && s->showLabel) {
                    // Every override is opt-in: only a value the user
                    // actually set displaces the layer's LabelConfig.
                    //
                    // `font` used to be assigned unconditionally while size
                    // and color were guarded. SWMMElementSymbol::labelFont
                    // is a default-constructed QFont, so merely ticking a
                    // kind's "Show labels" — without touching its font —
                    // silently reset that kind's family/weight/slant to the
                    // application default while the size and color set on
                    // the Labels tab correctly survived.
                    if (s->labelFont != QFont()) {
                        eff.font = s->labelFont;
                        if (s->labelFont.pointSizeF() > 0.0)
                            eff.fontSizePt = s->labelFont.pointSizeF();
                    }
                    if (s->labelColor.isValid())
                        eff.color = s->labelColor;
                }
                kindCfg[size_t(c)] = eff;
            }

            // Text + priority resolution. identifyByName (a full attribute
            // fetch per feature) is only consulted when the config actually
            // references attribute values — an expression using only {name}
            // does not count. Resolved values are cached per feature in
            // cache (invalidated on data edits via the layer's
            // editRevision, or when the config's text fields change), so
            // pan/zoom repaints don't re-resolve.
            const bool exprNeedsAttrs = !labelCfg.expression.isEmpty() &&
                                        labelCfg.expression.contains(QLatin1Char('{')) &&
                                        QString(labelCfg.expression)
                                            .remove(QLatin1String("{name}"))
                                            .contains(QLatin1Char('{'));
            const bool needsAttrs = exprNeedsAttrs || !labelCfg.fieldName.isEmpty() ||
                                    !labelCfg.priorityField.isEmpty();
            // Plan O4: link offsets read as elevations in ELEVATION mode, so a mode change
            // (which edits no data) also invalidates the cache below.
            const bool elevationOffsets =
                needsAttrs && layer.engine() && linkoffsetdisplay::elevationMode(layer.engine());
            // Feedback C4 — numeric values go through LabelConfig::formatValue
            // (6 significant digits by default, or the configured decimals)
            // instead of QVariant::toString()'s 17-digit dump.
            const int decimals = labelCfg.decimals;
            auto resolveExpression = [decimals](const QString &expr, const QString &name,
                                                const QVariantMap &attrs) {
                QString out;
                out.reserve(expr.size());
                int i = 0;
                while (i < expr.size()) {
                    if (expr[i] == QLatin1Char('{')) {
                        const int close = expr.indexOf(QLatin1Char('}'), i + 1);
                        if (close > i) {
                            const QString token = expr.mid(i + 1, close - i - 1);
                            out += (token == QLatin1String("name"))
                                       ? name
                                       : OpenSWMM::Render::LabelConfig::formatValue(
                                             attrs.value(token), decimals);
                            i = close + 1;
                            continue;
                        }
                    }
                    out += expr[i];
                    ++i;
                }
                return out;
            };

            // Validate the label cache against the layer's data epoch and
            // the config's text-affecting fields; (re)size lazily-filled
            // per-group vectors when stale.
            if (needsAttrs) {
                if (cache.editRev != layer.editRevision() ||
                    cache.expression != labelCfg.expression ||
                    cache.fieldName != labelCfg.fieldName ||
                    cache.priorityField != labelCfg.priorityField ||
                    cache.decimals != labelCfg.decimals ||
                    cache.elevationOffsets != elevationOffsets
                    // SoA size drift (model reload / geometry rebuild paths
                    // that don't emit modelEdited) — indices would shift.
                    || cache.text[0].size() != layer.m_nodes.size() ||
                    cache.text[1].size() != layer.m_links.size() ||
                    cache.text[2].size() != layer.m_catchments.size() ||
                    cache.text[3].size() != layer.m_gages.size()) {
                    cache.clear();
                    cache.editRev = layer.editRevision();
                    cache.expression = labelCfg.expression;
                    cache.fieldName = labelCfg.fieldName;
                    cache.priorityField = labelCfg.priorityField;
                    cache.decimals = labelCfg.decimals;
                    cache.elevationOffsets = elevationOffsets;
                    cache.text[0].resize(layer.m_nodes.size());
                    cache.text[1].resize(layer.m_links.size());
                    cache.text[2].resize(layer.m_catchments.size());
                    cache.text[3].resize(layer.m_gages.size());
                    for (auto &p : cache.priority)
                        p.clear();
                    cache.priority[0].resize(layer.m_nodes.size());
                    cache.priority[1].resize(layer.m_links.size());
                    cache.priority[2].resize(layer.m_catchments.size());
                    cache.priority[3].resize(layer.m_gages.size());
                }
            }

            struct PendingLabel {
                QPointF anchorDev; // device-space anchor
                QString text;
                double priority = 0.0;
                int cat = 0;
            };
            QVector<PendingLabel> pending;

            // \p group: 0=node 1=link 2=catch 3=gage; \p soa is the index
            // within that group's SoA (cache slot).
            auto append = [&](SWMMModelLayer::Category c, int group, int soa, const QString &name,
                              const QPointF &sceneAnchor) {
                const std::optional<QPointF> anchor = toPixel(sceneAnchor);
                if (!anchor)
                    return;
                PendingLabel pl;
                pl.cat = int(c);
                pl.anchorDev = *anchor;
                if (const auto &row = rowLabels[size_t(c)]) {
                    // C5: the row's text at the current step (a step changes it: not cached).
                    pl.text = results->rowLabelText(*row, name);
                    if (!pl.text.isEmpty())
                        pending.append(pl);
                    return;
                }
                if (needsAttrs) {
                    const bool cachable =
                        group >= 0 && group < 4 && soa >= 0 && soa < cache.text[group].size();
                    if (cachable && !cache.text[group][soa].isNull()) {
                        pl.text = cache.text[group][soa];
                        pl.priority = cache.priority[group][soa];
                    } else {
                        QVariantMap attrs = layer.identifyByName(name);
                        if (group == 1 && elevationOffsets)
                            showOffsetsAsElevations(layer.engine(), name, attrs);
                        if (!labelCfg.expression.isEmpty())
                            pl.text = resolveExpression(labelCfg.expression, name, attrs);
                        else if (!labelCfg.fieldName.isEmpty())
                            pl.text = OpenSWMM::Render::LabelConfig::formatValue(
                                attrs.value(labelCfg.fieldName), decimals);
                        if (pl.text.isEmpty())
                            pl.text = name;
                        if (!labelCfg.priorityField.isEmpty())
                            pl.priority = attrs.value(labelCfg.priorityField).toDouble();
                        if (cachable) {
                            cache.text[group][soa] = pl.text;
                            cache.priority[group][soa] = pl.priority;
                        }
                    }
                } else if (!labelCfg.expression.isEmpty()) {
                    // {name}-only expression — resolve without an attribute
                    // fetch (unknown tokens go empty by contract).
                    pl.text = resolveExpression(labelCfg.expression, name, {});
                    if (pl.text.isEmpty())
                        pl.text = name;
                } else {
                    pl.text = name;
                }
                if (!pl.text.isEmpty())
                    pending.append(pl);
            };

            // ── Nodes ──
            if (layer.m_showNodes) {
                const auto &nps = layer.m_nodeScenePts;
                for (int i = 0; i < layer.m_nodes.size(); ++i) {
                    const auto &n = layer.m_nodes[i];
                    if (size_t(i) < nodeHid.size() && nodeHid[i])
                        continue;
                    if (i >= nps.size())
                        continue;
                    const int t = (n.nodeType >= 0 && n.nodeType < 4) ? n.nodeType : 0;
                    const auto cat = static_cast<SWMMModelLayer::Category>(
                        int(SWMMModelLayer::CatJunctions) + t);
                    if (!paints(cat))
                        continue;
                    const QPointF &sp = nps[i];
                    append(cat, /*group=*/0, i, n.name, sp);
                }
            }

            // ── Links (label at the middle vertex of the polyline) ──
            if (layer.m_showLinks &&
                layer.m_linkVertexCount.size() >= size_t(layer.m_links.size()) &&
                layer.m_linkVertexOffset.size() >= size_t(layer.m_links.size())) {
                static constexpr SWMMModelLayer::Category linkCats[5] = {
                    SWMMModelLayer::CatConduits, SWMMModelLayer::CatPumps,
                    SWMMModelLayer::CatOrifices, SWMMModelLayer::CatWeirs,
                    SWMMModelLayer::CatOutlets};
                const double *flat = layer.m_linkSceneFlat.data();
                const uint32_t *offsets = layer.m_linkVertexOffset.data();
                const uint32_t *counts = layer.m_linkVertexCount.data();
                for (int i = 0; i < layer.m_links.size(); ++i) {
                    if (size_t(i) < linkHid.size() && linkHid[i])
                        continue;
                    const uint32_t cnt = counts[i];
                    if (cnt < 2)
                        continue;
                    const int t = (layer.m_links[i].linkType >= 0 && layer.m_links[i].linkType < 5)
                                      ? layer.m_links[i].linkType
                                      : 0;
                    const auto cat = linkCats[t];
                    if (!paints(cat))
                        continue;
                    const double *p = flat + size_t(offsets[i]) * 2;
                    // Midpoint of the middle segment — cheap and close
                    // enough to the visual center for labeling.
                    const uint32_t m0 = (cnt - 1) / 2, m1 = m0 + 1;
                    const QPointF mid((p[m0 * 2] + p[m1 * 2]) * 0.5,
                                      (p[m0 * 2 + 1] + p[m1 * 2 + 1]) * 0.5);
                    append(cat, /*group=*/1, i, layer.m_links[i].name, mid);
                }
            }

            // ── Subcatchments (bbox center) ──
            if (layer.m_showSubcatchments && paints(SWMMModelLayer::CatSubcatchments)) {
                const auto &cboxes = layer.m_catchSceneBBoxes;
                for (int i = 0; i < layer.m_catchments.size(); ++i) {
                    if (size_t(i) < catchHid.size() && catchHid[i])
                        continue;
                    if (i >= cboxes.size() || !cboxes[i].isValid())
                        continue;
                    const QPointF ctr = cboxes[i].center();
                    append(SWMMModelLayer::CatSubcatchments, /*group=*/2, i,
                           layer.m_catchments[i].name, ctr);
                }
            }

            // ── Rain gages ──
            if (layer.m_showRainGages && paints(SWMMModelLayer::CatRainGages)) {
                const auto &gps = layer.m_gageScenePts;
                for (int i = 0; i < layer.m_gages.size(); ++i) {
                    if (size_t(i) < gageHid.size() && gageHid[i])
                        continue;
                    if (i >= gps.size())
                        continue;
                    const QPointF &sp = gps[i];
                    append(SWMMModelLayer::CatRainGages, /*group=*/3, i, layer.m_gages[i].name, sp);
                }
            }

            // Priority ordering — highest first; stable so equal (or unset)
            // priorities keep insertion order.
            if (!labelCfg.priorityField.isEmpty())
                std::stable_sort(pending.begin(), pending.end(),
                                 [](const PendingLabel &a, const PendingLabel &b) {
                                     return a.priority > b.priority;
                                 });

            // Greedy screen-space collision pruning + draw (device space,
            // constant point size across zoom).
            painter.save();
            painter.resetTransform();
            const qreal modelOpacity = painter.opacity();
            QVector<QRectF> taken;
            taken.reserve(pending.size());
            for (const PendingLabel &pl : pending) {
                const LabelConfig &cfg = kindCfg[size_t(pl.cat)];
                const QFontMetricsF fm(cfg.effectiveFont());
                const QSizeF textSize(fm.horizontalAdvance(pl.text), fm.height());
                const QRectF rect = LabelPainter::labelRect(cfg, pl.anchorDev, textSize);
                bool collides = false;
                for (const QRectF &r : taken)
                    if (r.intersects(rect)) {
                        collides = true;
                        break;
                    }
                if (collides)
                    continue;
                taken.append(rect);
                // C5: 2D paints a row's labels at the results layer's opacity.
                painter.setOpacity(rowLabels[size_t(pl.cat)] ? results->opacity() : modelOpacity);
                LabelPainter::drawLabelAt(painter, pl.anchorDev, pl.text, cfg);
            }
            painter.restore();
        }
        return anyOn;
    }
}
