/**
 * @file      swmm2dmeshqsgrenderer.cpp
 * @brief     Qt scene graph rendering of 2D mesh geometry.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 *
 * Replaces the per-triangle QPainter path in MeshGraphicsItem::paint()
 * (O(N) setBrush+drawPolygon calls) with a single GPU draw call per pass.
 * All color and width computations happen in CPU once per dirty frame and
 * are then stable across pans.
 *
 * Mesh style rows (workplans/MESH_STYLE_ROWS_2026-12-03.md, Phase 4): the
 * layer owns any number of cell / edge / vertex rows, each one attribute
 * drawn through its own style. The renderer keeps one scene-graph node group
 * and one cache per row (keyed by the row id), reconciled with the layer's
 * rows on every sync and ordered like SWMM2DMeshLayer::sublayers().
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/swmm2dmeshqsgrenderer.h"

#include "contour/marchingtriangles.h"
#include "layers/swmm2dmeshlayer.h"
#include "mesh/meshcellgeom.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/couplednodesublayer.h"
#include "render/sublayers/coupledcellsublayer.h"
#include "render/sublayers/groundwatermarkersublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/meshbcsublayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"
// Slice Z.6a — paint reads from typed Symbol Layer specs.
#include "render/colorramp.h"
#include "render/qsg2drenderstats.h"
#include "render/qsgmarkergeometry.h"
#include "render/qsgpremultiply.h"
#include "render/rastersymbollayers.h"

#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QMatrix4x4>
#include <QPainter>
#include <QPainterPath>
#include <QQuickWindow>
#include <QSGFlatColorMaterial>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QSGTransformNode>
#include <QSGVertexColorMaterial>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace
{

/*! Stand-in for the per-cell attribute vector when the fill is colored by
 *  bed elevation. Lets Pass 1 bind a const reference unconditionally instead
 *  of branching on a pointer at every triangle. */
const QVector<float> kEmptyAttrVals;

// ---------------------------------------------------------------------------
// Elevation color ramp  [0,1] → RGB   (matches MeshGraphicsItem)
// ---------------------------------------------------------------------------
// Slice Z.6a — moved from a hardcoded function to a RasterColorRamp factory
// + a per-vertex sample helper. The factory reproduces the legacy 5-stop
// elevation palette exactly so paint output is unchanged when no Rule
// Model edits have been applied yet. The Rule Model dialog can swap the
// ramp via the RuleSymbologyTab → MeshFill Rule path; the per-vertex
// sample then picks up the new colors on the next paint.

/**
 * @brief Obtain the common historic terrain palette used when no customized classification drives
 *   fill.
 * @return Independent RasterColorRamp::terrain value; no style or registry mutation.
 */
RasterColorRamp legacyElevationRamp()
{
    // Single source of truth: the historic 5-stop palette now lives in
    // RasterColorRamp::terrain() (registered as the "Terrain" builtin) so the
    // mesh-fill editor's ramp combo and this renderer agree on the default.
    return RasterColorRamp::terrain();
}

/*! Sample a normalized position [0,1] from a RasterColorRamp and unpack
 *  the result into quint8 RGB. Mirrors the historic elevationColorRgb
 *  function — same linear-interp algorithm, same RGB output — but the
 *  stops come from the spec so user edits via the Rule Model dialog can
 *  override the look without touching this function.
 * @param[in] t Finite normalized position, clamped to [0,1] before sampling.
 * @param[in] ramp Borrowed ramp specification; helper does not mutate it.
 * @param[out] r Straight red byte from sampled QColor.
 * @param[out] g Straight green byte.
 * @param[out] b Straight blue byte.
 * @note Alpha is discarded; no premultiplication or missing-value policy here. Nonfinite input is
 *   not explicitly validated.
 */
void colorFromRamp(double t, const RasterColorRamp &ramp, quint8 &r, quint8 &g, quint8 &b)
{
    const QColor c = ramp.colorAt(qBound(0.0, t, 1.0));
    r = quint8(c.red());
    g = quint8(c.green());
    b = quint8(c.blue());
}

// premul() — premultiplied-alpha helper for QSGVertexColorMaterial — now
// shared by all three QSG map renderers via render/qsgpremultiply.h.
using OpenSWMM::Render::premul;

/*! Structural equality on RasterColorRamp.
 *  Used by the Pass 1 fill-color cache to detect when the ramp has been
 *  edited via the style dialog. RasterColorRamp has no operator== of its
 *  own; QGradientStops (QVector<QPair<qreal, QColor>>) does, and QColor
 *  does, so the per-field comparison falls through to value semantics
 *  the whole way down.
 * @param[in] a First borrowed ramp.
 * @param[in] b Second borrowed ramp.
 * @return Exact equality of min/max, clamp flags, interpolation and stops; no floating tolerance,
 *   NaN fields compare unequal. Pure comparison.
 */
bool rampEqual(const RasterColorRamp &a, const RasterColorRamp &b)
{
    return a.minValue == b.minValue && a.maxValue == b.maxValue && a.clampMin == b.clampMin &&
           a.clampMax == b.clampMax && a.interp == b.interp && a.stops == b.stops;
}

// ---------------------------------------------------------------------------
// Thick-segment helper (two triangles = quad) — consistent on all RHI backends
// ---------------------------------------------------------------------------
/**
 * @param[in,out] out Append-only Point2D triangle list; existing vertices remain.
 * @param[in] ax First endpoint X.
 * @param[in] ay First endpoint Y.
 * @param[in] bx Second endpoint X.
 * @param[in] by Second endpoint Y.
 * @param[in] hw Finite nonnegative HALF-width, in the same anchored scene units as endpoints.
 * @note Finite endpoint precondition. Length < 1e-9 emits nothing; otherwise appends six vertices for
 *   a butt-cap perpendicular quad. No clipping, joins, color, GPU upload or validation of
 *   negative/nonfinite width; allocation failure can leave a partial append.
 */
void appendThickSeg(std::vector<QSGGeometry::Point2D> &out, float ax, float ay, float bx, float by,
                    float hw)
{
    const float dx = bx - ax, dy = by - ay;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-9f)
        return;
    const float nx = -dy / len * hw, ny = dx / len * hw;
    auto v = [](float x, float y) {
        QSGGeometry::Point2D p;
        p.x = x;
        p.y = y;
        return p;
    };
    out.push_back(v(ax + nx, ay + ny));
    out.push_back(v(bx + nx, by + ny));
    out.push_back(v(ax - nx, ay - ny));
    out.push_back(v(bx + nx, by + ny));
    out.push_back(v(bx - nx, by - ny));
    out.push_back(v(ax - nx, ay - ny));
}

/**
 * @brief appendThickSeg broken into the dashes of a pen style (QPainter parity).
 * @param[in] dash QPen::dashPattern() of the style (alternating on/off lengths in pen widths);
 *   empty = solid.
 * @param[in] unit Scene length of one pen width (Qt draws a cosmetic pen thinner than 1 px with
 *   the pattern of a 1 px pen).
 */
void appendDashedThickSeg(std::vector<QSGGeometry::Point2D> &out, float ax, float ay, float bx,
                          float by, float hw, const QVector<qreal> &dash, float unit)
{
    if (dash.isEmpty() || unit <= 0.f) {
        appendThickSeg(out, ax, ay, bx, by, hw);
        return;
    }
    const float dx = bx - ax, dy = by - ay;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-9f)
        return;
    float at = 0.f;
    for (int part = 0; at < len; ++part) {
        const float next = std::min(len, at + std::max(1e-6f, float(dash[part % dash.size()]) * unit));
        if (part % 2 == 0)
            appendThickSeg(out, ax + dx * (at / len), ay + dy * (at / len), ax + dx * (next / len),
                           ay + dy * (next / len), hw);
        at = next;
    }
}

// ---------------------------------------------------------------------------
// Node-tree helpers
// ---------------------------------------------------------------------------

/**
 * @return New caller-owned node owning empty DrawTriangles ColoredPoint2D geometry and
 *   QSGVertexColorMaterial. Parent root assumes ownership when attached; caller supplies
 *   premultiplied colors. Allocate/use/destroy in render-resource context.
 */
QSGGeometryNode *makeColoredNode()
{
    auto *node = new QSGGeometryNode();
    auto *geo = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
    geo->setDrawingMode(QSGGeometry::DrawTriangles);
    node->setGeometry(geo);
    node->setFlag(QSGNode::OwnsGeometry);
    auto *mat = new QSGVertexColorMaterial();
    node->setMaterial(mat);
    node->setFlag(QSGNode::OwnsMaterial);
    return node;
}

/**
 * @param[in] color Flat QColor including alpha, copied into new material.
 * @return New caller-owned node owning empty DrawTriangles Point2D geometry and
 *   QSGFlatColorMaterial. Parent assumes ownership when attached. Render-resource operation; no
 *   model mutation.
 */
QSGGeometryNode *makeFlatNode(QColor color)
{
    auto *node = new QSGGeometryNode();
    auto *geo = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 0);
    geo->setDrawingMode(QSGGeometry::DrawTriangles);
    node->setGeometry(geo);
    node->setFlag(QSGNode::OwnsGeometry);
    auto *mat = new QSGFlatColorMaterial();
    mat->setColor(color);
    node->setMaterial(mat);
    node->setFlag(QSGNode::OwnsMaterial);
    return node;
}

// Per-geometry-node vertex cap. Qt's scene-graph batch renderer addresses
// batched vertices with 16-bit indices; on the OpenGL RHI (which the app
// forces on macOS — see main.cpp §QSG-3) a single node holding more than
// ~65k vertices gets silently truncated: only the first ~21k triangles draw,
// which on a row-ordered mesh reads as "a sliver of the top end". Metal
// tolerates giant nodes, which is why the offscreen harness never showed it.
// Overflow therefore spills into CHILD geometry nodes of the pass node, each
// under the cap. 65532 is the largest multiple of 3 below 2^16 - 1.
constexpr int kMaxVertsPerNode = 65532;

/*! Upload one chunk of \p n vertices into \p geo.
 * @tparam V Trivially copyable vertex type matching geometry layout.
 * @param[in] geo Required mutable geometry with stride/layout matching V and supplied stride.
 * @param[in] data Readable source for n * stride bytes; may be null only when n == 0.
 * @param[in] n Nonnegative vertex count, must fit geometry allocation.
 * @param[in] stride Bytes per vertex, must agree with allocated geometry and source buffer.
 * @note Reallocates only when count changes, copies when n > 0. Does not chunk, mark node dirty or
 *   report GPU completion. Render-thread caller owns all buffers; no rollback for allocation
 *   failure.
 */
template <typename V> void uploadChunk(QSGGeometry *geo, const V *data, int n, size_t stride)
{
    if (geo->vertexCount() != n)
        geo->allocate(n);
    if (n > 0)
        std::memcpy(geo->vertexData(), data, size_t(n) * stride);
}

/*! Chunked upload: the first kMaxVertsPerNode vertices land in \p node
 *  itself; the rest spill into child geometry nodes (created on demand via
 *  \p makeNode, excess children pruned). Works for both vertex layouts.
 * @tparam V Vertex type matching node and every overflow child geometry.
 * @tparam MakeNode Synchronous factory returning a new empty matching geometry/material node.
 * @param[in,out] node Required geometry root; every existing child must be a matching reusable
 *   geometry node.
 * @param[in] verts Immutable triangle stream, size must fit int and be a multiple of 3.
 * @param[in] makeNode Factory for overflow children; returned nodes become root-owned.
 * @note Uploads chunks of at most 65532 vertices, reuses existing overflow children and
 *   removes/deletes surplus children. Marks DirtyGeometry, plus DirtyMaterial on empty-to-positive
 *   transitions. No GPU completion guarantee or exception rollback; render-resource context
 *   required.
 */
template <typename V, typename MakeNode>
void uploadVertsChunked(QSGGeometryNode *node, const std::vector<V> &verts, MakeNode makeNode)
{
    const int total = int(verts.size());
    const int inRoot = std::min(total, kMaxVertsPerNode);
    // An element whose geometry was EMPTY has no batch, and DirtyGeometry on
    // an unbatched element is ignored by Qt's batch renderer — the node would
    // never paint once it fills. DirtyMaterial is what requests a batch
    // rebuild for it (same fix as SWMMLayerQSGRenderer's uploadVerts).
    auto dirtyFor = [](bool wasEmpty, int n) {
        return (wasEmpty && n > 0) ? (QSGNode::DirtyGeometry | QSGNode::DirtyMaterial)
                                   : QSGNode::DirtyState(QSGNode::DirtyGeometry);
    };
    const bool rootWasEmpty = node->geometry()->vertexCount() == 0;
    uploadChunk(node->geometry(), verts.data(), inRoot, sizeof(V));
    node->markDirty(dirtyFor(rootWasEmpty, inRoot));

    int offset = inRoot;
    QSGNode *child = node->firstChild();
    while (offset < total) {
        QSGGeometryNode *cg;
        if (child) {
            cg = static_cast<QSGGeometryNode *>(child);
            child = child->nextSibling();
        } else {
            cg = makeNode();
            node->appendChildNode(cg);
        }
        const int n = std::min(kMaxVertsPerNode, total - offset);
        const bool wasEmpty = cg->geometry()->vertexCount() == 0;
        uploadChunk(cg->geometry(), verts.data() + offset, n, sizeof(V));
        cg->markDirty(dirtyFor(wasEmpty, n));
        offset += n;
    }
    while (child) { // shrink: drop no-longer-needed overflow nodes
        QSGNode *next = child->nextSibling();
        node->removeChildNode(child);
        delete child;
        child = next;
    }
}

/**
 * @param[in,out] node Required root with ColoredPoint2D geometry and vertex-color material;
 *   matching overflow children only.
 * @param[in] verts Premultiplied triangle vertices, size fits int and is a multiple of 3.
 * @note Chunked helper creates colored children and prunes extras. Caller retains input, root owns
 *   resource tree; render-thread only.
 */
void uploadColoredVerts(QSGGeometryNode *node,
                        const std::vector<QSGGeometry::ColoredPoint2D> &verts)
{
    uploadVertsChunked(node, verts, []() { return makeColoredNode(); });
}

/**
 * @param[in,out] node Required Point2D root with actual QSGFlatColorMaterial; every child matches
 *   that family.
 * @param[in] verts Immutable triangle stream, size fits int and is a multiple of 3.
 * @note Chunked upload clones root current material color into newly created children; later
 *   setFlatColor updates reused children. Removes surplus children, marks appropriate dirtiness;
 *   render-resource context only.
 */
void uploadFlatVerts(QSGGeometryNode *node, const std::vector<QSGGeometry::Point2D> &verts)
{
    // Overflow children clone the pass node's current flat color; a later
    // color change reaches them through setFlatColor below.
    auto *mat = static_cast<QSGFlatColorMaterial *>(node->material());
    const QColor c = mat->color();
    uploadVertsChunked(node, verts, [c]() { return makeFlatNode(c); });
}

/**
 * @param[in,out] node Required root and direct children with QSGFlatColorMaterial, unchecked casts.
 * @param[in] c New flat QColor including alpha.
 * @note Updates root and each direct overflow child only if color differs, marking DirtyMaterial.
 *   Does not traverse grandchildren, upload vertices or transfer ownership; render-resource context
 *   required.
 */
void setFlatColor(QSGGeometryNode *node, QColor c)
{
    auto *mat = static_cast<QSGFlatColorMaterial *>(node->material());
    if (mat->color() != c) {
        mat->setColor(c);
        node->markDirty(QSGNode::DirtyMaterial);
    }
    // Keep overflow chunks (see uploadVertsChunked) in the same color.
    for (QSGNode *ch = node->firstChild(); ch; ch = ch->nextSibling()) {
        auto *cg = static_cast<QSGGeometryNode *>(ch);
        auto *cm = static_cast<QSGFlatColorMaterial *>(cg->material());
        if (cm->color() != c) {
            cm->setColor(c);
            cg->markDirty(QSGNode::DirtyMaterial);
        }
    }
}

// ---------------------------------------------------------------------------
// Isoline label rasterization
// ---------------------------------------------------------------------------
//
// Render `text` to a small QImage with a white halo so the label reads on
// both light (high-elev terrain) and dark (deep-water) underlays. The image
// is sized to fit the text plus a 3 px pad on every side. devicePixelRatio
// is applied so the texture stays crisp on Hi-DPI displays.

/**
 * @param[in] text Label glyph string; measured with default 9 point bold font.
 * @param[in] color Glyph fill including alpha.
 * @param[in] dpr Finite positive device-pixel ratio with representable image dimensions; not
 *   validated.
 * @return Owned transparent ARGB32 premultiplied image sized to ceil glyph bounds
 *   plus 3 logical-pixel padding per side, scaled by dpr and tagged with it. Physical dimensions
 *   truncate int conversion.
 * @note Draws a single 3 logical-pixel white 230 alpha halo then glyph fill. Uses Qt font/image
 *   facilities synchronously; no GPU texture creation or cache mutation. Empty/allocation-failed
 *   images have no separate error channel.
 */
QImage rasteriseLabel(const QString &text, const QColor &color, double dpr, qreal opacity = 1.0,
                      double fontPt = 9.0, bool halo = true)
{
    QFont f;
    f.setPointSizeF(fontPt);
    f.setBold(true);
    const QFontMetricsF fm(f);
    const QRectF br = fm.boundingRect(text);
    const int pad = 3;
    const int w = int(std::ceil(br.width())) + pad * 2;
    const int h = int(std::ceil(br.height())) + pad * 2;

    QImage img(int(w * dpr), int(h * dpr), QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(dpr);
    img.fill(Qt::transparent);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setFont(f);
    p.setOpacity(qBound(0.0, opacity, 1.0)); // the isoline sublayer's opacity, halo included

    // White halo via one 3 px QPainterPath stroke.
    QPainterPath path;
    path.addText(pad - br.left(), pad - br.top(), f, text);

    if (halo) {
        QPen haloPen(QColor(255, 255, 255, 230));
        haloPen.setWidthF(3.0);
        haloPen.setJoinStyle(Qt::RoundJoin);
        haloPen.setCapStyle(Qt::RoundCap);
        p.setPen(haloPen);
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    }

    // Fill the glyph with the user-configured color.
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPath(path);

    p.end();
    return img;
}

/*! appendThickSeg for a per-vertex-color stream: the same butt-cap quad, every vertex carrying
 *  the premultiplied color \p r,g,b,a (an edge row colored or sized by an attribute). */
void appendThickSegColored(std::vector<QSGGeometry::ColoredPoint2D> &out, float ax, float ay,
                           float bx, float by, float hw, quint8 r, quint8 g, quint8 b, quint8 a)
{
    const float dx = bx - ax, dy = by - ay;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-9f)
        return;
    const float nx = -dy / len * hw, ny = dx / len * hw;
    auto v = [&](float x, float y) {
        QSGGeometry::ColoredPoint2D p;
        p.set(x, y, r, g, b, a);
        return p;
    };
    out.push_back(v(ax + nx, ay + ny));
    out.push_back(v(bx + nx, by + ny));
    out.push_back(v(ax - nx, ay - ny));
    out.push_back(v(bx + nx, by + ny));
    out.push_back(v(bx - nx, by - ny));
    out.push_back(v(ax - nx, ay - ny));
}

/*! appendDashedThickSeg for a per-vertex-color stream (see appendThickSegColored). */
void appendDashedThickSegColored(std::vector<QSGGeometry::ColoredPoint2D> &out, float ax, float ay,
                                 float bx, float by, float hw, const QVector<qreal> &dash,
                                 float unit, quint8 r, quint8 g, quint8 b, quint8 a)
{
    if (dash.isEmpty() || unit <= 0.f) {
        appendThickSegColored(out, ax, ay, bx, by, hw, r, g, b, a);
        return;
    }
    const float dx = bx - ax, dy = by - ay;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-9f)
        return;
    float at = 0.f;
    for (int part = 0; at < len; ++part) {
        const float next =
            std::min(len, at + std::max(1e-6f, float(dash[part % dash.size()]) * unit));
        if (part % 2 == 0)
            appendThickSegColored(out, ax + dx * (at / len), ay + dy * (at / len),
                                  ax + dx * (next / len), ay + dy * (next / len), hw, r, g, b, a);
        at = next;
    }
}

/*! Delete every child of \p parent (texture-node label groups between frames). */
void clearChildren(QSGNode *parent)
{
    while (auto *c = parent->firstChild()) {
        parent->removeChildNode(c);
        delete c;
    }
}

/*! Order the children of \p parent like \p desired, moving only the nodes whose position
 *  differs (results-renderer idiom: reattaching an unchanged node invalidates Qt's retained
 *  batches). Every node in \p desired must already be a child of \p parent. */
void reorderChildren(QSGNode *parent, const std::vector<QSGNode *> &desired)
{
    QSGNode *previous = nullptr;
    for (auto *node : desired) {
        auto *expected = previous ? previous->nextSibling() : parent->firstChild();
        if (expected != node) {
            parent->removeChildNode(node);
            if (previous)
                parent->insertChildNodeAfter(node, previous);
            else
                parent->prependChildNode(node);
        }
        previous = node;
    }
}

/*! True when the scheme's class edges depend on the data (quantile / Jenks / standard
 *  deviation), so the caller must supply samples to levelEdges(). */
bool schemeNeedsSamples(const OpenSWMM::Render::ClassificationScheme &scheme)
{
    const auto m = scheme.method();
    return m == OpenSWMM::Render::BinMethod::Quantile ||
           m == OpenSWMM::Render::BinMethod::NaturalBreaks ||
           m == OpenSWMM::Render::BinMethod::StdDev;
}

/*! Colors one attribute value through an AttributeColoredStyle (an edge or vertex row keyed
 *  to an attribute): one palette color per category value, else the scheme's classified or
 *  continuous color over the observed range. A value without data takes the no-data color;
 *  a hidden category is not drawn. */
struct AttributeColorer {
    const OpenSWMM::Render::AttributeColoredStyle *style = nullptr;
    bool category = false;
    bool classified = false;
    double lo = 0.0;
    double hi = 1.0;
    QVector<double> classEdges;
    QColor noData;

    /*! @return False when the value is not drawn (a hidden category). */
    bool colorFor(float v, QColor &out) const
    {
        if (!std::isfinite(v)) {
            out = noData;
            return true;
        }
        if (category) {
            const int c = int(std::lround(v));
            if (!style->categoryVisible(c))
                return false;
            out = style->categoryColorForValue(c);
            return true;
        }
        out = classified ? style->scheme().colorForClassified(double(v), classEdges)
                         : style->scheme().colorForValue(double(v), lo, hi);
        return true;
    }
};

/*! Build an AttributeColorer over the attribute's observed range (\p hasRange false = no data:
 *  0..1) with \p samples for a data-dependent classification. */
AttributeColorer makeColorer(const OpenSWMM::Render::AttributeColoredStyle *style, bool hasRange,
                             double lo, double hi, const QVector<double> &samples)
{
    AttributeColorer c;
    c.style = style;
    c.category = style->colorsByCategory();
    c.noData = style->noDataColor();
    c.lo = hasRange ? lo : 0.0;
    c.hi = hasRange ? hi : 1.0;
    if (!(c.hi > c.lo))
        c.hi = c.lo + 1.0;
    const auto &scheme = style->scheme();
    c.classified = !c.category &&
                   scheme.mode() == OpenSWMM::Render::ClassificationScheme::ClassMode::Classified;
    if (c.classified)
        c.classEdges = scheme.levelEdges(c.lo, c.hi, samples);
    return c;
}

/*! Scales a width or marker size in logical pixels by an attribute: linear from \p minPx at the
 *  observed minimum to \p maxPx at the maximum; a value without data keeps \p basePx. */
struct AttributeScaler {
    bool on = false;
    const QVector<float> *vals = nullptr;
    double lo = 0.0;
    double hi = 1.0;
    double minPx = 1.0;
    double maxPx = 1.0;
    double basePx = 1.0;

    double px(int i) const
    {
        if (!on || !vals || i < 0 || i >= vals->size() || !std::isfinite((*vals)[i]))
            return basePx;
        const double t = (hi > lo) ? qBound(0.0, (double((*vals)[i]) - lo) / (hi - lo), 1.0) : 0.0;
        return minPx + (maxPx - minPx) * t;
    }
};
} // namespace

// ---------------------------------------------------------------------------

SWMM2DMeshQSGRenderer::SWMM2DMeshQSGRenderer(QQuickItem *parent) : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
}

SWMM2DMeshQSGRenderer::~SWMM2DMeshQSGRenderer()
{
    clearLabelTextureCache();
}

void SWMM2DMeshQSGRenderer::clearLabelTextureCache()
{
    // Queue destruction on each texture's owning thread. The host must keep
    // that thread/event processing alive until deferred deletion completes.
    for (auto &rc : m_cellRowCaches) {
        for (QSGTexture *t : std::as_const(rc.contourLabelTextures))
            if (t)
                t->deleteLater();
        rc.contourLabelTextures.clear();
        for (QSGTexture *t : std::as_const(rc.cellLabelTextures))
            if (t)
                t->deleteLater();
        rc.cellLabelTextures.clear();
    }
}

void SWMM2DMeshQSGRenderer::dropRowCache(const QString &rowId)
{
    auto it = m_cellRowCaches.find(rowId);
    if (it == m_cellRowCaches.end())
        return;
    for (QSGTexture *t : std::as_const(it->contourLabelTextures))
        if (t)
            t->deleteLater();
    for (QSGTexture *t : std::as_const(it->cellLabelTextures))
        if (t)
            t->deleteLater();
    m_cellRowCaches.erase(it);
}

void SWMM2DMeshQSGRenderer::setLayer(SWMM2DMeshLayer *layer)
{
    if (m_layer == layer)
        return;
    if (m_layer) {
        QObject::disconnect(m_layer, nullptr, this, nullptr);
        for (auto *sub : m_layer->sublayers())
            QObject::disconnect(sub, nullptr, this, nullptr);
    }
    m_layer = layer;
    if (m_layer) {
        // A style edit and selection change can arrive in one frame.
        // Keep Style explicit so resolving the selection cannot swallow it.
        for (auto *sub : m_layer->sublayers()) {
            connect(sub, &OpenSWMM::Render::ISublayer::invalidated, this, [this] {
                m_dirty.noteStyleChanged();
                noteContentChanged();
            });
        }
        connect(m_layer, &SWMM2DMeshLayer::attributeChanged, this, [this] {
            m_dirty.noteStyleChanged();
            noteContentChanged();
        });
        // Catch-all invalidation (style edits, selection setters, geometry
        // reloads all funnel here). updatePaintNode classifies it into the
        // narrowest dirty domain by diffing snapshots (geometry revision,
        // highlighted-element sets).
        connect(m_layer, &SWMM2DMeshLayer::repaintRequested, this, [this]() {
            m_dirty.noteExternalChanged();
            noteContentChanged();
        });
    }
    clearLabelTextureCache();
    m_lastGeomRev = ~quint64(0);
    m_lastAttrRev = ~quint64(0);
    m_lastBcRev = ~quint64(0);
    m_lastSelVerts.clear();
    m_lastBlownOut.clear();
    m_lastSelEdges.clear();
    m_lastSelTris.clear();
    m_builtCoverage = QRectF();
    m_builtLodKey = ~quint64(0);
    m_dirty.noteLayerChanged();
    update();
}

void SWMM2DMeshQSGRenderer::setMapExtent(const MapExtent &extent)
{
    if (extent == m_extent)
        return;
    const bool zoomChanged = !qFuzzyCompare(extent.width(), m_extent.width()) ||
                             !qFuzzyCompare(extent.height(), m_extent.height());
    m_extent = extent;
    // Content stays untouched here: updatePaintNode decides — via the LOD
    // key and the coverage rect — whether this extent change needs any
    // rebuild. Pure pans and same-LOD zooms end up matrix-only.
    m_dirty.noteExtentChanged(zoomChanged);
    update();
}

QSGNode *SWMM2DMeshQSGRenderer::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    if (!m_layer || !m_extent.isValid() || width() <= 0 || height() <= 0) {
        delete oldNode;
        m_sceneRoot = nullptr; // handles die with the tree
        return nullptr;
    }

    // ---- Node tree, z-order bottom→top (workplans/MESH_STYLE_ROWS_2026-12-03.md, Phase 4):
    //        m_nodes.cellsUnder  one group per cell row, rows in sublayers() order:
    //                            tri (Pass 1: fill) + isoband (Pass 4: filled contours)
    //        m_nodes.edgeRows    one group per edge row: thin + wide (the legacy slope look)
    //                            or colored (Pass 2: wireframe colored / sized by an attribute)
    //        m_nodes.edgeWall    (Pass 2: boundary Wall edges — MeshBcSublayer Wall color)
    //        m_nodes.edgeBc[0..kBcOverlayCount-1]
    //                            (Pass 2b: non-Wall BC edges — MeshBcSublayer)
    //        m_nodes.cellsOver   one group per cell row: contour (Pass 3: contour lines) +
    //                            contourLabels (Pass 3b)
    //        m_nodes.vertexRows  one node per vertex row (Pass 5: markers)
    //        m_nodes.coupledMark (Pass 5b: SWMM-coupled markers — CoupledNodeSublayer)
    //        m_nodes.coupledCellFill/Outline (direct node-to-cell footprints)
    //        m_nodes.roofCellFill/Outline (cells that receive roof runoff)
    //        m_nodes.gwMark      (Pass 5c: groundwater markers — GroundwaterMarkerSublayer)
    //        m_nodes.selTri/selEdge/selVert (§V selection overlay — cyan)
    //        m_nodes.cellLabels  one group per cell row (Pass 3c: cell value labels; last so
    //                            they read over markers and the selection tint)
    //
    // Named member handles replace the old positional nextSibling() re-walk
    // (which silently static_cast a plain QSGNode to QSGGeometryNode on any
    // order drift). m_sceneRoot guards staleness: a different (or null) root
    // from the scene graph rebuilds the tree and the handles together.
    using OpenSWMM::Render::MeshBcStyle;
    using OpenSWMM::Render::MeshEdgeSublayer;
    using OpenSWMM::Render::MeshFillSublayer;
    using OpenSWMM::Render::MeshNodeSublayer;

    // Wall (type 0) is carried by the edge rows, so only the six
    // non-Wall types need their own node.
    constexpr int kBcOverlayCount = MeshBcStyle::kBcTypeCount - 1;

    // §V selection-overlay colors.
    const QColor kSelTriColor(0x00, 0xc8, 0xff, 90);   // translucent cyan fill
    const QColor kSelEdgeColor(0x00, 0xc8, 0xff, 235); // bright cyan
    const QColor kSelVertColor(0x00, 0xff, 0xff, 245); // brighter cyan

    auto *root = static_cast<QSGTransformNode *>(oldNode);
    if (!root || root != m_sceneRoot) {
        // Fresh tree — every domain is stale regardless of pending notes.
        // (root != m_sceneRoot means the scene graph handed us a node we did
        // not build the handles from; rebuild rather than trust stale
        // pointers.)
        delete oldNode;
        m_dirty.noteLayerChanged();
        root = new QSGTransformNode();
        m_nodes = SceneNodes{}; // the row groups died with the old tree; the caches did not
        m_nodes.cellsUnder = new QSGNode();
        m_nodes.edgeRows = new QSGNode();
        m_nodes.edgeWall = makeFlatNode(QColor(0, 0, 0, 0));
        for (int i = 0; i < kBcOverlayCount; ++i)
            m_nodes.edgeBc[i] = makeFlatNode(QColor(0, 0, 0, 0));
        m_nodes.cellsOver = new QSGNode();
        m_nodes.vertexRows = new QSGNode();
        m_nodes.coupledMark = makeColoredNode();
        m_nodes.coupledCellFill = makeFlatNode(Qt::transparent);
        m_nodes.coupledCellOutline = makeFlatNode(Qt::transparent);
        m_nodes.roofCellFill = makeFlatNode(Qt::transparent);
        m_nodes.roofCellOutline = makeFlatNode(Qt::transparent);
        m_nodes.gwMark = makeColoredNode();
        m_nodes.selTri = makeFlatNode(kSelTriColor);
        m_nodes.selEdge = makeFlatNode(kSelEdgeColor);
        m_nodes.selVert = makeFlatNode(kSelVertColor);
        m_nodes.cellLabels = new QSGNode();
        root->appendChildNode(m_nodes.cellsUnder);
        root->appendChildNode(m_nodes.edgeRows);
        root->appendChildNode(m_nodes.edgeWall);
        for (int i = 0; i < kBcOverlayCount; ++i)
            root->appendChildNode(m_nodes.edgeBc[i]);
        root->appendChildNode(m_nodes.cellsOver);
        root->appendChildNode(m_nodes.vertexRows);
        root->appendChildNode(m_nodes.coupledMark);
        root->appendChildNode(m_nodes.coupledCellFill);
        root->appendChildNode(m_nodes.coupledCellOutline);
        root->appendChildNode(m_nodes.roofCellFill);
        root->appendChildNode(m_nodes.roofCellOutline);
        root->appendChildNode(m_nodes.gwMark);
        root->appendChildNode(m_nodes.selTri);
        root->appendChildNode(m_nodes.selEdge);
        root->appendChildNode(m_nodes.selVert);
        // Last on purpose: labels read over markers and the selection tint,
        // and the passes before keep their sibling positions.
        root->appendChildNode(m_nodes.cellLabels);
        m_sceneRoot = root;
    }

    // ---- Row groups: reconcile with the layer's rows ------------------------
    // The 2D results idiom (SWMM2DResultsQSGRenderer::syncSublayerOrder): one
    // node group per cell / edge / vertex row, created on first sight, pruned
    // with the row (its label textures released once its nodes are gone) and
    // ordered inside each container like sublayers() — the first row at the
    // bottom, as the Layers panel shows it.
    const QList<MeshFillSublayer *> cellRows = m_layer->cellRows();
    const QList<MeshEdgeSublayer *> edgeRowList = m_layer->edgeRows();
    const QList<MeshNodeSublayer *> vertexRowList = m_layer->vertexRows();
    bool rowsChanged = false;
    {
        QSet<QString> cellIds, edgeIds, vertexIds;
        std::vector<QSGNode *> underOrder, overOrder, labelOrder, edgeOrder, vertexOrder;
        for (auto *sub : m_layer->sublayers()) {
            if (auto *cell = qobject_cast<MeshFillSublayer *>(sub)) {
                cellIds.insert(cell->id());
                auto it = m_nodes.cellRows.find(cell->id());
                if (it == m_nodes.cellRows.end()) {
                    CellRowNodes rn;
                    rn.under = new QSGNode();
                    rn.tri = makeColoredNode();
                    rn.isoband = makeColoredNode(); // per-vertex color for band fill
                    rn.under->appendChildNode(rn.tri);
                    rn.under->appendChildNode(rn.isoband);
                    rn.over = new QSGNode();
                    rn.contour = makeFlatNode(QColor(0x1a, 0x1a, 0x1a, 200));
                    rn.contourLabels = new QSGNode(); // parent for QSGSimpleTextureNode labels
                    rn.over->appendChildNode(rn.contour);
                    rn.over->appendChildNode(rn.contourLabels);
                    rn.labels = new QSGNode(); // parent for the cell value labels
                    m_nodes.cellsUnder->appendChildNode(rn.under);
                    m_nodes.cellsOver->appendChildNode(rn.over);
                    m_nodes.cellLabels->appendChildNode(rn.labels);
                    it = m_nodes.cellRows.insert(cell->id(), rn);
                    rowsChanged = true;
                }
                underOrder.push_back(it->under);
                overOrder.push_back(it->over);
                labelOrder.push_back(it->labels);
            } else if (auto *edge = qobject_cast<MeshEdgeSublayer *>(sub)) {
                edgeIds.insert(edge->id());
                auto it = m_nodes.edgeRowNodes.find(edge->id());
                if (it == m_nodes.edgeRowNodes.end()) {
                    EdgeRowNodes en;
                    en.group = new QSGNode();
                    en.thin = makeFlatNode(QColor(0, 0, 0, 130));
                    en.wide = makeFlatNode(QColor(0, 0, 0, 210));
                    en.colored = makeColoredNode();
                    en.group->appendChildNode(en.thin);
                    en.group->appendChildNode(en.wide);
                    en.group->appendChildNode(en.colored);
                    m_nodes.edgeRows->appendChildNode(en.group);
                    it = m_nodes.edgeRowNodes.insert(edge->id(), en);
                    rowsChanged = true;
                }
                edgeOrder.push_back(it->group);
            } else if (auto *vertex = qobject_cast<MeshNodeSublayer *>(sub)) {
                vertexIds.insert(vertex->id());
                auto it = m_nodes.vertexRowNodes.find(vertex->id());
                if (it == m_nodes.vertexRowNodes.end()) {
                    auto *node = makeColoredNode();
                    m_nodes.vertexRows->appendChildNode(node);
                    it = m_nodes.vertexRowNodes.insert(vertex->id(), node);
                    rowsChanged = true;
                }
                vertexOrder.push_back(it.value());
            }
        }
        const auto drop = [](QSGNode *node) {
            if (!node)
                return;
            if (node->parent())
                node->parent()->removeChildNode(node);
            delete node;
        };
        for (auto it = m_nodes.cellRows.begin(); it != m_nodes.cellRows.end();) {
            if (cellIds.contains(it.key())) {
                ++it;
                continue;
            }
            drop(it->under);
            drop(it->over);
            drop(it->labels);
            it = m_nodes.cellRows.erase(it);
            rowsChanged = true;
        }
        for (auto it = m_nodes.edgeRowNodes.begin(); it != m_nodes.edgeRowNodes.end();) {
            if (edgeIds.contains(it.key())) {
                ++it;
                continue;
            }
            drop(it->group);
            it = m_nodes.edgeRowNodes.erase(it);
            rowsChanged = true;
        }
        for (auto it = m_nodes.vertexRowNodes.begin(); it != m_nodes.vertexRowNodes.end();) {
            if (vertexIds.contains(it.key())) {
                ++it;
                continue;
            }
            drop(it.value());
            it = m_nodes.vertexRowNodes.erase(it);
            rowsChanged = true;
        }
        // The caches of removed rows: no node references their textures any more.
        QStringList staleCaches;
        for (auto it = m_cellRowCaches.cbegin(); it != m_cellRowCaches.cend(); ++it)
            if (!cellIds.contains(it.key()))
                staleCaches << it.key();
        for (const QString &id : staleCaches)
            dropRowCache(id);
        reorderChildren(m_nodes.cellsUnder, underOrder);
        reorderChildren(m_nodes.cellsOver, overOrder);
        reorderChildren(m_nodes.cellLabels, labelOrder);
        reorderChildren(m_nodes.edgeRows, edgeOrder);
        reorderChildren(m_nodes.vertexRows, vertexOrder);
    }

    QSGGeometryNode *edgeWallNode = m_nodes.edgeWall;
    QSGGeometryNode **edgeBcNode = m_nodes.edgeBc;
    QSGGeometryNode *coupledMarkNode = m_nodes.coupledMark;
    QSGGeometryNode *gwMarkNode = m_nodes.gwMark;
    QSGGeometryNode *selTriNode = m_nodes.selTri;
    QSGGeometryNode *selEdgeNode = m_nodes.selEdge;
    QSGGeometryNode *selVertNode = m_nodes.selVert;

    // ---- Shared render params ----------------------------------------------
    const float sx_r = float(width()) / float(m_extent.width());
    const float invView = (sx_r > 0.0f) ? 1.0f / sx_r : 1.0f;

    // Frustum margins in scene units. Stored as double — projected-CRS
    // coords (6-7 digit magnitudes) lose ~1 m of precision when
    // squeezed into a float, causing edge cases where a mesh tile gets
    // wrongly culled at high zoom.
    const double cullMargin = double(2.0f * invView);
    const double viewX0 = m_extent.xMin() - cullMargin;
    const double viewX1 = m_extent.xMax() + cullMargin;
    const double viewY0 = -m_extent.yMax() - cullMargin;
    const double viewY1 = -m_extent.yMin() + cullMargin;
    const QRectF viewRect(QPointF(viewX0, viewY0), QPointF(viewX1, viewY1));

    auto applyTransform = [&]() {
        const float msx = float(width()) / float(m_extent.width());
        const float msy = float(height()) / float(m_extent.height());
        QMatrix4x4 mat;
        mat.scale(msx, msy);
        mat.translate(float(m_anchorX - m_extent.xMin()), float(m_anchorY + m_extent.yMax()));
        if (root->matrix() != mat)
            root->setMatrix(mat);
    };

    // Early-out if mesh bbox entirely outside view. Pending dirty notes are
    // NOT consumed; invalidating the coverage/LOD key guarantees a pan-back
    // resolves to an Lod rebuild.
    {
        const QRectF &bbx = m_layer->m_sceneBBox;
        if (!bbx.isNull() && (bbx.right() < viewX0 || bbx.left() > viewX1 ||
                              bbx.bottom() < viewY0 || bbx.top() > viewY1)) {
            const std::vector<QSGGeometry::ColoredPoint2D> empty_c;
            const std::vector<QSGGeometry::Point2D> empty_p;
            for (auto &rn : m_nodes.cellRows) {
                uploadColoredVerts(rn.tri, empty_c);
                uploadColoredVerts(rn.isoband, empty_c);
                uploadFlatVerts(rn.contour, empty_p);
                clearChildren(rn.contourLabels);
                clearChildren(rn.labels);
            }
            for (auto &en : m_nodes.edgeRowNodes) {
                uploadFlatVerts(en.thin, empty_p);
                uploadFlatVerts(en.wide, empty_p);
                uploadColoredVerts(en.colored, empty_c);
            }
            for (auto *node : std::as_const(m_nodes.vertexRowNodes))
                uploadColoredVerts(node, empty_c);
            uploadFlatVerts(edgeWallNode, empty_p);
            for (int i = 0; i < kBcOverlayCount; ++i)
                uploadFlatVerts(edgeBcNode[i], empty_p);
            uploadColoredVerts(coupledMarkNode, empty_c);
            uploadFlatVerts(m_nodes.coupledCellFill, empty_p);
            uploadFlatVerts(m_nodes.coupledCellOutline, empty_p);
            uploadFlatVerts(m_nodes.roofCellFill, empty_p);
            uploadFlatVerts(m_nodes.roofCellOutline, empty_p);
            uploadColoredVerts(gwMarkNode, empty_c);
            uploadFlatVerts(selTriNode, empty_p);
            uploadFlatVerts(selEdgeNode, empty_p);
            uploadFlatVerts(selVertNode, empty_p);
            m_builtCoverage = QRectF();
            m_builtLodKey = ~quint64(0);
            applyTransform();
            return root;
        }
    }

    // ---- QSG-2D-1M: LOD decision + dirty-domain resolution ------------------
    using OpenSWMM::Render::Qsg2DDirtyState;
    using OpenSWMM::Render::Qsg2DLodDecision;
    using OpenSWMM::Render::Qsg2DLodInputs;
    using OpenSWMM::Render::Qsg2DLodPolicy;
    using OpenSWMM::Render::Qsg2DRenderStats;

    const QRectF &bb = m_layer->m_sceneBBox;

    const auto *bcSub = m_layer->meshBcSublayer();
    const auto *coupledSub = m_layer->coupledNodeSublayer();
    // The LOD intents come from any visible row: a cell row carries its fill, filled contours
    // and contour lines as toggles of one style; edge and vertex rows are wanted when shown.
    bool anyFill = false, anyIsolines = false, anyEdgeRow = false, anyVertexRow = false;
    for (const auto *row : cellRows) {
        if (!row->isVisible())
            continue;
        anyFill = anyFill || row->fillStyle()->fill();
        anyIsolines = anyIsolines || row->fillStyle()->isolines();
    }
    for (const auto *row : edgeRowList)
        anyEdgeRow = anyEdgeRow || row->isVisible();
    for (const auto *row : vertexRowList)
        anyVertexRow = anyVertexRow || row->isVisible();

    Qsg2DLodInputs li;
    li.viewportWidthPx = width();
    li.viewportHeightPx = height();
    li.extentWidth = m_extent.width();
    li.extentHeight = m_extent.height();
    li.cellCount = m_layer->m_sceneTris.size();
    li.meshBBoxArea = bb.width() * bb.height();
    {
        const QRectF vis = viewRect.intersected(bb);
        li.visibleFraction =
            (li.meshBBoxArea > 0.0) ? (vis.width() * vis.height()) / li.meshBBoxArea : 1.0;
    }
    li.wantFill = anyFill;
    li.wantEdges = anyEdgeRow;
    // Coupled-node markers share the vertex-marker LOD gate, so either
    // sublayer being on must keep the marker pass wanted.
    li.wantVertexMarkers = anyVertexRow || (coupledSub && coupledSub->isVisible());
    li.wantContours = anyIsolines;
    li.wantContourLabels = li.wantContours;
    li.wantVelocity = false; // terrain mesh has no velocity pass
    li.haveSelection = !m_layer->highlightedVertices().isEmpty() ||
                       !m_layer->highlightedEdges().isEmpty() ||
                       !m_layer->highlightedTriangles().isEmpty();
    li.previousBucket = m_lastBucket;
    li.previousZoomStep = m_lastZoomStep;
    // Match the QPainter fallback's LOD switch (nativeTriSpan × px < 2 px ⇒
    // area < 4 px²) so both pipelines change to the overview at the same
    // zoom — with the default 8 px² the QSG stayed blocky through a zoom
    // band where the CPU path already drew native cells.
    li.farMaxCellAreaPx = 4.0;
    // Per-layer, user-configurable "show edges / vertices when zoomed to"
    // thresholds (mesh style dialog). Defaults reproduce the historic gates.
    li.edgeMinCellAreaPx = m_layer->edgeMinCellAreaPx();
    li.markerMinCellAreaPx = m_layer->vertexMinCellAreaPx();

    const Qsg2DLodDecision lod = Qsg2DLodPolicy::decide(li);
    m_lastBucket = lod.bucket;
    m_lastZoomStep = lod.zoomStep;

    // Snapshot diffs — ground truth for classifying the layer's catch-all
    // repaintRequested (geometry reload vs selection change vs style edit).
    const bool geomChanged = m_layer->geomRevision() != m_lastGeomRev;
    // Attribute and boundary edits may arrive in the same frame as selection.
    // Classify them explicitly so a selection-only update cannot consume them.
    if (m_layer->attrRevision() != m_lastAttrRev || m_layer->bcRevision() != m_lastBcRev)
        m_dirty.noteStyleChanged();
    // Blown-out lid markers live in the static marker pass.
    if (m_layer->blownOutNodes() != m_lastBlownOut) {
        m_lastBlownOut = m_layer->blownOutNodes();
        m_dirty.noteStyleChanged();
    }
    const bool selChanged = m_layer->highlightedVertices() != m_lastSelVerts ||
                            m_layer->highlightedEdges() != m_lastSelEdges ||
                            m_layer->highlightedTriangles() != m_lastSelTris;

    const bool lodKeyChanged = lod.contentKey() != m_builtLodKey;
    const bool insideCoverage = m_builtCoverage.isValid() && m_builtCoverage.contains(viewRect);

    const bool wasZoom = m_dirty.zoomChangePending();
    const bool wasPan = m_dirty.extentChangePending() && !wasZoom;

    using D = Qsg2DDirtyState;
    const quint32 bits = m_dirty.resolve(geomChanged, selChanged,
                                         /*timeChanged=*/false, lodKeyChanged, insideCoverage);

    // Per-pass rebuild verdicts: everything except the selection overlay is
    // static terrain content (no Data domain on the mesh layer). A row that
    // appeared or vanished this frame always rebuilds the static content so
    // its fresh nodes get geometry.
    const bool rebuildStatic = (bits & (D::Geometry | D::Style | D::Lod)) || rowsChanged;
    const bool rebuildSel = bits & (D::Geometry | D::Selection | D::Lod);

    const bool statsOn = Qsg2DRenderStats::loggingEnabled();
    Qsg2DRenderStats stats;
    if (statsOn) {
        stats.rendererName = QStringLiteral("mesh2d");
        quint32 r = 0;
        if (wasPan)
            r |= Qsg2DRenderStats::DirtyPan;
        if (wasZoom)
            r |= Qsg2DRenderStats::DirtyZoom;
        if (bits & D::Style)
            r |= Qsg2DRenderStats::DirtyStyle;
        if (bits & D::Selection)
            r |= Qsg2DRenderStats::DirtySelection;
        if (bits & D::Geometry)
            r |= Qsg2DRenderStats::DirtyGeometry;
        if (bits & D::Lod)
            r |= Qsg2DRenderStats::DirtyLod;
        stats.dirtyReasons = r;
    }

    // Anchor — bbox center; derived purely from geometry, so recompute only
    // on the Geometry domain (all passes rebuild then, keeping every
    // anchor-relative buffer consistent).
    if (bits & D::Geometry) {
        m_anchorX = bb.isNull() ? 0.0 : (bb.left() + bb.right()) * 0.5;
        m_anchorY = bb.isNull() ? 0.0 : (bb.top() + bb.bottom()) * 0.5;
    }
    const double ox = m_anchorX, oy = m_anchorY;

    // Coverage rect: content is culled to the viewport plus half a viewport
    // of margin per side, so pans inside it stay matrix-only. Refreshed only
    // when the LOD/geometry epoch changes so all passes stay consistent.
    QRectF cullRect = m_builtCoverage;
    if ((bits & (D::Geometry | D::Lod)) || !cullRect.isValid()) {
        const double cmx = m_extent.width() * 0.5;
        const double cmy = m_extent.height() * 0.5;
        cullRect = viewRect.adjusted(-cmx, -cmy, cmx, cmy);
    }
    const double cullX0 = cullRect.left();
    const double cullX1 = cullRect.right();
    const double cullY0 = cullRect.top();
    const double cullY1 = cullRect.bottom();

    // ---- Static content rebuild (fill / bands / edges / isolines / markers) --
    if (rebuildStatic) {

        const bool active = m_layer->isActiveMesh();
        const bool hasElev = (m_layer->m_zMax > m_layer->m_zMin);
        const double zMin = m_layer->m_zMin;
        const double zMax = m_layer->m_zMax;
        const float maxSlope = m_layer->m_maxSlope;

        const auto *bcStyle = bcSub ? bcSub->bcStyle() : nullptr;
        const auto *coupledStyle = coupledSub ? coupledSub->coupledStyle() : nullptr;

        // Slice Z.6a — the hillshade spec and the legacy terrain ramp are
        // shared by every cell row; a row's own strength only keys its cache.
        using OpenSWMM::Render::RasterColorRampSymbolLayerSpec;
        using OpenSWMM::Render::HillshadeSymbolLayerSpec;

        RasterColorRampSymbolLayerSpec rampSpec;
        rampSpec.ramp = legacyElevationRamp();

        HillshadeSymbolLayerSpec hillSpec;
        hillSpec.azimuthDeg = m_layer->hillshadeAzimuth();
        hillSpec.altitudeDeg = m_layer->hillshadeAltitude();
        hillSpec.zExaggeration = m_layer->hillshadeZExag();
        hillSpec.shadowFloor = m_layer->hillshadeMinLit();

        // ---- Pre-computed paint constants derived from the specs ---------
        const quint8 kFillAlpha = quint8(active ? 160 : 110);
        const float kVertExag = float(hillSpec.zExaggeration);
        const double azRad = qDegreesToRadians(hillSpec.azimuthDeg);
        const double altRad = qDegreesToRadians(hillSpec.altitudeDeg);
        const float kLx = float(std::sin(azRad) * std::cos(altRad));
        const float kLy = float(std::cos(azRad) * std::cos(altRad));
        const float kLz = float(std::sin(altRad));
        const float kLitMin = float(hillSpec.shadowFloor);
        const float invSlope = (maxSlope > 0.f) ? 1.0f / maxSlope : 0.0f;
        const auto withOpacity = [](QColor c, qreal op) {
            c.setAlpha(int(qBound(0.0, c.alpha() * op, 255.0)));
            return c;
        };
        const double nan = std::numeric_limits<double>::quiet_NaN();

        // Spatial-grid pre-filter — O(visible) query against the uniform
        // grid built in rebuildSceneGeometry(), against the COVERAGE rect
        // so pans inside it stay matrix-only. Grid may be empty if the mesh
        // hasn't been rebuilt yet — fall back to a full scan then.
        const auto &triGrid = m_layer->m_triGrid;
        const auto &edgeGrid = m_layer->m_edgeGrid;
        const bool useTriIdx = !triGrid.isEmpty();
        const bool useEdgeIdx = !edgeGrid.isEmpty();
        const QVector<int> visibleTris = useTriIdx ? triGrid.query(cullRect) : QVector<int>{};
        const QVector<int> visibleEdges = useEdgeIdx ? edgeGrid.query(cullRect) : QVector<int>{};
        const auto &sceneTris = m_layer->m_sceneTris;
        const SWMM2DMeshLayer::SceneTri *triBase = sceneTris.constData();
        // Band polygons and contour segments are anchor-relative — cull against
        // the anchor-shifted coverage rect.
        const QRectF cullLocal = cullRect.translated(-ox, -oy);
        // ---- Cell rows: fill (Pass 1), filled contours (Pass 4), contour lines and
        //      their labels (Pass 3, 3b), cell value labels (Pass 3c) ----------------
        // Every cell row is one attribute drawn through one MeshFillStyle whose toggles
        // pick the displays; the row's opacity covers all of them. Bands and lines
        // contour bed elevation from the triangle corners (z0 / z1 / z2) or any numeric
        // cell attribute from the layer's area-weighted corner values; a categorical
        // attribute has no contours. Every row keeps its own caches (CellRowCache).
        auto syncCellRow = [&](const MeshFillSublayer *fillSub, CellRowNodes &rn,
                               CellRowCache &rc) {
            const auto *fillStyle = fillSub->fillStyle();
            const bool rowVisible = fillSub->isVisible();
            const float rowOp = float(fillSub->opacity());
            const QString passSuffix =
                cellRows.size() > 1 ? QLatin1Char('@') + fillSub->id() : QString();
            const auto *bandStyle = fillStyle->bandStyle();
            const auto *isoStyle = fillStyle->isolineStyle();

            // ---- Pass 1: filled triangles --------------------------------------
            // Phase 3 LOD: at Far the exact per-cell fill switches to the
            // layer's coarse overview quads (m_overviewTris — the aggregate the
            // CPU painter already draws at far zoom), collapsing a 1M-triangle
            // build into a few tens of thousands. The overview has no grid
            // index and no per-tri color cache; it is small enough to color
            // directly every rebuild.
            // Progressive load: until the deferred spatial grids exist, an exact
            // fill would full-scan every triangle per rebuild — draw the pyramid
            // (coarse levels) instead; the exact fill takes over automatically
            // when sceneGeometryReady lands and repaints.
            const bool useOverview = (lod.useAggregateFill || !useTriIdx) && m_layer->hasOverview();
            const bool fillVisible = lod.drawFill && rowVisible && fillStyle->fill();
            if (fillVisible) {
                const auto &tris = useOverview ? m_layer->m_overviewTris : sceneTris;
                const bool useIdx = !useOverview && useTriIdx;
                const int triCount = useIdx ? visibleTris.size() : tris.size();
                std::vector<QSGGeometry::ColoredPoint2D> verts;
                verts.reserve(size_t(triCount) * 3);
                if (statsOn)
                    stats.visibleCells = triCount;

                const bool useRamp = fillStyle->useElevationRamp();
                const QColor flat = fillStyle->fillColor();
                // Groundwater cells take their legend's exact colors: opaque and unshaded.
                const bool plain = useRamp && fillStyle->colorByAttributeKey().startsWith("gw.");
                const quint8 alpha =
                    quint8(qBound(0, int((plain ? 255 : kFillAlpha) * rowOp + 0.5f), 255));

                // ---- Color source: bed elevation (historic) or a per-cell
                //      attribute from mesh::cellParamSpecs(). Hillshade always
                //      stays on the geometry normal — relief is a terrain cue and
                //      must remain readable whatever drives the hue.
                const bool attrMode = useRamp && !fillStyle->colorsByElevation();
                // Categorical attributes (the infiltration method) bypass the
                // ClassificationScheme entirely: binning a 7-value enumeration at
                // 0.5/1.5/… is a lie about the data. One palette color per value.
                const bool catMode = attrMode && fillStyle->colorsByCategory();
                const QByteArray attrKey =
                    attrMode ? fillStyle->colorByAttributeKey() : QByteArray();
                const QVector<float> &attrVals =
                    attrMode ? m_layer->cellAttributeValues(attrKey) : kEmptyAttrVals;
                double aMin = 0.0, aMax = 1.0;
                const bool attrHasData =
                    attrMode && m_layer->cellAttributeRange(attrKey, &aMin, &aMax);
                const QColor noDataColor = fillStyle->noDataColor();

                // Classification range: the attribute's observed span in attribute
                // mode, the elevation span otherwise. A degenerate span (one
                // distinct value, or an all-NaN attribute) is widened so the
                // normalization below stays finite.
                double cMin = zMin, cMax = zMax;
                if (attrMode) {
                    cMin = attrHasData ? aMin : 0.0;
                    cMax = attrHasData ? aMax : 1.0;
                    if (!(cMax > cMin))
                        cMax = cMin + 1.0;
                }

                if ((hasElev || attrMode) && useRamp) {
                    // Guarded: a flat mesh has zMax == zMin, and attribute mode
                    // must still color on one.
                    const double invRange = (cMax > cMin) ? 1.0 / (cMax - cMin) : 0.0;

                    // Slice US (mesh) — terrain fill classified by bed elevation
                    // through the sublayer's ClassificationScheme. The default
                    // scheme keeps the historic 5-stop legacyElevationRamp()
                    // look; a named ramp / inversion / Classified mode routes
                    // color through the scheme.
                    const OpenSWMM::Render::ClassificationScheme scheme = fillStyle->scheme();
                    const bool schemeClassified =
                        scheme.mode() ==
                        OpenSWMM::Render::ClassificationScheme::ClassMode::Classified;
                    const QString rampName = scheme.rampName();
                    const bool isDefaultTerrainRamp =
                        rampName.isEmpty() ||
                        rampName.compare(QLatin1String("terrain"), Qt::CaseInsensitive) == 0;
                    // Attribute mode always routes through the scheme: the
                    // legacyElevationRamp() fast path is a terrain palette keyed
                    // to bed elevation and means nothing for Manning's n.
                    const QColor belowColor = scheme.belowColor(), aboveColor = scheme.aboveColor();
                    const bool schemeDrivesColor = attrMode || schemeClassified ||
                                                   scheme.useCustomRange() || scheme.invertRamp() ||
                                                   !isDefaultTerrainRamp || scheme.logScale() ||
                                                   belowColor.isValid() || aboveColor.isValid();
                    const auto colorRange = scheme.effectiveRange(cMin, cMax);
                    // Where the ramp starts: the log floor under a log scale, else the range minimum.
                    double rampStart = colorRange.first;
                    if (scheme.logScale()) {
                        const double floor = OpenSWMM::Render::ClassificationScheme::logFloor(
                            colorRange.first, colorRange.second);
                        if (std::isfinite(floor) && colorRange.second > floor)
                            rampStart = std::max(rampStart, floor);
                    }
                    // Quantile / natural-breaks / std-dev edges need the data. The
                    // strided sample is capped (200k) and this runs only on a static
                    // rebuild, so no memo is needed.
                    const bool edgesNeedSamples = schemeClassified && schemeNeedsSamples(scheme);
                    const QVector<double> classEdges =
                        schemeClassified
                            ? scheme.levelEdges(cMin, cMax,
                                                edgesNeedSamples
                                                    ? (attrMode
                                                           ? m_layer->cellAttributeSamples(attrKey)
                                                           : m_layer->elevationSamples())
                                                    : QVector<double>{})
                            : QVector<double>{};

                    // Per-class alpha (classified schemes only): a class color's
                    // own alpha scales the fill alpha so a fully transparent
                    // class vanishes. Continuous ramps keep the flat fill alpha —
                    // the RGB cache below has no alpha bits, and re-evaluating a
                    // QColor per triangle on cache hits is exactly what the cache
                    // exists to avoid.
                    std::vector<quint8> classAlphas;
                    bool anyClassAlpha = false;
                    // Categorical fill never consults the scheme's classes, so it
                    // must not pick up their per-class alpha either.
                    if (schemeClassified && !catMode) {
                        const int nc = std::max(1, int(classEdges.size()) - 1);
                        classAlphas.resize(size_t(nc), 255);
                        for (int ci = 0; ci < nc; ++ci) {
                            classAlphas[size_t(ci)] = quint8(scheme.colorForClass(ci, nc).alpha());
                            if (classAlphas[size_t(ci)] != 255)
                                anyClassAlpha = true;
                        }
                    }

                    // Per-triangle fill-color cache — see the header. Only for the
                    // exact (non-overview) fill: the overview is tiny and its
                    // indices are a different space.
                    constexpr quint32 kValidBit = 0x01000000u;
                    if (!useOverview) {
                        // attrRevision() folded in so a Manning's edit cannot
                        // serve a stale cached color; attrKey compared separately
                        // because switching attributes changes nothing else.
                        // ZMin/ZMax fields hold the *classification* range (cMin/
                        // cMax), which is the elevation span in elevation mode.
                        // The style's own revision moves on every setter — palette,
                        // a category override, a hidden category — so folding it in
                        // keeps the cache honest for all of them. The no-data color
                        // is baked into cells without a value: fold it in too.
                        const quint64 curRev =
                            m_layer->geomRevision() ^ scheme.revision() ^ m_layer->attrRevision() ^
                            (fillStyle->revision() << 1) ^ (quint64(noDataColor.rgba()) << 17);
                        const double strength = fillStyle->hillshadeStrength();
                        const bool fillCacheHit =
                            rc.fillValid && rc.fillRev == curRev && rc.fillAttrKey == attrKey &&
                            rc.fillZMin == cMin && rc.fillZMax == cMax &&
                            rc.fillAzimuth == hillSpec.azimuthDeg &&
                            rc.fillAltitude == hillSpec.altitudeDeg &&
                            rc.fillZExag == hillSpec.zExaggeration &&
                            rc.fillShadowFloor == hillSpec.shadowFloor &&
                            rc.fillStrength == strength && rampEqual(rc.fillRamp, rampSpec.ramp) &&
                            rc.fillRgb.size() == size_t(tris.size());

                        if (!fillCacheHit) {
                            rc.fillRgb.assign(size_t(tris.size()), 0u);
                            rc.fillRev = curRev;
                            rc.fillAttrKey = attrKey;
                            rc.fillZMin = cMin;
                            rc.fillZMax = cMax;
                            rc.fillAzimuth = hillSpec.azimuthDeg;
                            rc.fillAltitude = hillSpec.altitudeDeg;
                            rc.fillZExag = hillSpec.zExaggeration;
                            rc.fillShadowFloor = hillSpec.shadowFloor;
                            rc.fillStrength = strength;
                            rc.fillRamp = rampSpec.ramp;
                            rc.fillValid = true;
                        }
                    }

                    // Shared per-triangle color + emit. \p cacheSlot is null for
                    // overview quads and far-zoom top-up cells (both outside the
                    // native fill-RGB cache's index space). \p attrIdx indexes the
                    // per-cell attribute vector (parallel to m_sceneTris); -1 for
                    // overview quads, which are an elevation aggregate and carry
                    // no attribute of their own — they fall back to the flat fill
                    // color so the far-zoom floor never fakes attribute data.
                    auto emitShadedTri = [&](const SWMM2DMeshLayer::SceneTri &t, quint32 *cacheSlot,
                                             int attrIdx) {
                        // Value that drives the hue: the selected attribute, or
                        // bed elevation in the historic path.
                        double cVal = double(t.zAvg);
                        bool cValOk = true;
                        if (attrMode) {
                            if (attrIdx >= 0 && attrIdx < attrVals.size()) {
                                cVal = double(attrVals[attrIdx]);
                                cValOk = std::isfinite(cVal);
                            } else {
                                cValOk = false; // overview quad — no attribute
                            }
                        }

                        // Below the ramp: the scheme's below color when set, otherwise not drawn.
                        if (!catMode && cValOk &&
                            (!std::isfinite(cVal) || (cVal < rampStart && !belowColor.isValid())))
                            return;
                        // A hidden category is not painted.
                        if (catMode && cValOk &&
                            !fillStyle->categoryVisible(int(std::lround(cVal))))
                            return;
                        quint32 packed = cacheSlot ? *cacheSlot : 0u;
                        if (packed == 0u) {
                            quint8 cr, cg, cb;
                            if (attrMode && !cValOk) {
                                // Unset attribute (every gw.* key today) or an
                                // aggregate quad: say "no data" rather than
                                // inventing a plausible color.
                                const QColor nc = (attrIdx >= 0) ? noDataColor : flat;
                                cr = quint8(nc.red());
                                cg = quint8(nc.green());
                                cb = quint8(nc.blue());
                            } else if (catMode) {
                                // One palette color per enumeration value. cVal
                                // carries the enum's own integer (InfilMethod::None
                                // is -1); the style folds it onto a palette index.
                                const QColor cc =
                                    fillStyle->categoryColorForValue(int(std::lround(cVal)));
                                cr = quint8(cc.red());
                                cg = quint8(cc.green());
                                cb = quint8(cc.blue());
                            } else if (schemeDrivesColor) {
                                const QColor sc = schemeClassified
                                                      ? scheme.colorForClassified(cVal, classEdges)
                                                      : scheme.colorForValue(cVal, cMin, cMax);
                                cr = quint8(sc.red());
                                cg = quint8(sc.green());
                                cb = quint8(sc.blue());
                            } else {
                                colorFromRamp((cVal - cMin) * invRange, rampSpec.ramp, cr, cg, cb);
                            }

                            const float ax = float(t.b.x() - t.a.x()),
                                        ay = float(t.b.y() - t.a.y());
                            const float bx = float(t.c.x() - t.a.x()),
                                        by = float(t.c.y() - t.a.y());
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
                            // Exact historic shading — color × lit, identical to
                            // SWMM2DMeshGraphicsItem::paint(). (An earlier blend by
                            // hillshadeStrength double-counted the strength — it
                            // already feeds the formula through zExaggeration — and
                            // washed the relief out to ~30%.)
                            const float lit =
                                plain ? 1.0f
                                      : qBound(kLitMin, nx * kLx + ny * kLy + nz * kLz, 1.0f);

                            const quint8 r = quint8(qBound(0, int(float(cr) * lit), 255));
                            const quint8 g = quint8(qBound(0, int(float(cg) * lit), 255));
                            const quint8 b = quint8(qBound(0, int(float(cb) * lit), 255));

                            packed =
                                kValidBit | (quint32(r) << 16) | (quint32(g) << 8) | quint32(b);
                            if (cacheSlot)
                                *cacheSlot = packed;
                        }

                        // Per-triangle alpha: class alpha × fill alpha when any
                        // classified class is non-opaque (cheap re-bin on cache
                        // hits; the RGB cache stays alpha-free).
                        quint8 triA = alpha;
                        if (anyClassAlpha && cValOk) {
                            const int ci = OpenSWMM::Render::ClassificationScheme::classIndexFor(
                                cVal, classEdges);
                            if (ci >= 0 && size_t(ci) < classAlphas.size())
                                triA = premul(classAlphas[size_t(ci)], alpha);
                        }
                        // A below / above color's own alpha scales the fill alpha.
                        if (!catMode && cValOk && schemeDrivesColor) {
                            if (cVal < rampStart && belowColor.isValid())
                                triA = premul(quint8(belowColor.alpha()), alpha);
                            else if (cVal > colorRange.second && aboveColor.isValid())
                                triA = premul(quint8(aboveColor.alpha()), alpha);
                        }

                        // Cache holds straight-alpha RGB; premultiply at vertex
                        // write so opacity edits don't invalidate the cache.
                        const quint8 r = premul(quint8((packed >> 16) & 0xFFu), triA);
                        const quint8 g = premul(quint8((packed >> 8) & 0xFFu), triA);
                        const quint8 b = premul(quint8(packed & 0xFFu), triA);

                        for (const QPointF *pt : {&t.a, &t.b, &t.c}) {
                            QSGGeometry::ColoredPoint2D v;
                            v.set(float(pt->x() - ox), float(pt->y() - oy), r, g, b, triA);
                            verts.push_back(v);
                        }
                    };

                    for (int ii = 0; ii < triCount; ++ii) {
                        const int idx = useIdx ? visibleTris[ii] : ii;
                        emitShadedTri(tris[idx], useOverview ? nullptr : &rc.fillRgb[size_t(idx)],
                                      useOverview ? -1 : idx);
                    }

                    // Far-zoom hybrid — parity with the CPU painter's LOD pass:
                    // the overview quads are only a gap-free floor; real cells
                    // still large enough on screen (≥ ~16 px², same threshold as
                    // SWMM2DMeshGraphicsItem::paint) draw on top with their true
                    // geometry, largest first via the size-sorted index, stopping
                    // as soon as cells drop below the threshold. Without this the
                    // far view is quad-bake only — blocky, cell-quantized
                    // boundary ("truncated" cells) and no large-cell detail.
                    if (useOverview) {
                        const double pxArea = double(sx_r) * double(sx_r);
                        constexpr double kLodKeepPx2 = 16.0;
                        const double minAreaScene = (pxArea > 0.0) ? kLodKeepPx2 / pxArea : 0.0;
                        int kept = 0;
                        for (int idx : m_layer->m_trisBySizeDesc) {
                            const auto &t = sceneTris[idx];
                            const double ux = t.b.x() - t.a.x(), uy = t.b.y() - t.a.y();
                            const double vx = t.c.x() - t.a.x(), vy = t.c.y() - t.a.y();
                            if (0.5 * std::abs(ux * vy - uy * vx) < minAreaScene)
                                break; // sorted desc → the rest are smaller
                            const double minX = std::min({t.a.x(), t.b.x(), t.c.x()});
                            const double maxX = std::max({t.a.x(), t.b.x(), t.c.x()});
                            const double minY = std::min({t.a.y(), t.b.y(), t.c.y()});
                            const double maxY = std::max({t.a.y(), t.b.y(), t.c.y()});
                            if (maxX < cullX0 || minX > cullX1 || maxY < cullY0 || minY > cullY1)
                                continue;
                            // Native cell index — carries a real attribute value.
                            emitShadedTri(t, nullptr, idx);
                            ++kept;
                        }
                        if (statsOn)
                            stats.visibleCells += kept;
                    }
                } else {
                    // Flat fill — either the elevation ramp is off in the
                    // style or the mesh has no elevation range to remap.
                    const quint8 fr = premul(quint8(flat.red()), alpha);
                    const quint8 fg = premul(quint8(flat.green()), alpha);
                    const quint8 fb = premul(quint8(flat.blue()), alpha);
                    for (int ii = 0; ii < triCount; ++ii) {
                        const auto &t = useIdx ? tris[visibleTris[ii]] : tris[ii];
                        for (const QPointF *pt : {&t.a, &t.b, &t.c}) {
                            QSGGeometry::ColoredPoint2D v;
                            v.set(float(pt->x() - ox), float(pt->y() - oy), fr, fg, fb, alpha);
                            verts.push_back(v);
                        }
                    }
                }
                uploadColoredVerts(rn.tri, verts);
                if (statsOn)
                    stats.addPass(
                        (useOverview ? QStringLiteral("fill(overview)") : QStringLiteral("fill")) +
                            passSuffix,
                        qint64(verts.size()),
                        qint64(verts.size() * sizeof(QSGGeometry::ColoredPoint2D)));
            } else {
                uploadColoredVerts(rn.tri, std::vector<QSGGeometry::ColoredPoint2D>{});
            }

            // ---- Contour source shared by Pass 4 and Pass 3 -------------------
            // Bed elevation reads the triangle corners; a numeric attribute reads
            // the layer's area-weighted corner values (smooth) or the cell's own
            // value at all three corners (flat bands). A categorical attribute
            // cannot be contoured. The range is the contoured values' span.
            const bool byElevation = fillStyle->colorsByElevation();
            const bool contourable = byElevation || !fillStyle->colorsByCategory();
            const QByteArray contourKey = fillStyle->colorByAttributeKey();
            double cLo = zMin, cHi = zMax;
            bool haveContourRange = hasElev;
            if (!byElevation)
                haveContourRange =
                    contourable && m_layer->cellAttributeRange(contourKey, &cLo, &cHi) && cHi > cLo;
            // The epoch of the contoured values: the geometry, plus the per-cell
            // attribute edits for an attribute row.
            const quint64 contourRev =
                m_layer->geomRevision() ^ (byElevation ? 0ull : (m_layer->attrRevision() << 1));
            const QVector<float> &cornerVals = byElevation || !haveContourRange
                                                   ? kEmptyAttrVals
                                                   : m_layer->cellAttributeCornerValues(contourKey);
            const QVector<float> &cellVals = byElevation || !haveContourRange
                                                 ? kEmptyAttrVals
                                                 : m_layer->cellAttributeValues(contourKey);
            // The marching helpers' extract contract (anchor-relative points).
            const auto makeExtract = [&](bool perCorner) {
                return [=, &cornerVals, &cellVals](const SWMM2DMeshLayer::SceneTri &t, QPointF &p0,
                                                   QPointF &p1, QPointF &p2, double &v0, double &v1,
                                                   double &v2) {
                    p0 = QPointF(t.a.x() - ox, t.a.y() - oy);
                    p1 = QPointF(t.b.x() - ox, t.b.y() - oy);
                    p2 = QPointF(t.c.x() - ox, t.c.y() - oy);
                    if (byElevation) {
                        v0 = double(t.z0);
                        v1 = double(t.z1);
                        v2 = double(t.z2);
                        return;
                    }
                    const int idx = int(&t - triBase);
                    if (perCorner) {
                        const int k = idx * 3;
                        if (k >= 0 && k + 2 < cornerVals.size()) {
                            v0 = double(cornerVals[k]);
                            v1 = double(cornerVals[k + 1]);
                            v2 = double(cornerVals[k + 2]);
                        } else {
                            v0 = v1 = v2 = nan;
                        }
                    } else {
                        const double v =
                            (idx >= 0 && idx < cellVals.size()) ? double(cellVals[idx]) : nan;
                        v0 = v1 = v2 = v;
                    }
                };
            };
            // Samples for a data-dependent classification (quantile / Jenks /
            // std-dev): the vertex elevations, or the attribute's corner (smooth)
            // or cell (flat) values.
            const auto contourSamples = [&](const OpenSWMM::Render::ClassificationScheme &scheme,
                                            bool perCorner) {
                QVector<double> out;
                if (!schemeNeedsSamples(scheme))
                    return out;
                if (byElevation)
                    SWMM2DMeshLayer::appendVertexElevationSamples(sceneTris, out);
                else
                    out = perCorner ? m_layer->cellAttributeCornerSamples(contourKey)
                                    : m_layer->cellAttributeSamples(contourKey);
                return out;
            };

            // ---- Pass 4: filled iso-bands (the row's filled contours) ---------
            // Drawn at every LOD bucket: the bands follow the static
            // classification and are cached pan/zoom-invariant below, so they
            // must not appear/disappear with zoom (exactContourBands is now
            // true Far..Near; the flag remains the hook for a future veto).
            const bool bandsVisible = rowVisible && fillStyle->filledContours() &&
                                      lod.exactContourBands && haveContourRange;
            if (bandsVisible) {
                // "Interpolate band boundaries": off fills each cell flat with its band color.
                const bool smoothBands = bandStyle->smoothBands();
                // Slice US.3 — class edges from the band style's
                // ClassificationScheme over the value range (method-aware).
                std::vector<double> levels;
                {
                    const QVector<double> edgesV = bandStyle->scheme().levelEdges(
                        cLo, cHi, contourSamples(bandStyle->scheme(), smoothBands));
                    levels.assign(edgesV.cbegin(), edgesV.cend());
                }
                const quint64 schemeRev = bandStyle->scheme().revision();
                const int nBands = std::max(1, int(levels.size()) - 1);
                const qreal bandOp = qBound(0.0, qreal(rowOp), 1.0);
                // The scheme's below / above colors: outer bands from the data's minimum to the
                // first level and from the last level to the data's maximum.
                const QColor belowCol = bandStyle->scheme().belowColor();
                const QColor aboveCol = bandStyle->scheme().aboveColor();
                const bool outerBelow =
                    belowCol.isValid() && levels.size() >= 2 && cLo < levels.front();
                const bool outerAbove =
                    aboveCol.isValid() && levels.size() >= 2 && cHi > levels.back();
                std::vector<double> marchLevels = levels;
                if (outerBelow)
                    marchLevels.insert(marchLevels.begin(), cLo);
                if (outerAbove)
                    marchLevels.push_back(cHi);

                // Contour cache — marching-triangles output is invariant to
                // pan/zoom. Recompute only when (epoch, key, range, nBands,
                // scheme revision, smooth) changes; otherwise reuse rc.bands.
                const bool bandCacheHit =
                    !rc.bands.empty() && rc.bandRev == contourRev && rc.bandKey == contourKey &&
                    rc.bandMin == cLo && rc.bandMax == cHi && rc.bandCount == nBands &&
                    rc.bandScheme == schemeRev && rc.bandSmooth == smoothBands;

                if (!bandCacheHit) {
                    rc.bands = smoothBands ? OpenSWMM::Contour::marchingTrianglesIsobands(
                                                 sceneTris, marchLevels, makeExtract(true))
                                           : OpenSWMM::Contour::flatTriangleBands(
                                                 sceneTris, marchLevels, makeExtract(false));
                    rc.bandRev = contourRev;
                    rc.bandKey = contourKey;
                    rc.bandMin = cLo;
                    rc.bandMax = cHi;
                    rc.bandCount = nBands;
                    rc.bandScheme = schemeRev;
                    rc.bandSmooth = smoothBands;
                }
                const auto &bands = rc.bands;

                std::vector<QSGGeometry::ColoredPoint2D> bandVerts;
                bandVerts.reserve(bands.size() * 9);

                for (const auto &bp : bands) {
                    if (bp.verts.size() < 3)
                        continue;
                    double pMinX = bp.verts[0].x(), pMaxX = pMinX;
                    double pMinY = bp.verts[0].y(), pMaxY = pMinY;
                    for (const QPointF &p : bp.verts) {
                        pMinX = std::min(pMinX, p.x());
                        pMaxX = std::max(pMaxX, p.x());
                        pMinY = std::min(pMinY, p.y());
                        pMaxY = std::max(pMaxY, p.y());
                    }
                    if (pMaxX < cullLocal.left() || pMinX > cullLocal.right() ||
                        pMaxY < cullLocal.top() || pMinY > cullLocal.bottom())
                        continue;
                    const int marchBands = int(marchLevels.size()) - 1;
                    const bool isBelow = outerBelow && bp.bandIndex == 0;
                    const bool isAbove = outerAbove && bp.bandIndex == marchBands - 1;
                    const int idx = std::clamp(bp.bandIndex - (outerBelow ? 1 : 0), 0, nBands - 1);
                    QColor col = isBelow   ? belowCol
                                 : isAbove ? aboveCol
                                           : bandStyle->colorForBand(idx, nBands);
                    // Band color's own alpha × sublayer opacity (multiply, don't
                    // overwrite — a fully transparent class must vanish).
                    const quint8 a =
                        quint8(qBound(0, int(col.alphaF() * bandOp * 255.0 + 0.5), 255));
                    const quint8 r = premul(quint8(col.red()), a);
                    const quint8 g = premul(quint8(col.green()), a);
                    const quint8 b = premul(quint8(col.blue()), a);
                    for (size_t i = 1; i + 1 < bp.verts.size(); ++i) {
                        auto push = [&](const QPointF &p) {
                            QSGGeometry::ColoredPoint2D v;
                            v.set(float(p.x()), float(p.y()), r, g, b, a);
                            bandVerts.push_back(v);
                        };
                        push(bp.verts[0]);
                        push(bp.verts[i]);
                        push(bp.verts[i + 1]);
                    }
                }
                uploadColoredVerts(rn.isoband, bandVerts);
                if (statsOn)
                    stats.addPass(QStringLiteral("bands") + passSuffix, qint64(bandVerts.size()),
                                  qint64(bandVerts.size() * sizeof(QSGGeometry::ColoredPoint2D)));
            } else {
                uploadColoredVerts(rn.isoband, std::vector<QSGGeometry::ColoredPoint2D>{});
            }

            // ---- Pass 3: contour lines (the row's isolines) --------------------
            // Contours render at ALL zoom levels when the user enables them: the
            // marching-triangles output is zoom-invariant and cached (see below),
            // and culled to the coverage rect, so drawing it at Far is cheap. Only
            // the row's contour-lines toggle gates it — matching the QPainter
            // fallback path, which never LOD-gated it.
            const bool isoVisible = rowVisible && fillStyle->isolines() && haveContourRange;
            if (isoVisible) {
                // Slice US.3 — interior levels from the isoline style's
                // ClassificationScheme over the value range (method-aware).
                const double widthPx = isoStyle->lineWidthPx();
                const float cHW = float(0.5 * widthPx) * invView;
                std::vector<double> levels;
                {
                    const auto lv = isoStyle->levelsForRange(
                        cLo, cHi, contourSamples(isoStyle->scheme(), true));
                    levels.assign(lv.cbegin(), lv.cend());
                }
                const quint64 isoSchemeRev = isoStyle->scheme().revision();
                const int nLevels = int(levels.size());

                // Contour cache — same memoization pattern as Pass 4.
                const bool isoCacheHit = !rc.segs.empty() && rc.isoRev == contourRev &&
                                         rc.isoKey == contourKey && rc.isoMin == cLo &&
                                         rc.isoMax == cHi && rc.isoLevels == nLevels &&
                                         rc.isoScheme == isoSchemeRev;

                if (!isoCacheHit) {
                    rc.segs =
                        OpenSWMM::Contour::marchingTriangles(sceneTris, levels, makeExtract(true));
                    rc.isoRev = contourRev;
                    rc.isoKey = contourKey;
                    rc.isoMin = cLo;
                    rc.isoMax = cHi;
                    rc.isoLevels = nLevels;
                    rc.isoScheme = isoSchemeRev;
                }
                const auto &segs = rc.segs;

                std::vector<QSGGeometry::Point2D> verts;
                verts.reserve(segs.size() * 6);
                for (const auto &s : segs) {
                    const double sMinX = std::min(s.a.x(), s.b.x());
                    const double sMaxX = std::max(s.a.x(), s.b.x());
                    const double sMinY = std::min(s.a.y(), s.b.y());
                    const double sMaxY = std::max(s.a.y(), s.b.y());
                    if (sMaxX < cullLocal.left() || sMinX > cullLocal.right() ||
                        sMaxY < cullLocal.top() || sMinY > cullLocal.bottom())
                        continue;
                    appendThickSeg(verts, float(s.a.x()), float(s.a.y()), float(s.b.x()),
                                   float(s.b.y()), cHW);
                }
                uploadFlatVerts(rn.contour, verts);
                if (statsOn)
                    stats.addPass(QStringLiteral("isolines") + passSuffix, qint64(verts.size()),
                                  qint64(verts.size() * sizeof(QSGGeometry::Point2D)));
                // Line color from the style; the row's opacity applied so users
                // can fade the contours with the row.
                const QColor lineColor = isoStyle->color();
                setFlatColor(rn.contour, withOpacity(lineColor, rowOp));

                // ---- Pass 3b: per-level labels ---------------------------
                // Drop the previous label children first so toggling labels
                // off mid-session releases the textures.
                clearChildren(rn.contourLabels);
                // Phase 3 LOD: labels gated by the policy (off at Far, capped
                // per bucket). One label per level, placed at the centroid of
                // all segment midpoints at that level.
                const bool wantLabels = isoStyle->labels() && lod.drawContourLabels;
                if (wantLabels && window()) {
                    struct LevelAccum {
                        double sumX = 0.0, sumY = 0.0;
                        int count = 0;
                    };
                    QHash<double, LevelAccum> byLevel;
                    byLevel.reserve(int(segs.size() / 4 + 1));
                    for (const auto &s : segs) {
                        auto &acc = byLevel[s.level];
                        acc.sumX += 0.5 * (s.a.x() + s.b.x());
                        acc.sumY += 0.5 * (s.a.y() + s.b.y());
                        acc.count += 1;
                    }
                    const double dpr = window()->effectiveDevicePixelRatio();
                    const qreal labelOpacity = rowOp;
                    // Textures are cached by text: a new line color or opacity must redraw them.
                    const QString labelStyle = lineColor.name(QColor::HexArgb) + QLatin1Char('|') +
                                               QString::number(labelOpacity);
                    if (labelStyle != rc.contourLabelStyle) {
                        // No label node holds one: they were deleted above.
                        for (QSGTexture *t : std::as_const(rc.contourLabelTextures))
                            if (t)
                                t->deleteLater();
                        rc.contourLabelTextures.clear();
                        rc.contourLabelStyle = labelStyle;
                    }
                    int labelBudget = std::max(1, lod.maxContourLabels);
                    for (auto it = byLevel.constBegin();
                         it != byLevel.constEnd() && labelBudget > 0; ++it) {
                        if (it.value().count <= 0)
                            continue;
                        const double cx = it.value().sumX / double(it.value().count);
                        const double cy = it.value().sumY / double(it.value().count);
                        const QString text = QString::number(it.key(), 'g', 4);

                        QSGTexture *tex = rc.contourLabelTextures.value(text, nullptr);
                        if (!tex) {
                            const QImage img = rasteriseLabel(text, lineColor, dpr, labelOpacity);
                            tex = window()->createTextureFromImage(
                                img, QQuickWindow::TextureHasAlphaChannel);
                            if (tex)
                                rc.contourLabelTextures.insert(text, tex);
                        }
                        if (!tex)
                            continue;

                        const QSizeF sz = tex->textureSize() / dpr;
                        const float w = float(sz.width()) * invView;
                        const float h = float(sz.height()) * invView;

                        auto *tn = new QSGSimpleTextureNode();
                        tn->setTexture(tex);
                        tn->setOwnsTexture(false); // cache owns it
                        tn->setRect(QRectF(cx - 0.5 * w, cy - 0.5 * h, w, h));
                        tn->setFiltering(QSGTexture::Linear);
                        rn.contourLabels->appendChildNode(tn);
                        --labelBudget;
                    }
                }
            } else {
                uploadFlatVerts(rn.contour, std::vector<QSGGeometry::Point2D>{});
                clearChildren(rn.contourLabels); // hide labels too
            }

            // ---- Pass 3c: cell value labels (MeshFillStyle::showLabels) --------
            // The row attribute's value — or category name — at each cell's
            // center, largest cells first, only while a cell covers a readable
            // area on screen and within a fixed budget: a label per cell of a
            // 1M-cell mesh at full extent would be solid noise. Textures are
            // cached by text and redrawn when the label style changes.
            clearChildren(rn.labels);
            const bool wantCellLabels = rowVisible && lod.drawFill && fillStyle->showLabels() &&
                                        lod.bucket != Qsg2DLodDecision::Far && window();
            if (wantCellLabels) {
                constexpr double kCellLabelMinAreaPx2 = 1600.0; // ~40 × 40 px on screen
                constexpr int kMaxCellLabels = 400;
                constexpr int kMaxCellLabelTextures = 2000;
                const bool byCategory = !byElevation && fillStyle->colorsByCategory();
                const QVector<float> &labelVals =
                    byElevation ? kEmptyAttrVals
                                : m_layer->cellAttributeValues(fillStyle->colorByAttributeKey());
                const int decimals = fillStyle->labelDecimals();
                const double dpr = window()->effectiveDevicePixelRatio();
                const qreal labelOpacity = rowOp;
                const QString labelStyle =
                    fillStyle->labelColor().name(QColor::HexArgb) + QLatin1Char('|') +
                    QString::number(fillStyle->labelFontPt()) + QLatin1Char('|') +
                    (fillStyle->labelHalo() ? QLatin1String("halo") : QLatin1String("plain")) +
                    QLatin1Char('|') + QString::number(labelOpacity);
                if (labelStyle != rc.cellLabelStyle) {
                    // No label node holds a texture: they were all deleted above.
                    for (QSGTexture *t : std::as_const(rc.cellLabelTextures))
                        if (t)
                            t->deleteLater();
                    rc.cellLabelTextures.clear();
                    rc.cellLabelStyle = labelStyle;
                }
                const double pxArea = double(sx_r) * double(sx_r);
                const double minAreaScene = pxArea > 0.0 ? kCellLabelMinAreaPx2 / pxArea
                                                         : std::numeric_limits<double>::infinity();
                const auto &native = sceneTris;
                const auto triArea = [](const SWMM2DMeshLayer::SceneTri &t) {
                    const double ux = t.b.x() - t.a.x(), uy = t.b.y() - t.a.y();
                    const double vx = t.c.x() - t.a.x(), vy = t.c.y() - t.a.y();
                    return 0.5 * std::abs(ux * vy - uy * vx);
                };
                QSet<int> labeled;
                int budget = kMaxCellLabels;
                // Largest cells first when the size-sorted index is ready (it is
                // baked with the overview); otherwise walk the fan in order.
                const QVector<int> &bySize = m_layer->m_trisBySizeDesc;
                const bool sorted = bySize.size() == native.size();
                for (int k = 0; k < native.size(); ++k) {
                    const int idx = sorted ? bySize[k] : k;
                    if (budget <= 0 || idx < 0 || idx >= native.size())
                        break;
                    const auto &t = native[idx];
                    const double a1 = triArea(t);
                    // Sorted by sub-triangle area, descending: a cell is at most two
                    // of them, so once a half drops under half the threshold no
                    // whole cell below can reach it.
                    if (a1 < 0.5 * minAreaScene) {
                        if (sorted)
                            break;
                        continue;
                    }
                    if (labeled.contains(t.cell))
                        continue;
                    // A quad is this fan entry and its neighbor with the same cell.
                    int sib = -1;
                    if (idx + 1 < native.size() && native[idx + 1].cell == t.cell)
                        sib = idx + 1;
                    else if (idx > 0 && native[idx - 1].cell == t.cell)
                        sib = idx - 1;
                    const double a2 = sib >= 0 ? triArea(native[sib]) : 0.0;
                    if (a1 + a2 < minAreaScene)
                        continue;
                    // Area-weighted center of the whole cell, in scene coordinates.
                    double cx = (t.a.x() + t.b.x() + t.c.x()) / 3.0 * a1;
                    double cy = (t.a.y() + t.b.y() + t.c.y()) / 3.0 * a1;
                    double zCell = double(t.zAvg);
                    if (sib >= 0) {
                        const auto &u = native[sib];
                        cx += (u.a.x() + u.b.x() + u.c.x()) / 3.0 * a2;
                        cy += (u.a.y() + u.b.y() + u.c.y()) / 3.0 * a2;
                        zCell = 0.5 * (zCell + double(u.zAvg));
                    }
                    cx /= (a1 + a2);
                    cy /= (a1 + a2);
                    if (cx < cullX0 || cx > cullX1 || cy < cullY0 || cy > cullY1)
                        continue;

                    QString text;
                    if (byElevation) {
                        if (!std::isfinite(zCell))
                            continue;
                        text = QString::number(zCell, 'f', decimals);
                    } else {
                        if (idx >= labelVals.size() || !std::isfinite(labelVals[idx]))
                            continue; // no value: nothing to say
                        const double v = double(labelVals[idx]);
                        if (byCategory) {
                            const int category = int(std::lround(v));
                            if (!fillStyle->categoryVisible(category))
                                continue;
                            text =
                                fillStyle->categoryLabel(category, fillSub->categoryName(category));
                        } else {
                            text = QString::number(v, 'f', decimals);
                        }
                    }
                    if (text.isEmpty())
                        continue;
                    labeled.insert(t.cell);

                    QSGTexture *tex = rc.cellLabelTextures.value(text, nullptr);
                    if (!tex) {
                        // Textures referenced by this pass's nodes must outlive the
                        // pass, so a full cache ends labeling rather than evicting.
                        if (rc.cellLabelTextures.size() >= kMaxCellLabelTextures)
                            break;
                        const QImage img = rasteriseLabel(
                            text, fillStyle->labelColor(), dpr, labelOpacity,
                            double(fillStyle->labelFontPt()), fillStyle->labelHalo());
                        tex = window()->createTextureFromImage(
                            img, QQuickWindow::TextureHasAlphaChannel);
                        if (tex)
                            rc.cellLabelTextures.insert(text, tex);
                    }
                    if (!tex)
                        continue;
                    const QSizeF sz = tex->textureSize() / dpr;
                    const float w = float(sz.width()) * invView;
                    const float h = float(sz.height()) * invView;
                    auto *tn = new QSGSimpleTextureNode();
                    tn->setTexture(tex);
                    tn->setOwnsTexture(false); // cache owns it
                    tn->setRect(QRectF(cx - ox - 0.5 * w, cy - oy - 0.5 * h, w, h));
                    tn->setFiltering(QSGTexture::Linear);
                    rn.labels->appendChildNode(tn);
                    --budget;
                }
                if (statsOn)
                    stats.addPass(QStringLiteral("cellLabels") + passSuffix,
                                  qint64(kMaxCellLabels - budget), 0);
            }
        };
        for (auto *row : cellRows)
            syncCellRow(row, m_nodes.cellRows[row->id()], m_cellRowCaches[row->id()]);
        // ---- Pass 2: edge rows + boundary ring -------------------------------
        // Phase 3 LOD: no dense wireframe at Far (and at Mid below the
        // cell-size gate) — a 1M-edge wireframe at full extent is a dark
        // wash, not information.
        const bool wireVisible = anyEdgeRow && lod.drawEdges;
        // The BC ring is its own sublayer (MeshBcSublayer) and draws
        // independently of the wireframe. It also outlives LOD suppression:
        // Qsg2DLodPolicy needs ~32 px per cell before it draws edges at all,
        // which is right for the interior wireframe (million-scale wash) and
        // wrong for boundary conditions — the ring is O(boundary), carries
        // the information the user turned the sublayer ON to see, and
        // vanishing it at the one zoom where the whole domain is in view
        // made the feature look broken.
        const bool bcVisible = bcSub && bcSub->isVisible() && bcStyle;
        const bool bcRingOnly = bcVisible && !wireVisible;
        const bool edgesVisible = wireVisible || bcRingOnly;
        const auto emptyEdgeRow = [&](EdgeRowNodes &en) {
            const std::vector<QSGGeometry::Point2D> empty;
            uploadFlatVerts(en.thin, empty);
            uploadFlatVerts(en.wide, empty);
            uploadColoredVerts(en.colored, std::vector<QSGGeometry::ColoredPoint2D>{});
        };
        if (edgesVisible) {
            const auto &edges = m_layer->m_sceneEdges;
            // BC-ring pass walks the layer's cached non-Wall index instead of
            // rescanning every edge each frame.
            const auto &bcRing = m_layer->bcSceneEdges();
            const int edgeCount =
                wireVisible ? (useEdgeIdx ? visibleEdges.size() : edges.size()) : bcRing.size();
            if (statsOn)
                stats.visibleEdges = edgeCount;

            // ---- Pass 2b: boundary-condition coloring --------------------
            // Every edge is colored by the BC type in the layer's flat
            // [tri*3 + edgeLocal] vector. Interior edges are Wall by
            // construction, so they stay in the wireframe rows and only
            // the boundary ring lands in the six overlay buckets — which is
            // why six extra flat nodes cost essentially nothing here.
            const auto &edgeSlots = m_layer->m_sceneEdgeSlot;
            const auto &edgeBCs = m_layer->edgeBCs();
            // A short/absent slot vector (progressive load before the heavy
            // geometry lands) must degrade to the legacy look, not to a
            // silently all-Wall mesh with the BC widths applied.
            const bool slotsUsable =
                bcVisible && edgeSlots.size() == edges.size() && !edgeBCs.isEmpty();
            // Only recolor the Wall buckets once we can actually resolve BC
            // types (and the style asks for the interior recolor). Without
            // slots every edge is *unknown*, not Wall, so the honest
            // fallback is the legacy slope coloring.
            // The BC Wall color marks the walls of the mesh BOUNDARY (owner 2026-11-13).
            // Interior edges are Wall by construction too, but they are the wireframe
            // and keep the Mesh Edges colors; recoloring them hid those colors.
            const bool wallRecolour = slotsUsable && bcStyle->wallVisible();
            // Per-type half-width, precomputed once per frame. Index 0
            // (Wall) is never read — Wall edges go to the wireframe rows.
            float kBcHW[kBcOverlayCount + 1] = {};
            for (int t = 1; t <= kBcOverlayCount; ++t)
                kBcHW[t] = float(bcStyle ? bcStyle->bcWidthForType(t) : 2.4) * 0.5f * invView;

            // The edge style's stroke style, as QPainter draws it (pattern in pen widths).
            const auto dashOf = [](const OpenSWMM::Render::MeshEdgeStyle *st) {
                QVector<qreal> dash;
                const Qt::PenStyle stroke = st ? st->dashPattern() : Qt::SolidLine;
                if (stroke != Qt::SolidLine && stroke != Qt::NoPen) {
                    QPen pen(stroke);
                    dash = pen.dashPattern();
                }
                return dash;
            };
            // Slice US (mesh) — the legacy row's slope classification via the
            // edge style's ClassificationScheme (two-tier thin/wide split; see the
            // original slice notes for the >2-class limitation).
            struct SlopeLook {
                float split = 0.35f;
                QColor thin{0, 0, 0, 130};
                QColor wide{0, 0, 0, 210};
                float thinHW = 0.f, wideHW = 0.f, thinUnit = 0.f, wideUnit = 0.f;
                bool useSlopeWidth = true;
            };
            const auto slopeLookOf = [&](const OpenSWMM::Render::MeshEdgeStyle *st) {
                SlopeLook look;
                const double width = st ? st->lineWidthPx() : 0.35;
                const double wideWidth = st ? st->wideWidthPx() : 0.9;
                look.useSlopeWidth = st ? st->useSlopeDrivenWidth() : true;
                look.split = float(st ? st->slopeBreak() : 0.35);
                look.thin = st ? st->color() : QColor(0, 0, 0, 130);
                look.wide = st ? st->wideColor() : QColor(0, 0, 0, 210);
                if (st) {
                    const auto &scheme = st->scheme();
                    const bool schemeCustomized =
                        scheme.mode() ==
                            OpenSWMM::Render::ClassificationScheme::ClassMode::Classified &&
                        (scheme.classCount() != 2 ||
                         scheme.method() != OpenSWMM::Render::BinMethod::Manual);
                    if (schemeCustomized && scheme.classCount() >= 2) {
                        const QVector<double> edgesV = scheme.levelEdges(0.0, 1.0, {});
                        if (edgesV.size() >= 3)
                            look.split = float(edgesV[1]); // first interior break
                        look.thin = scheme.colorForClass(0, scheme.classCount());
                        look.wide =
                            scheme.colorForClass(scheme.classCount() - 1, scheme.classCount());
                    }
                }
                // appendThickSeg expects a half-width; style widths are full screen
                // pixels, including on inactive meshes (QPainter/results parity).
                look.thinHW = 0.5f * float(width) * invView;
                look.wideHW = 0.5f * float(wideWidth) * invView;
                look.thinUnit = float(std::max(1.0, width)) * invView;
                look.wideUnit = float(std::max(1.0, wideWidth)) * invView;
                return look;
            };

            // One walk classifies every candidate edge: a visible BC type draws
            // here in its overlay bucket; a boundary Wall draws here in the Wall
            // color with the first edge row's widths (legend parity); everything
            // else is wireframe for the edge rows below.
            const auto *firstEdgeStyle =
                m_layer->meshEdgeSublayer() ? m_layer->meshEdgeSublayer()->edgeStyle() : nullptr;
            const SlopeLook wallLook = slopeLookOf(firstEdgeStyle);
            const QVector<qreal> wallDash = dashOf(firstEdgeStyle);
            const bool wallStroke = !firstEdgeStyle || firstEdgeStyle->dashPattern() != Qt::NoPen;
            std::vector<int> wireEdges;
            if (wireVisible)
                wireEdges.reserve(size_t(edgeCount));
            std::vector<QSGGeometry::Point2D> wallSegs;
            std::vector<QSGGeometry::Point2D> bcSegs[kBcOverlayCount];
            for (int ii = 0; ii < edgeCount; ++ii) {
                const int ei = wireVisible ? (useEdgeIdx ? visibleEdges[ii] : ii) : bcRing[ii];
                if (ei < 0 || ei >= edges.size())
                    continue;
                const auto &e = edges[ei];
                const float ax = float(e.line.x1() - ox), ay = float(e.line.y1() - oy);
                const float bx = float(e.line.x2() - ox), by = float(e.line.y2() - oy);

                bool boundaryWall = false;
                if (slotsUsable) {
                    const qint32 slot = edgeSlots[ei];
                    const int t =
                        (slot >= 0 && slot < edgeBCs.size()) ? int(edgeBCs[slot].type) : 0;
                    // t == 0 (Wall) falls through to the wireframe rows below;
                    // the range guard also absorbs a forward-version BC
                    // value. A per-type visibility OFF degrades the edge to a
                    // plain wireframe edge rather than hiding the geometry.
                    if (t > 0 && t <= kBcOverlayCount) {
                        if (bcStyle->bcTypeVisible(t)) {
                            appendThickSeg(bcSegs[t - 1], ax, ay, bx, by, kBcHW[t]);
                            continue;
                        }
                    }
                    boundaryWall = wallRecolour && t == 0 && slot >= 0 &&
                                   m_layer->isBoundaryEdge(slot / mesh::kEdgeStride,
                                                           slot % mesh::kEdgeStride);
                }

                // BC-ring pass draws nothing but the ring.
                if (!wireVisible)
                    continue;
                if (boundaryWall) {
                    if (!wallStroke)
                        continue;
                    const bool wide =
                        wallLook.useSlopeWidth && hasElev && (e.slope * invSlope > wallLook.split);
                    appendDashedThickSeg(wallSegs, ax, ay, bx, by,
                                         wide ? wallLook.wideHW : wallLook.thinHW, wallDash,
                                         wide ? wallLook.wideUnit : wallLook.thinUnit);
                    continue;
                }
                wireEdges.push_back(ei);
            }
            uploadFlatVerts(edgeWallNode, wallSegs);
            // The BC ring nodes take the BC sublayer's own opacity.
            const qreal bcOp = bcSub ? bcSub->opacity() : 1.0;
            if (bcStyle)
                setFlatColor(edgeWallNode, withOpacity(bcStyle->wallColor(), bcOp));
            size_t bcVerts = 0;
            for (int i = 0; i < kBcOverlayCount; ++i) {
                uploadFlatVerts(edgeBcNode[i], bcSegs[i]);
                if (bcStyle)
                    setFlatColor(edgeBcNode[i], withOpacity(bcStyle->bcColorForType(i + 1), bcOp));
                bcVerts += bcSegs[i].size();
            }

            // ---- The edge rows ---------------------------------------------
            // An unkeyed row is the legacy look: the thin / wide slope split as
            // two flat nodes. A row colored by an attribute (one palette color
            // per category, or the scheme over the observed range) or sized by
            // one (linear between the min / max widths) draws per-vertex colors
            // into its colored node; a value without data takes the no-data
            // color and the base width. The row's opacity scales every color.
            size_t wireVerts = 0;
            for (auto *row : edgeRowList) {
                EdgeRowNodes &en = m_nodes.edgeRowNodes[row->id()];
                const auto *st = row->edgeStyle();
                if (!row->isVisible() || !lod.drawEdges || st->dashPattern() == Qt::NoPen) {
                    emptyEdgeRow(en);
                    continue;
                }
                const qreal rowOp = row->opacity();
                const QVector<qreal> dash = dashOf(st);
                const bool keyed = st->colorsByAttribute() || !st->widthByAttributeKey().isEmpty();
                if (!keyed) {
                    const SlopeLook look = slopeLookOf(st);
                    std::vector<QSGGeometry::Point2D> thinSegs, wideSegs;
                    thinSegs.reserve(wireEdges.size() * 6);
                    wideSegs.reserve(wireEdges.size() / 8 * 6);
                    for (const int ei : wireEdges) {
                        const auto &e = edges[ei];
                        const float ax = float(e.line.x1() - ox), ay = float(e.line.y1() - oy);
                        const float bx = float(e.line.x2() - ox), by = float(e.line.y2() - oy);
                        const bool wide =
                            look.useSlopeWidth && hasElev && (e.slope * invSlope > look.split);
                        appendDashedThickSeg(wide ? wideSegs : thinSegs, ax, ay, bx, by,
                                             wide ? look.wideHW : look.thinHW, dash,
                                             wide ? look.wideUnit : look.thinUnit);
                    }
                    uploadFlatVerts(en.thin, thinSegs);
                    uploadFlatVerts(en.wide, wideSegs);
                    uploadColoredVerts(en.colored, std::vector<QSGGeometry::ColoredPoint2D>{});
                    // Wireframe nodes take the edge row's opacity.
                    setFlatColor(en.thin, withOpacity(look.thin, rowOp));
                    setFlatColor(en.wide, withOpacity(look.wide, rowOp));
                    wireVerts += thinSegs.size() + wideSegs.size();
                    continue;
                }
                // Keyed row: color source and width source from the edge providers
                // (values parallel to m_sceneEdges).
                const QByteArray colorKey = st->colorByAttributeKey();
                const QVector<float> *colorVals =
                    colorKey.isEmpty() ? nullptr : &m_layer->edgeAttributeValues(colorKey);
                AttributeColorer colorer;
                if (colorVals) {
                    double lo = 0.0, hi = 1.0;
                    const bool hasRange = m_layer->edgeAttributeRange(colorKey, &lo, &hi);
                    colorer = makeColorer(st, hasRange, lo, hi,
                                          schemeNeedsSamples(st->scheme())
                                              ? m_layer->edgeAttributeSamples(colorKey)
                                              : QVector<double>{});
                }
                AttributeScaler scaler;
                scaler.basePx = st->lineWidthPx();
                const QByteArray widthKey = st->widthByAttributeKey();
                if (!widthKey.isEmpty()) {
                    scaler.vals = &m_layer->edgeAttributeValues(widthKey);
                    scaler.on = m_layer->edgeAttributeRange(widthKey, &scaler.lo, &scaler.hi);
                    scaler.minPx = st->widthMinPx();
                    scaler.maxPx = st->widthMaxPx();
                }
                const QColor uniform = withOpacity(st->color(), rowOp);
                std::vector<QSGGeometry::ColoredPoint2D> segs;
                segs.reserve(wireEdges.size() * 6);
                for (const int ei : wireEdges) {
                    const auto &e = edges[ei];
                    QColor c = uniform;
                    if (colorVals) {
                        QColor raw;
                        const float v = ei < colorVals->size()
                                            ? (*colorVals)[ei]
                                            : std::numeric_limits<float>::quiet_NaN();
                        if (!colorer.colorFor(v, raw))
                            continue; // a hidden category is not drawn
                        c = withOpacity(raw, rowOp);
                    }
                    const double widthPx = scaler.px(ei);
                    const float hw = 0.5f * float(widthPx) * invView;
                    const float unit = float(std::max(1.0, widthPx)) * invView;
                    const quint8 a = quint8(c.alpha());
                    appendDashedThickSegColored(
                        segs, float(e.line.x1() - ox), float(e.line.y1() - oy),
                        float(e.line.x2() - ox), float(e.line.y2() - oy), hw, dash, unit,
                        premul(quint8(c.red()), a), premul(quint8(c.green()), a),
                        premul(quint8(c.blue()), a), a);
                }
                uploadFlatVerts(en.thin, std::vector<QSGGeometry::Point2D>{});
                uploadFlatVerts(en.wide, std::vector<QSGGeometry::Point2D>{});
                uploadColoredVerts(en.colored, segs);
                wireVerts += segs.size();
            }

            if (statsOn)
                stats.addPass(
                    QStringLiteral("edges"), qint64(wireVerts + wallSegs.size() + bcVerts),
                    qint64((wireVerts + wallSegs.size() + bcVerts) * sizeof(QSGGeometry::Point2D)));
        } else {
            const std::vector<QSGGeometry::Point2D> empty;
            for (auto &en : m_nodes.edgeRowNodes)
                emptyEdgeRow(en);
            uploadFlatVerts(edgeWallNode, empty);
            for (int i = 0; i < kBcOverlayCount; ++i)
                uploadFlatVerts(edgeBcNode[i], empty);
        }

        // ---- Pass 5: vertex rows (MeshNodeSublayer) + ---------------------
        // ---- Pass 5b: SWMM-coupled markers (CoupledNodeSublayer) ---------
        // Phase 3 LOD: markers only render when cells are clearly resolved
        // (Near bucket + size gate) — a marker per vertex of a 1M-cell mesh
        // at full extent is solid noise. The coupled markers keep the same
        // LOD gate (their count is O(coupled), but they mark individual
        // vertices, which are only workable at the same zoom).
        // A coupled vertex is drawn by the coupled pass (on top); drawing a
        // row's marker beneath it as well would just muddy the alpha, so the
        // rows skip it. Every vertex row colors its markers by its attribute
        // (or uniformly) and may size them by another; the coupled markers
        // take the first vertex row's shape.
        const bool coupledVisible = coupledSub && coupledSub->isVisible() && lod.drawVertexMarkers;
        {
            const auto &nodes = m_layer->m_sceneNodes;
            const auto *firstNodeStyle =
                m_layer->meshNodeSublayer() ? m_layer->meshNodeSublayer()->nodeStyle() : nullptr;
            const int coupledShape = firstNodeStyle ? int(firstNodeStyle->shape()) : 0;
            qint64 visVertCount = 0;
            size_t markerVerts = 0;
            for (auto *row : vertexRowList) {
                QSGGeometryNode *node = m_nodes.vertexRowNodes.value(row->id(), nullptr);
                if (!node)
                    continue;
                if (!row->isVisible() || !lod.drawVertexMarkers) {
                    uploadColoredVerts(node, std::vector<QSGGeometry::ColoredPoint2D>{});
                    continue;
                }
                const auto *st = row->nodeStyle();
                const qreal rowOp = row->opacity();
                const int shape = int(st->shape());
                // The style's marker shape with its outline, as QPainter's drawMarkerShape draws
                // it (CPU parity) — see appendMarkerGeometry.
                const QColor outlineUsed = withOpacity(st->outlineColor(), rowOp);
                const float outlineHW = float(st->outlineWidthPx()) * 0.5f * invView;
                const QColor uniform = withOpacity(st->color(), rowOp);
                const QByteArray colorKey = st->colorByAttributeKey();
                const QVector<float> *colorVals =
                    colorKey.isEmpty() ? nullptr : &m_layer->vertexAttributeValues(colorKey);
                AttributeColorer colorer;
                if (colorVals) {
                    double lo = 0.0, hi = 1.0;
                    const bool hasRange = m_layer->vertexAttributeRange(colorKey, &lo, &hi);
                    colorer = makeColorer(st, hasRange, lo, hi,
                                          schemeNeedsSamples(st->scheme())
                                              ? m_layer->vertexAttributeSamples(colorKey)
                                              : QVector<double>{});
                }
                AttributeScaler scaler;
                scaler.basePx = st->markerSizePx();
                const QByteArray sizeKey = st->sizeByAttributeKey();
                if (!sizeKey.isEmpty()) {
                    scaler.vals = &m_layer->vertexAttributeValues(sizeKey);
                    scaler.on = m_layer->vertexAttributeRange(sizeKey, &scaler.lo, &scaler.hi);
                    scaler.minPx = st->sizeMinPx();
                    scaler.maxPx = st->sizeMaxPx();
                }
                std::vector<QSGGeometry::ColoredPoint2D> verts;
                verts.reserve(size_t(nodes.size()) * 6);
                for (int i = 0; i < nodes.size(); ++i) {
                    const auto &n = nodes[i];
                    const double nx = n.pt.x();
                    const double ny = n.pt.y();
                    if (nx < cullX0 || nx > cullX1 || ny < cullY0 || ny > cullY1)
                        continue;
                    if (n.tagged && coupledVisible)
                        continue; // the coupled pass draws it
                    QColor c = uniform;
                    if (colorVals) {
                        QColor raw;
                        const float v = i < colorVals->size()
                                            ? (*colorVals)[i]
                                            : std::numeric_limits<float>::quiet_NaN();
                        if (!colorer.colorFor(v, raw))
                            continue; // a hidden category is not drawn
                        c = withOpacity(raw, rowOp);
                    }
                    const float r = float(scaler.px(i)) * 0.5f * invView;
                    OpenSWMM::Render::appendMarkerGeometry(verts, float(nx - ox), float(ny - oy), r,
                                                           shape, c, outlineUsed, outlineHW);
                    ++visVertCount;
                }
                uploadColoredVerts(node, verts);
                markerVerts += verts.size();
            }

            std::vector<QSGGeometry::ColoredPoint2D> coupledVerts;
            if (coupledVisible) {
                const QColor coupledC =
                    coupledStyle ? coupledStyle->color() : QColor(0xff, 0x8c, 0, 235);
                const float coupledR = coupledStyle
                                           ? float(coupledStyle->markerSizePx()) * 0.5f * invView
                                           : 2.5f * invView;
                const QColor coupledUsed = withOpacity(coupledC, coupledSub->opacity());
                for (const auto &n : nodes) {
                    if (!n.tagged)
                        continue;
                    const double nx = n.pt.x();
                    const double ny = n.pt.y();
                    if (nx < cullX0 || nx > cullX1 || ny < cullY0 || ny > cullY1)
                        continue;
                    OpenSWMM::Render::appendMarkerGeometry(coupledVerts, float(nx - ox),
                                                           float(ny - oy), coupledR, coupledShape,
                                                           coupledUsed, Qt::transparent, 0.f);
                    ++visVertCount;
                }
            }
            // Blown-out sealed lids: a handful of markers, drawn at every zoom (no vertex
            // LOD gate) above the coupled markers, in their own color and shape with a
            // light ring so they read over water.
            if (coupledSub && coupledSub->isVisible() && coupledStyle) {
                const QColor blownUsed =
                    withOpacity(coupledStyle->blownOutColor(), coupledSub->opacity());
                const QColor ring = withOpacity(QColor(255, 255, 255, 230), coupledSub->opacity());
                const float blownR = float(coupledStyle->blownOutSizePx()) * 0.5f * invView;
                const int blownShape =
                    OpenSWMM::Render::CoupledNodeStyle::blownOutShape(coupledShape);
                for (const QPointF &pt : m_layer->blownOutMarkerPoints()) {
                    if (pt.x() < cullX0 || pt.x() > cullX1 || pt.y() < cullY0 || pt.y() > cullY1)
                        continue;
                    OpenSWMM::Render::appendMarkerGeometry(coupledVerts, float(pt.x() - ox),
                                                           float(pt.y() - oy), blownR, blownShape,
                                                           blownUsed, ring, 0.75f * invView);
                }
            }
            uploadColoredVerts(coupledMarkNode, coupledVerts);
            if (statsOn) {
                stats.visibleVertices = visVertCount;
                stats.addPass(QStringLiteral("markers"), qint64(markerVerts + coupledVerts.size()),
                              qint64((markerVerts + coupledVerts.size()) *
                                     sizeof(QSGGeometry::ColoredPoint2D)));
            }
        }
        // Exact cell footprints: sparse O(couplings), never decimated by terrain LOD.
        const auto drawCells = [&](const OpenSWMM::Render::CoupledCellSublayer *sub,
                                   QSGGeometryNode *fillNode, QSGGeometryNode *outlineNode) {
            std::vector<QSGGeometry::Point2D> cellFill, cellOutline;
            if (!sub || !sub->isVisible()) {
                uploadFlatVerts(fillNode, cellFill);
                uploadFlatVerts(outlineNode, cellOutline);
                return;
            }
            const auto *style = sub->coupledStyle();
            const auto withCellOpacity = [sub](QColor color) {
                color.setAlphaF(color.alphaF() * sub->opacity());
                return color;
            };
            setFlatColor(fillNode, withCellOpacity(style->fillColor()));
            setFlatColor(outlineNode, withCellOpacity(style->outlineColor()));
            const float halfWidth = float(style->outlineWidthPx()) * 0.5f * invView;
            for (const int cellIndex : m_layer->highlightedCells(sub)) {
                if (cellIndex + 1 >= m_layer->m_cellSceneStart.size())
                    continue;
                const int start = m_layer->m_cellSceneStart[cellIndex];
                const int end = m_layer->m_cellSceneStart[cellIndex + 1];
                if (start == end)
                    continue; // Invalid cells have no scene fan.
                const auto &cell = m_layer->mesh().triangles[cellIndex];
                QPolygonF polygon;
                for (int k = 0; k < cell.vertexCount(); ++k)
                    polygon.append(m_layer->m_sceneNodes[cell.vertex(k)].pt);
                if (!cullRect.intersects(polygon.boundingRect()))
                    continue;
                for (int i = start; i < end; ++i) {
                    const auto &tri = m_layer->m_sceneTris[i];
                    for (const QPointF &point : {tri.a, tri.b, tri.c}) {
                        QSGGeometry::Point2D vertex;
                        vertex.set(float(point.x() - ox), float(point.y() - oy));
                        cellFill.push_back(vertex);
                    }
                }
                // Use the outer cell ring so quads do not show their storage diagonal.
                for (int k = 0; k < polygon.size(); ++k) {
                    const QPointF a = polygon[k] - QPointF(ox, oy);
                    const QPointF b = polygon[(k + 1) % polygon.size()] - QPointF(ox, oy);
                    appendThickSeg(cellOutline, float(a.x()), float(a.y()),
                                   float(b.x()), float(b.y()), halfWidth);
                }
            }
            uploadFlatVerts(fillNode, cellFill);
            uploadFlatVerts(outlineNode, cellOutline);
        };
        drawCells(m_layer->coupledCellSublayer(), m_nodes.coupledCellFill,
                  m_nodes.coupledCellOutline);
        drawCells(m_layer->roofCellSublayer(), m_nodes.roofCellFill, m_nodes.roofCellOutline);

        // ---- Pass 5c: groundwater sources / aquifer node beds (R7) ------
        // A handful of markers, drawn at every zoom (no vertex LOD gate):
        // sources as squares, beds as diamonds, an EXCHANGE NO bed gray.
        std::vector<QSGGeometry::ColoredPoint2D> gwVerts;
        const auto *gwSub = m_layer->groundwaterMarkerSublayer();
        if (gwSub && gwSub->isVisible()) {
            using Kind = OpenSWMMVis::Groundwater::GroundwaterMapMarker::Kind;
            const auto *gwStyle = gwSub->markerStyle();
            const float r = float(gwStyle->markerSizePx()) * 0.5f * invView;
            for (const auto &m : m_layer->groundwaterSceneMarkers()) {
                QColor c = m.kind == Kind::Source    ? gwStyle->sourceColor()
                           : m.kind == Kind::NodeBed ? gwStyle->bedColor()
                                                     : gwStyle->noExchangeColor();
                c.setAlpha(int(qBound(0.0, c.alpha() * gwSub->opacity(), 255.0)));
                const quint8 ca = quint8(c.alpha());
                const auto V = [&](float x, float y) {
                    QSGGeometry::ColoredPoint2D v;
                    v.set(x, y, premul(quint8(c.red()), ca), premul(quint8(c.green()), ca),
                          premul(quint8(c.blue()), ca), ca);
                    return v;
                };
                const float cx = float(m.pt.x() - ox), cy = float(m.pt.y() - oy);
                if (m.kind == Kind::Source) {
                    for (const auto &p : {V(cx - r, cy - r), V(cx + r, cy - r), V(cx - r, cy + r),
                                          V(cx + r, cy - r), V(cx + r, cy + r), V(cx - r, cy + r)})
                        gwVerts.push_back(p);
                } else {
                    for (const auto &p : {V(cx, cy - r), V(cx + r, cy), V(cx - r, cy),
                                          V(cx + r, cy), V(cx, cy + r), V(cx - r, cy)})
                        gwVerts.push_back(p);
                }
            }
        }
        uploadColoredVerts(gwMarkNode, gwVerts);
    }

    // ---- §V selection-overlay pass ------------------------------------
    // Rebuilt on the Selection domain only (plus Geometry/Lod epochs) — a
    // pick no longer re-tessellates the fill, bands, edges, or markers.
    // Always exact and never LOD-suppressed: hidden dense passes must not
    // hide the user's selection.
    if (rebuildSel) {
        const auto &selV = m_layer->highlightedVertices();
        const auto &selE = m_layer->highlightedEdges();
        const auto &selT = m_layer->highlightedTriangles();
        const auto &nodes = m_layer->m_sceneNodes;
        const auto &triangles = m_layer->mesh().triangles;

        // Selected cells — translucent fill drawn under the edge / vertex
        // glyphs. The cell's sub-triangle fan (one triangle, two for a
        // quad) via the layer's cell → fan map.
        const auto &sceneTris = m_layer->m_sceneTris;
        const auto &cellStart = m_layer->m_cellSceneStart;
        const int nCells = cellStart.size() - 1;
        std::vector<QSGGeometry::Point2D> selTriVerts;
        selTriVerts.reserve(selT.size() * 6);
        for (int c : selT) {
            if (c < 0 || c >= nCells)
                continue;
            for (int i = cellStart[c]; i < cellStart[c + 1]; ++i) {
                const auto &st = sceneTris[i];
                for (const QPointF *pt : {&st.a, &st.b, &st.c}) {
                    QSGGeometry::Point2D p;
                    p.x = float(pt->x() - ox);
                    p.y = float(pt->y() - oy);
                    selTriVerts.push_back(p);
                }
            }
        }
        uploadFlatVerts(selTriNode, selTriVerts);
        setFlatColor(selTriNode, kSelTriColor);

        std::vector<QSGGeometry::Point2D> selEdgeSegs;
        std::vector<QSGGeometry::Point2D> selVertQuads;
        const float kSelEdgeHW = 1.6f * invView; // ~3.2 px wide
        const float kSelVertHR = 5.0f * invView; // ~5 px diamond half-extent

        selEdgeSegs.reserve(selE.size() * 6);
        selVertQuads.reserve(selV.size() * 6);

        // Selected edges first (under the vertex glyphs).
        for (int flat : selE) {
            const int t = mesh::slotCell(flat);
            const int e = mesh::slotLocal(flat);
            if (t < 0 || t >= triangles.size())
                continue;
            const auto &tri = triangles[t];
            if (e >= tri.vertexCount())
                continue;
            int va = -1, vb = -1;
            mesh::edgeEndpoints(tri, e, va, vb);
            if (va < 0 || vb < 0 || va >= nodes.size() || vb >= nodes.size())
                continue;
            const float ax = float(nodes[va].pt.x() - ox);
            const float ay = float(nodes[va].pt.y() - oy);
            const float bx = float(nodes[vb].pt.x() - ox);
            const float by = float(nodes[vb].pt.y() - oy);
            appendThickSeg(selEdgeSegs, ax, ay, bx, by, kSelEdgeHW);
        }

        // Selected vertices — diamond marker (two triangles forming a
        // square rotated 45°). Visible against light and dark backgrounds.
        auto pushQuad = [&](float cx, float cy, float r) {
            auto v = [](float x, float y) {
                QSGGeometry::Point2D p;
                p.x = x;
                p.y = y;
                return p;
            };
            selVertQuads.push_back(v(cx, cy - r));
            selVertQuads.push_back(v(cx + r, cy));
            selVertQuads.push_back(v(cx - r, cy));
            selVertQuads.push_back(v(cx + r, cy));
            selVertQuads.push_back(v(cx, cy + r));
            selVertQuads.push_back(v(cx - r, cy));
        };
        for (int vi : selV) {
            if (vi < 0 || vi >= nodes.size())
                continue;
            pushQuad(float(nodes[vi].pt.x() - ox), float(nodes[vi].pt.y() - oy), kSelVertHR);
        }

        uploadFlatVerts(selEdgeNode, selEdgeSegs);
        uploadFlatVerts(selVertNode, selVertQuads);
        setFlatColor(selEdgeNode, kSelEdgeColor);
        setFlatColor(selVertNode, kSelVertColor);
        if (statsOn)
            stats.addPass(QStringLiteral("selection"),
                          qint64(selTriVerts.size() + selEdgeSegs.size() + selVertQuads.size()),
                          qint64((selTriVerts.size() + selEdgeSegs.size() + selVertQuads.size()) *
                                 sizeof(QSGGeometry::Point2D)));

        m_lastSelVerts = selV;
        m_lastSelEdges = selE;
        m_lastSelTris = selT;
    }

    // ---- Snapshot / key bookkeeping -----------------------------------
    if (rebuildStatic) {
        m_lastAttrRev = m_layer->attrRevision();
        m_lastBcRev = m_layer->bcRevision();
    }
    if (rebuildStatic || rebuildSel) {
        if (bits & D::Geometry)
            m_lastGeomRev = m_layer->geomRevision();
        m_builtLodKey = lod.contentKey();
        m_builtCoverage = cullRect;
    }

    // ---- Transform (always — pan = matrix update only) --------------------
    applyTransform();
    if (statsOn)
        stats.logIfEnabled();
    return root;
}
