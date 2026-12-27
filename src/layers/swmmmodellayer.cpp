/**
 * @file      swmmmodellayer.cpp
 * @brief     subcatchments, rain gages) and provides geometry-editing and spatial-query APIs.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmmmodellayer.h"
#include "io/engineinputplugin.h"
#include "ui/properties/linkendpointref.h"
#include "plugins/extensionattributes.h"
#include "layers/swmmelementsymboladapter.h"
#include "layers/hydrographmodels.h"
#include "ui/dialogs/ilayerstylesubject.h"
#include "ui/dialogs/simulationoptionsdialog.h"
#include "timeseries/timeseriesregistry.h"
#include "pattern/patternregistry.h"
#include "curve/curveregistry.h"
#include "controls/controlruleregistry.h"
#include "controls/ruleheader.h"
#include "transect/transectregistry.h"
#include "aquifer/aquiferregistry.h"
#include "inlet/inletregistry.h"
#include "landuse/landuseregistry.h"
#include "lid/lidcontrolregistry.h"
#include "pollutant/pollutantregistry.h"
#include "snowpack/snowpackregistry.h"
#include "street/streetregistry.h"
#include "sectiongeometry/sectiongeometryregistry.h"
#include "ui/models/userflagsmodel.h"
#include "transect/transectprovider.h"
#include "timeseries/timeseriesprovider.h"
#include "core/crsreproject.h"
#include "core/editgeometry.h"
#include "core/polylinemeasure.h"
#include "render/subcatchmentgeometry.h"
#include "core/preferencesmanager.h"
#include "core/swmmidentifier.h"
#include "core/unitsystem.h"
#include "map/swmmlayeritem.h"
#include "map/spatialreferencesystem.h"
#include "map/mapextent.h"
#include "map/mapcanvas.h"    // setEditCanvas() — undo host for mediated edits
#include "map/mapundostack.h"
#include "ui/panels/usagetablemodel.h"
#include "layers/nodestructureedits.h"
#include "ui/panels/swmmattributetablemodel.h"
#include "ui/linkoffsetdisplay.h" // writeLinkNodes (D4), identifyForDisplay (O4)
#include "render/ifeaturerenderer.h"
#include "render/multikindrenderer.h"
#include "render/renderers/categorizedrenderer.h"
#include "render/renderers/graduatedrenderer.h"
#include "render/renderers/rulebasedrenderer.h"
#include "render/renderers/singlesymbolrenderer.h"
// Slice B.4 — Rule Model mirror over per-kind renderers.
#include "render/rule.h"
#include "render/rulelist.h"
#include "render/symbollayer.h"
#include "render/symbolstyle.h"
// Slice SS.4 — back-propagation of Rule SymbolStyle edits into the
// legacy per-kind SWMMElementSymbol struct that the painter consumes.
#include "render/linesymbollayer.h"
#include "render/markersymbollayer.h"

#include <QColor>
#include <QFile>
#include <QGraphicsScene>
#include <QDebug>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QMetaType>
#include <QPolygonF>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QtMath>
#include <QVariant>

#include <cmath>
#include <cstring>
#include <utility>
#include <algorithm>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <ogr_spatialref.h>
#include <ogr_geometry.h>

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_subcatchments.h>
#include <openswmm/engine/openswmm_gages.h>
#include <openswmm/engine/openswmm_spatial.h>
#include <openswmm/engine/openswmm_edit.h>
// Slice BM.0 — non-spatial data-object accessors.
#include <openswmm/engine/openswmm_tables.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_pollutants.h>
#include <openswmm/engine/openswmm_quality.h>
#include <openswmm/engine/openswmm_controls.h>
#include <openswmm/engine/openswmm_inflows.h>

#include <nanoflann.hpp>

// Load-phase profiling (opt-in). Enable with:
//   QT_LOGGING_RULES="openswmm.load.*=true"
// Surfaces per-sub-phase timings for the .inp adopt path (SoA copy split by
// object kind + geometry-cache split by sub-step) so a slow open can be
// attributed precisely. Off by default — no cost on the normal open path.
Q_LOGGING_CATEGORY(lcLoadModel, "openswmm.load.model")
// Selection-path timings — off by default; enable with
// QT_LOGGING_RULES="openswmm.selection.perf.debug=true".
Q_LOGGING_CATEGORY(lcSelPerf, "openswmm.selection.perf")
// Bulk-delete timings (BULK_DELETE_AND_WINDOWS_OPEN_PERF_PLAN Phase 0):
// the one-shot endBulkEdit close, split by sub-step. Enable with
// QT_LOGGING_RULES="openswmm.bulkdelete=true".
Q_LOGGING_CATEGORY(lcBulkDelLayer, "openswmm.bulkdelete")

// ---------------------------------------------------------------------------
// nanoflann adaptor + KD-tree types (private to this translation unit)
// ---------------------------------------------------------------------------
namespace
{

// Clean rings separately: a shared boundary vertex must not collapse the
// closing marker of one part together with the start of the next.
QVector<QPointF> cleanSubcatchmentVertices(const QVector<QPointF> &points)
{
    const auto rings = OpenSWMM::Render::SubcatchmentGeometry::rings(points);
    if (rings.size() <= 1)
        return EditGeometry::cleanPolygonRing(points);
    QVector<QPointF> result;
    for (const auto &range : rings) {
        const auto ring = EditGeometry::cleanPolygonRing(points.mid(range.first, range.count));
        if (ring.size() < 3)
            continue;
        result += ring;
        result.append(ring.first());
    }
    return result;
}

// Adaptor for a pair of parallel double arrays (xs, ys), each of length n.
struct PtAdaptor {
    const double *xs = nullptr;
    const double *ys = nullptr;
    std::size_t n = 0;

    /**
     * @return Borrowed adaptor count n; backing parallel arrays must remain alive/stable.
     */
    std::size_t kdtree_get_point_count() const { return n; }
    /**
     * @param[in] i Index strictly below n, no bounds checks.
     * @param[in] dim Axis0X, any other valueY; tree is configured dimension2.
     * @return Native-map coordinate from borrowed parallel arrays; no reprojection.
     */
    double kdtree_get_pt(std::size_t i, std::size_t dim) const { return dim == 0 ? xs[i] : ys[i]; }
    /**
     * @return False, leaving unnamed caller bbox untouched so nanoflann computes bounds.
     */
    template <class BBOX> bool kdtree_get_bbox(BBOX &) const { return false; }
};

using Kd2 = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double, PtAdaptor>,
                                                PtAdaptor, 2>;

// ---------------------------------------------------------------------------
// Slice SS.4 — Rule → SWMMElementSymbol back-propagation helpers.
//
// The painter (swmmlayeritem.cpp) reads m_*Sym SWMMElementSymbol fields
// directly. Without this back-prop, edits made through the Rule path's
// SymbolStyleAdapter (B.6c / SS.1) sit in the Rule's SymbolStyle but
// never reach the canvas — see RENDERING_SINGLE_SYMBOL_TRANSFER_PLAN.md.
//
// Each helper reads the Rule's first SymbolLayer (when the renderer is
// SingleSymbol) and overlays the matching fields onto a SWMMElementSymbol
// in place. Caller (buildRuleListLazy) writes back via the existing
// set*Symbol setters, which already flag m_needsRebuild + emit
// repaintRequested.
// ---------------------------------------------------------------------------

/**
 * @param[in] layer Stable typed first SymbolLayer, parsed through corresponding spec defaults.
 * @param[in, out] sym Mutable legacy symbol updated in place, unrelated fields retained.
 * @brief Apply Marker spec fill/outline/size/glyph/labels to legacy value; pixel dimensions
 *   unchanged, no layer notification or range checks.
 */
void applyMarkerSymbolToElement(const OpenSWMM::Render::SymbolLayer &layer, SWMMElementSymbol &sym)
{
    const auto spec = OpenSWMM::Render::MarkerSymbolLayerSpec::fromSymbolLayer(layer);
    sym.fillColor = spec.fillColor;
    sym.outlineColor = spec.outlineColor;
    sym.outlineWidth = spec.outlineWidth;
    sym.size = spec.sizePx;
    sym.markerShape = spec.shape;
    sym.showLabel = spec.showLabel;
    sym.labelFont = spec.labelFont;
    sym.labelColor = spec.labelColor;
}

/**
 * @param[in] layer Stable typed first SymbolLayer, parsed through corresponding spec defaults.
 * @param[in, out] sym Mutable legacy symbol updated in place, unrelated fields retained.
 * @brief Apply Line spec outline color/width, arrows and labels to legacy value; pixel dimensions
 *   unchanged, no layer notification or range checks.
 */
void applyLineSymbolToElement(const OpenSWMM::Render::SymbolLayer &layer, SWMMElementSymbol &sym)
{
    const auto spec = OpenSWMM::Render::LineSymbolLayerSpec::fromSymbolLayer(layer);
    // The legacy painter uses outlineColor/outlineWidth as the pen
    // color/width on links — map line color/width onto them.
    sym.outlineColor = spec.color;
    sym.outlineWidth = spec.width;
    sym.showArrows = spec.drawArrows;
    sym.arrowSize = spec.arrows.lengthPx;
    sym.arrowWidth = spec.arrows.widthPx;
    sym.arrowColor = spec.arrows.color;
    sym.arrowOnlyWhenFlowPos = spec.arrowOnlyWhenFlowPos;
    sym.showLabel = spec.showLabel;
    sym.labelFont = spec.labelFont;
    sym.labelColor = spec.labelColor;
}

/**
 * @param[in] layer Stable typed first SymbolLayer, parsed through corresponding spec defaults.
 * @param[in, out] sym Mutable legacy symbol updated in place, unrelated fields retained.
 * @brief Apply Marker-derived polygon fill/outline/labels, retaining marker-only fields to legacy
 *   value; pixel dimensions unchanged, no layer notification or range checks.
 */
void applyPolygonSymbolToElement(const OpenSWMM::Render::SymbolLayer &layer, SWMMElementSymbol &sym)
{
    // Polygon archetype reuses the marker spec's fill / outline / label
    // keys — that's the canonical naming. Marker-only fields (size,
    // shape) are ignored for polygons.
    const auto spec = OpenSWMM::Render::MarkerSymbolLayerSpec::fromSymbolLayer(layer);
    sym.fillColor = spec.fillColor;
    sym.outlineColor = spec.outlineColor;
    sym.outlineWidth = spec.outlineWidth;
    sym.showLabel = spec.showLabel;
    sym.labelFont = spec.labelFont;
    sym.labelColor = spec.labelColor;
}

/*! Slice SS.4 — pick the right back-prop helper for the category and
 *  apply it. No-op when the rule's renderer isn't SingleSymbol or its
 *  symbol has no layers (preserves the static fallback during
 *  Graduated / Categorized animation modes — see plan §4.5).
 * @param[in] rule Nullable borrowed Rule; requires SingleSymbol renderer with nonempty first layer.
 * @param[in] c Spatial category choosing line/polygon/default marker conversion.
 * @param[in, out] sym Mutable legacy symbol, unchanged for null/non-single/empty rule.
 * @note Applies first-layer typed spec without checking layer kind matches category; defaults can
 *   overwrite absent props. Does not emit or write back layer; caller invokes symbol setter.
 */
void backPropRuleSymbolToElement(const OpenSWMM::Render::Rule *rule, SWMMModelLayer::Category c,
                                 SWMMElementSymbol &sym)
{
    using namespace OpenSWMM::Render;
    if (!rule)
        return;
    const auto *ssr = dynamic_cast<const SingleSymbolRenderer *>(rule->renderer());
    if (!ssr)
        return;
    const SymbolStyle &style = ssr->symbol();
    if (style.layers.isEmpty())
        return;
    const SymbolLayer &layer = style.layers.first();

    using L = SWMMModelLayer;
    switch (c) {
    case L::CatConduits:
    case L::CatPumps:
    case L::CatOrifices:
    case L::CatWeirs:
    case L::CatOutlets:
        applyLineSymbolToElement(layer, sym);
        break;
    case L::CatSubcatchments:
        applyPolygonSymbolToElement(layer, sym);
        break;
    default:
        applyMarkerSymbolToElement(layer, sym);
        break;
    }
}

} // anonymous namespace

// SWMMKdTrees owns the flat x/y arrays that the PtAdaptors reference plus
// the two KD-trees.  Defined here (not in the header) so nanoflann.hpp is
// never pulled into consumers of swmmmodellayer.h.
struct SWMMKdTrees {
    QVector<double> nodeX, nodeY; ///< parallel to SWMMModelLayer::m_nodes
    QVector<double> gageX, gageY; ///< parallel to SWMMModelLayer::m_gages

    PtAdaptor nodeAdaptor;
    PtAdaptor gageAdaptor;

    std::unique_ptr<Kd2> nodeTree;
    std::unique_ptr<Kd2> gageTree;
};

// ---------------------------------------------------------------------------
// Helper: map coordinate → scene coordinate (Y-flipped)
// ---------------------------------------------------------------------------

/**
 * @param[in] mx Canvas-map X already projected as needed.
 * @param[in] my Canvas-map Y already projected as needed.
 * @return Scene point(mx,-my); no CRS/unit transform.
 */
static inline QPointF toScene(double mx, double my)
{
    return QPointF(mx, -my);
}

// ---------------------------------------------------------------------------
// Per-kind renderer helpers (Slice BI-MK.1, 2026-05-24)
// ---------------------------------------------------------------------------

namespace
{

using OpenSWMM::Render::SymbolLayer;
using OpenSWMM::Render::SymbolLayerKind;
using OpenSWMM::Render::SymbolStyle;

// Pick the natural SymbolLayer kind for a given Category geometry —
// point glyphs for nodes / rain gages, line glyphs for the five link
// kinds, and a filled-polygon style for subcatchments.
/**
 * @param[in] c Spatial category.
 * @return SimpleLine for links, SimpleFill for catchments, SimpleMarker for node/gage/unknown
 *   category.
 */
SymbolLayerKind layerKindFor(SWMMModelLayer::Category c)
{
    switch (c) {
    case SWMMModelLayer::CatJunctions:
    case SWMMModelLayer::CatOutfalls:
    case SWMMModelLayer::CatStorage:
    case SWMMModelLayer::CatDividers:
    case SWMMModelLayer::CatRainGages:
        return SymbolLayerKind::SimpleMarker;
    case SWMMModelLayer::CatConduits:
    case SWMMModelLayer::CatPumps:
    case SWMMModelLayer::CatOrifices:
    case SWMMModelLayer::CatWeirs:
    case SWMMModelLayer::CatOutlets:
        return SymbolLayerKind::SimpleLine;
    case SWMMModelLayer::CatSubcatchments:
        return SymbolLayerKind::SimpleFill;
    case SWMMModelLayer::NumCategories:
        break;
    }
    return SymbolLayerKind::SimpleMarker;
}

// Build a SingleSymbolRenderer that mirrors `s` for the given category's
// geometry. The renderer is the legend / dialog / .oswp source of truth
// for "this kind looks like…"; the legacy m_*Sym field remains the paint
// source of truth (write-through both ways via the setters).
/**
 * @param[in] s Legacy symbol value, pixel dimensions and QColor variants.
 * @param[in] c Category choosing point/line/fill archetype.
 * @return Owned one-layer SymbolStyle with canonical color/width/size/glyph/label props and link
 *   arrow metadata. No layer mutation or signals.
 */
SymbolStyle styleFromElementSymbol(const SWMMElementSymbol &s, SWMMModelLayer::Category c)
{
    SymbolStyle style;
    SymbolLayer layer;
    layer.kind = layerKindFor(c);
    // X1 — canonical color encoding: QColor *variants* under the keys the
    // typed spec readers use (Marker/Fill specs read "fillColor" +
    // "outlineColor"; Line spec reads its pen color from "color"). The
    // previous hex-string writes under "color"/"outlineColor" were invisible
    // to the spec readers (value<QColor>() does not parse hex) and to the
    // legend (reads "color" only) — the dialog opened on defaults and the
    // legend fell back to gray.
    if (layer.kind == SymbolLayerKind::SimpleLine) {
        // The legacy link painter draws with the *pen* (outlineColor); the
        // line grammar's editable color key is "color". Keep fillColor too
        // so the struct round-trips losslessly (M1.a).
        layer.props.insert(QStringLiteral("color"), QVariant::fromValue(s.outlineColor));
        layer.props.insert(QStringLiteral("fillColor"), QVariant::fromValue(s.fillColor));
    } else {
        layer.props.insert(QStringLiteral("fillColor"), QVariant::fromValue(s.fillColor));
    }
    layer.props.insert(QStringLiteral("outlineColor"), QVariant::fromValue(s.outlineColor));
    layer.props.insert(QStringLiteral("outlineWidth"), s.outlineWidth);
    if (layer.kind == SymbolLayerKind::SimpleLine) {
        layer.props.insert(QStringLiteral("width"), s.size);
    } else {
        layer.props.insert(QStringLiteral("size"), s.size);
        if (layer.kind == SymbolLayerKind::SimpleMarker) {
            // X1 — store the canonical int (the adapters write ints and
            // MarkerSymbolLayerSpec reads via toInt(); a token string read
            // through toInt() collapsed every shape to 0 = Circle).
            layer.props.insert(QStringLiteral("shape"), static_cast<int>(s.markerShape));
        }
    }
    // M1 — round-trip labels + flow arrows so the SymbolStyle is a LOSSLESS
    // representation of the legacy struct. Prerequisite for making the
    // renderer the single source of truth (the struct must be fully
    // reconstructable from the style; see elementSymbolFromStyle).
    layer.props.insert(QStringLiteral("showLabel"), s.showLabel);
    layer.props.insert(QStringLiteral("labelFont"), QVariant::fromValue(s.labelFont));
    layer.props.insert(QStringLiteral("labelColor"), QVariant::fromValue(s.labelColor));
    if (layer.kind == SymbolLayerKind::SimpleLine) {
        layer.props.insert(QStringLiteral("drawArrows"), s.showArrows);
        layer.props.insert(QStringLiteral("arrowLengthPx"), s.arrowSize);
        layer.props.insert(QStringLiteral("arrowWidthPx"), s.arrowWidth);
        layer.props.insert(QStringLiteral("arrowColor"), QVariant::fromValue(s.arrowColor));
        layer.props.insert(QStringLiteral("arrowOnlyWhenFlowPos"), s.arrowOnlyWhenFlowPos);
    }
    // 3D globe viewer R39: the node kinds' ground marker, lossless as the arrows.
    if (layer.kind == SymbolLayerKind::SimpleMarker && c != SWMMModelLayer::CatRainGages) {
        layer.props.insert(QStringLiteral("groundMarkerShown"), s.showGroundMarker);
        layer.props.insert(QStringLiteral("groundMarker"), int(s.groundMarker));
        layer.props.insert(QStringLiteral("groundMarkerSize"), s.groundSize);
        layer.props.insert(QStringLiteral("groundMarkerFillColor"),
                           QVariant::fromValue(s.groundFillColor));
        layer.props.insert(QStringLiteral("groundMarkerOutlineColor"),
                           QVariant::fromValue(s.groundOutlineColor));
        layer.props.insert(QStringLiteral("groundMarkerOutlineWidth"), s.groundOutlineWidth);
        layer.props.insert(QStringLiteral("groundMarkerOpacity"), s.groundOpacity);
    }
    // T1 (owner 2026-12-10): the Storage Units' 3D body.
    if (c == SWMMModelLayer::CatStorage) {
        layer.props.insert(QStringLiteral("bodyScale"), s.bodyScale);
        layer.props.insert(QStringLiteral("bodyColor"), QVariant::fromValue(s.bodyColor));
    }
    // 3D globe viewer (2026-12-09): the Subcatchments' extrusion, lossless as the ground marker.
    if (c == SWMMModelLayer::CatSubcatchments) {
        layer.props.insert(QStringLiteral("extrusionEnabled"), s.extrusionEnabled);
        layer.props.insert(QStringLiteral("extrusionSource"), s.extrusionSource);
        layer.props.insert(QStringLiteral("extrusionAttribute"), s.extrusionAttribute);
        layer.props.insert(QStringLiteral("extrusionTransform"), s.extrusionTransform);
        layer.props.insert(QStringLiteral("extrusionMinMeters"), s.extrusionMinMeters);
        layer.props.insert(QStringLiteral("extrusionMaxMeters"), s.extrusionMaxMeters);
        layer.props.insert(QStringLiteral("extrusionFixedRange"), s.extrusionFixedRange);
        layer.props.insert(QStringLiteral("extrusionRangeMin"), s.extrusionRangeMin);
        layer.props.insert(QStringLiteral("extrusionRangeMax"), s.extrusionRangeMax);
    }
    style.layers.append(layer);
    return style;
}

// A symbol-layer prop color may be stored two ways depending on the editing
// path: the *SymbolStyleAdapter editors write a QColor variant; the
// struct-regen path (styleFromElementSymbol) writes a hex string. Read both.
// Tries `primary`, then optional `secondary`, key.
/**
 * @param[in] props Property bag accepting QColor variant or parseable color string.
 * @param[in] primary Required Latin-1 primary key.
 * @param[in] secondary Optional fallback key used when primary invalid.
 * @return First valid parsed color, otherwise invalid; no bag mutation.
 */
QColor propColor(const QVariantMap &props, const char *primary, const char *secondary = nullptr)
{
    auto parse = [](const QVariant &v) -> QColor {
        if (!v.isValid())
            return {};
        if (v.userType() == QMetaType::QColor)
            return v.value<QColor>();
        return QColor(v.toString()); // hex string e.g. "#ffrrggbb"
    };
    QColor c = parse(props.value(QLatin1String(primary)));
    if (c.isValid())
        return c;
    if (secondary)
        c = parse(props.value(QLatin1String(secondary)));
    return c;
}

// Shape may be stored as an int (adapter) or a token string (struct-regen).
// Returns -1 when absent / unreadable.
/**
 * @param[in] props Bag with optional shape integer, numeric string or named marker token.
 * @return Raw integer when integer/numeric text, otherwise markerShapeFromString result; minus one
 *   only absent value, so unsupported token can map to parser default.
 */
int propShape(const QVariantMap &props)
{
    const QVariant v = props.value(QStringLiteral("shape"));
    if (!v.isValid())
        return -1;
    if (v.userType() == QMetaType::Int)
        return v.toInt();
    const QString s = v.toString();
    bool ok = false;
    const int i = s.toInt(&ok);
    if (ok)
        return i; // numeric string
    return static_cast<int>(OpenSWMM::Render::markerShapeFromString(s));
}

// Inverse of styleFromElementSymbol — extract a legacy SWMMElementSymbol
// from a SingleSymbol renderer's SymbolStyle. Used to write through dialog
// edits to the legacy field so the existing bucketed paint loop reflects
// the change without a per-feature symbolFor() refactor.
/**
 * @param[in] style Value symbol; only first layer read.
 * @param[in] fallback Baseline fields retained for absent/invalid props.
 * @return Owned legacy symbol with present supported fields overlaid; empty style returns fallback.
 *   Line color/width remap to outline fields, arrowWidth absent retains fallback; numeric values
 *   not clamped.
 */
SWMMElementSymbol elementSymbolFromStyle(const SymbolStyle &style,
                                         const SWMMElementSymbol &fallback)
{
    SWMMElementSymbol out = fallback;
    if (style.layers.isEmpty())
        return out;
    const SymbolLayer &layer = style.layers.first();
    // Fill: adapter writes "fillColor"; struct-regen writes "color". Accept
    // either, preferring the adapter's key (it's the latest user edit).
    if (const QColor c = propColor(layer.props, "fillColor", "color"); c.isValid())
        out.fillColor = c;
    if (const QColor c = propColor(layer.props, "outlineColor"); c.isValid())
        out.outlineColor = c;
    if (layer.props.contains(QStringLiteral("outlineWidth")))
        out.outlineWidth = layer.props.value(QStringLiteral("outlineWidth")).toDouble();
    if (layer.props.contains(QStringLiteral("size")))
        out.size = layer.props.value(QStringLiteral("size")).toDouble();
    else if (layer.props.contains(QStringLiteral("width")))
        out.size = layer.props.value(QStringLiteral("width")).toDouble();
    if (const int sh = propShape(layer.props); sh >= 0)
        out.markerShape = static_cast<OpenSWMM::Render::MarkerShape>(sh);
    // M1 — inverse of the lossless write in styleFromElementSymbol: pull the
    // label + flow-arrow fields back so struct == style round-trips exactly.
    if (layer.props.contains(QStringLiteral("showLabel")))
        out.showLabel = layer.props.value(QStringLiteral("showLabel")).toBool();
    if (layer.props.contains(QStringLiteral("labelFont")))
        out.labelFont = layer.props.value(QStringLiteral("labelFont")).value<QFont>();
    if (const QColor c = propColor(layer.props, "labelColor"); c.isValid())
        out.labelColor = c;
    if (layer.props.contains(QStringLiteral("drawArrows")))
        out.showArrows = layer.props.value(QStringLiteral("drawArrows")).toBool();
    if (layer.props.contains(QStringLiteral("arrowLengthPx")))
        out.arrowSize = layer.props.value(QStringLiteral("arrowLengthPx")).toDouble();
    // Absent in projects written before the width became independent —
    // leave the struct default (1.2 x length) so they render unchanged.
    if (layer.props.contains(QStringLiteral("arrowWidthPx")))
        out.arrowWidth = layer.props.value(QStringLiteral("arrowWidthPx")).toDouble();
    if (const QColor c = propColor(layer.props, "arrowColor"); c.isValid())
        out.arrowColor = c;
    if (layer.props.contains(QStringLiteral("arrowOnlyWhenFlowPos")))
        out.arrowOnlyWhenFlowPos =
            layer.props.value(QStringLiteral("arrowOnlyWhenFlowPos")).toBool();
    // R39: absent in projects written before the ground marker: the fallback's (seeded) values.
    if (layer.props.contains(QStringLiteral("groundMarkerShown")))
        out.showGroundMarker = layer.props.value(QStringLiteral("groundMarkerShown")).toBool();
    if (layer.props.contains(QStringLiteral("groundMarker")))
        out.groundMarker = layer.props.value(QStringLiteral("groundMarker")).toInt() == 1
                               ? SWMMElementSymbol::GroundMarker::Glyph
                               : SWMMElementSymbol::GroundMarker::Ring;
    if (layer.props.contains(QStringLiteral("groundMarkerSize")))
        out.groundSize = layer.props.value(QStringLiteral("groundMarkerSize")).toDouble();
    if (const QColor c = propColor(layer.props, "groundMarkerFillColor"); c.isValid())
        out.groundFillColor = c;
    if (const QColor c = propColor(layer.props, "groundMarkerOutlineColor"); c.isValid())
        out.groundOutlineColor = c;
    if (layer.props.contains(QStringLiteral("groundMarkerOutlineWidth")))
        out.groundOutlineWidth =
            layer.props.value(QStringLiteral("groundMarkerOutlineWidth")).toDouble();
    if (layer.props.contains(QStringLiteral("groundMarkerOpacity")))
        out.groundOpacity = layer.props.value(QStringLiteral("groundMarkerOpacity")).toDouble();
    // T1: absent in projects written before the storage body: the fallback's (seeded) values.
    if (layer.props.contains(QStringLiteral("bodyScale")))
        out.bodyScale = std::max(1.0, layer.props.value(QStringLiteral("bodyScale")).toDouble());
    if (const QColor c = propColor(layer.props, "bodyColor"); c.isValid())
        out.bodyColor = c;
    // Absent in projects written before the extrusion: the fallback's (default) values.
    if (layer.props.contains(QStringLiteral("extrusionEnabled")))
        out.extrusionEnabled = layer.props.value(QStringLiteral("extrusionEnabled")).toBool();
    if (layer.props.contains(QStringLiteral("extrusionSource")))
        out.extrusionSource =
            layer.props.value(QStringLiteral("extrusionSource")).toInt() == 1 ? 1 : 0;
    if (layer.props.contains(QStringLiteral("extrusionAttribute")))
        out.extrusionAttribute = layer.props.value(QStringLiteral("extrusionAttribute")).toString();
    if (layer.props.contains(QStringLiteral("extrusionTransform"))) {
        const int transform = layer.props.value(QStringLiteral("extrusionTransform")).toInt();
        out.extrusionTransform = transform >= 0 && transform <= 2 ? transform : 0;
    }
    if (layer.props.contains(QStringLiteral("extrusionMinMeters")))
        out.extrusionMinMeters = layer.props.value(QStringLiteral("extrusionMinMeters")).toDouble();
    if (layer.props.contains(QStringLiteral("extrusionMaxMeters")))
        out.extrusionMaxMeters = layer.props.value(QStringLiteral("extrusionMaxMeters")).toDouble();
    if (layer.props.contains(QStringLiteral("extrusionFixedRange")))
        out.extrusionFixedRange = layer.props.value(QStringLiteral("extrusionFixedRange")).toBool();
    if (layer.props.contains(QStringLiteral("extrusionRangeMin")))
        out.extrusionRangeMin = layer.props.value(QStringLiteral("extrusionRangeMin")).toDouble();
    if (layer.props.contains(QStringLiteral("extrusionRangeMax")))
        out.extrusionRangeMax = layer.props.value(QStringLiteral("extrusionRangeMax")).toDouble();

    // P1 — line archetype override. The legacy painter draws links with the
    // *pen* (outlineColor / outlineWidth); LineSymbolStyleAdapter writes the
    // editable line color/width under "color"/"width". The generic reads
    // above put those into fillColor/size (unused by the line painter), so
    // remap them onto the pen here. This makes the canonical first write
    // correct for lines without relying on the secondary back-prop.
    if (layer.kind == SymbolLayerKind::SimpleLine || layer.kind == SymbolLayerKind::MarkerLine) {
        if (const QColor c = propColor(layer.props, "color"); c.isValid())
            out.outlineColor = c;
        if (layer.props.contains(QStringLiteral("width")))
            out.outlineWidth = layer.props.value(QStringLiteral("width")).toDouble();
    }
    return out;
}

/**
 * @param[in] s Legacy symbol copied to canonical style.
 * @param[in] c Spatial category selecting natural first-layer geometry.
 * @return Exclusive newly allocated SingleSymbol renderer; caller owns replacement/disposal. No
 *   engine/source access.
 */
std::unique_ptr<OpenSWMM::Render::SingleSymbolRenderer>
makeSingleSymbolRenderer(const SWMMElementSymbol &s, SWMMModelLayer::Category c)
{
    return std::make_unique<OpenSWMM::Render::SingleSymbolRenderer>(styleFromElementSymbol(s, c));
}

} // namespace

// ---------------------------------------------------------------------------
// Constructor / Destructor
// ---------------------------------------------------------------------------

SWMMModelLayer::SWMMModelLayer(const QString &modelFilePath, OpenSWMMVisWorkspace *parent)
    : OpenSWMMVisLayer(parent), m_modelFilePath(modelFilePath)
{
    setLayerType(OpenSWMMVisLayer::SWMMModelLayer);

    // Any CRS change after the load path's own resolution is an assignment
    // (CRS picker, Simulation Options, canvas reprojection, .oswp restore).
    // The load path overwrites the flag right after its own setSRS — see
    // crsAssigned().
    connect(this, &OpenSWMMVisLayer::srsChanged, this,
            [this](SpatialReferenceSystem *) { m_crsAssigned = true; });

    // Default symbology. Marker shape per kind matches the legacy
    // hardcoded dispatch in drawNodeGlyph() / appendNodeGlyphTriangles() so
    // first-open visuals don't change for users who never opened the
    // symbol dialog; the field is now editable so they can pick a
    // different shape going forward.
    using Marker = OpenSWMM::Render::MarkerShape;
    m_junctionSym.fillColor = QColor(0, 120, 255);
    m_junctionSym.size = 8.0;
    m_junctionSym.markerShape = Marker::Circle;
    // Virtual junctions: same category bucket and the same blue dot as a
    // regular junction — the distinguishing mark is a dotted ring drawn
    // around the dot with a small gap (see SWMMLayerItem / QSG renderer).
    m_virtualJunctionSym.fillColor = QColor(0, 120, 255);
    m_virtualJunctionSym.size = 8.0;
    m_virtualJunctionSym.markerShape = Marker::Circle;
    // Inlet junctions: a filled diamond (D-G7) so they read apart from both
    // the plain junction dot and the virtual junction's ringed dot. Tested
    // before the virtual override — an inlet junction is also virtual.
    m_inletJunctionSym.fillColor = QColor(0, 120, 255);
    m_inletJunctionSym.size = 9.0;
    m_inletJunctionSym.markerShape = Marker::Diamond;
    // Dashed host → capture-node connector (§3.2). fillColor is the line
    // color and outlineWidth the line width; no marker is drawn.
    m_inletConnectorSym.fillColor = QColor(0, 120, 255);
    m_inletConnectorSym.outlineColor = QColor(0, 120, 255);
    m_inletConnectorSym.outlineWidth = 1.5;
    m_outfallSym.fillColor = QColor(220, 0, 0); // red — outfalls stand out
    m_outfallSym.size = 12.5;                   // 1.25× the legacy 10 px triangle
    m_outfallSym.markerShape = Marker::EquilateralTriangle;
    m_storageSym.fillColor = QColor(180, 60, 200);
    m_storageSym.size = 12.0;
    m_storageSym.markerShape = Marker::Square;
    m_storageSym.bodyColor = m_storageSym.fillColor; // T1: its 3D body, styled apart from the glyph
    m_dividerSym.fillColor = Qt::green;
    m_dividerSym.size = 8.0;
    m_dividerSym.markerShape = Marker::Diamond;
    // 3D globe viewer R39: where a node meets the terrain, a ring in the type's color, its fill a
    // quarter of it. A virtual junction is a break point in a pipe, not a manhole: its glyph.
    for (SWMMElementSymbol *node : {&m_junctionSym, &m_virtualJunctionSym, &m_inletJunctionSym,
                                    &m_outfallSym, &m_storageSym, &m_dividerSym}) {
        node->groundOutlineColor = node->fillColor;
        node->groundFillColor = node->fillColor;
        node->groundFillColor.setAlpha(64);
    }
    m_virtualJunctionSym.groundMarker = SWMMElementSymbol::GroundMarker::Glyph;
    // Link kinds paint from the per-kind symbol's fillColor (line color) and
    // size (line width in px) — see linkPenForType() in swmmlayeritem.cpp and
    // the QSG link pass. The fill colors below already match the global
    // PreferencesManager link-pen defaults (kDefault*Color), and `size` is
    // seeded to the matching default pen widths, so first-open is pixel-
    // identical to the previous prefs-driven look; per-layer dialog edits then
    // diverge from the global defaults.
    m_conduitSym.fillColor = QColor(50, 50, 200);
    m_conduitSym.size = 1.0; // = kConduitPenDefault width
    m_conduitSym.outlineWidth = 1.5;
    m_pumpSym.fillColor = Qt::red;
    m_pumpSym.size = 3.0; // = kPumpPenDefault width
    m_pumpSym.outlineWidth = 2.0;
    m_orificeSym.fillColor = QColor(200, 150, 0);
    m_orificeSym.size = 2.5; // = kOrificePenDefault width
    m_weirSym.fillColor = QColor(0, 180, 100);
    m_weirSym.size = 2.5; // = kWeirPenDefault width
    m_subcatchSym.fillColor = QColor(180, 220, 180);
    m_subcatchSym.outlineColor = QColor(0, 60, 0); // dark forest green
    m_subcatchSym.outlineWidth = 1.5;
    m_gageSym.fillColor = Qt::cyan;
    m_gageSym.size = 10.0;
    m_gageSym.markerShape = Marker::Diamond; // matches legacy CPU dispatch

    auto *renderPrefs = PreferencesManager::instance();
    const std::array<QString, 4> linkTypes = {QStringLiteral("Conduit"), QStringLiteral("Pump"),
                                              QStringLiteral("Orifice"), QStringLiteral("Weir")};
    std::array<QPen, 4> inheritedPens;
    const std::array<SWMMElementSymbol *, 4> linkSymbols = {&m_conduitSym, &m_pumpSym,
                                                            &m_orificeSym, &m_weirSym};
    for (size_t i = 0; i < linkTypes.size(); ++i) {
        inheritedPens[i] = renderPrefs->linkPen(linkTypes[i]);
        linkSymbols[i]->fillColor = inheritedPens[i].color();
        linkSymbols[i]->size = inheritedPens[i].widthF();
    }
    connect(renderPrefs, &PreferencesManager::preferenceChanged, this,
            [this, renderPrefs, linkTypes, inheritedPens](const QString &group,
                                                          const QString &key) mutable {
                if (group != QStringLiteral("Rendering") ||
                    !key.startsWith(QStringLiteral("LinkPen/")))
                    return;
                for (size_t i = 0; i < linkTypes.size(); ++i) {
                    if (key != QStringLiteral("LinkPen/") + linkTypes[i])
                        continue;
                    const QPen next = renderPrefs->linkPen(linkTypes[i]);
                    const std::array<SWMMElementSymbol *, 4> symbols = {&m_conduitSym, &m_pumpSym,
                                                                        &m_orificeSym, &m_weirSym};
                    auto symbol = *symbols[i];
                    bool changed = false;
                    if (symbol.fillColor == inheritedPens[i].color()) {
                        symbol.fillColor = next.color();
                        changed = true;
                    }
                    if (qFuzzyCompare(symbol.size, inheritedPens[i].widthF())) {
                        symbol.size = next.widthF();
                        changed = true;
                    }
                    inheritedPens[i] = next;
                    if (!changed)
                        continue;
                    switch (i) {
                    case 0:
                        setConduitSymbol(symbol);
                        break;
                    case 1:
                        setPumpSymbol(symbol);
                        break;
                    case 2:
                        setOrificeSymbol(symbol);
                        break;
                    case 3:
                        setWeirSymbol(symbol);
                        break;
                    }
                }
            });

    // Feedback C14 — rain gage + subcatchment defaults come from Preferences
    // → Rendering → Network Symbols with the same "inherited" semantics as
    // the link pens above: a field still equal to the value it inherited
    // follows later preference edits; an explicitly customized one stays.
    {
        const QString gageKey = QStringLiteral("raingage");
        const QString subKey = QStringLiteral("subcatchment");
        m_gageSym.fillColor = renderPrefs->nodeBrush(gageKey).color();
        m_gageSym.outlineColor = renderPrefs->nodePen(gageKey).color();
        m_gageSym.outlineWidth = renderPrefs->nodePen(gageKey).widthF();
        m_gageSym.size = renderPrefs->nodeSize(gageKey);
        m_subcatchSym.fillColor = renderPrefs->nodeBrush(subKey).color();
        m_subcatchSym.outlineColor = renderPrefs->nodePen(subKey).color();
        m_subcatchSym.outlineWidth = renderPrefs->nodePen(subKey).widthF();
        connect(renderPrefs, &PreferencesManager::preferenceChanged, this,
                [this, renderPrefs, gageKey, subKey, inheritedGage = m_gageSym,
                 inheritedSub = m_subcatchSym](const QString &group, const QString &key) mutable {
                    if (group != QStringLiteral("Rendering"))
                        return;
                    if (key.endsWith(QStringLiteral("/RainGage"))) {
                        const QPen pen = renderPrefs->nodePen(gageKey);
                        const QBrush fill = renderPrefs->nodeBrush(gageKey);
                        const double size = renderPrefs->nodeSize(gageKey);
                        SWMMElementSymbol sym = m_gageSym;
                        bool changed = false;
                        if (sym.fillColor == inheritedGage.fillColor) {
                            sym.fillColor = fill.color();
                            changed = true;
                        }
                        if (sym.outlineColor == inheritedGage.outlineColor) {
                            sym.outlineColor = pen.color();
                            changed = true;
                        }
                        if (qFuzzyCompare(sym.outlineWidth, inheritedGage.outlineWidth)) {
                            sym.outlineWidth = pen.widthF();
                            changed = true;
                        }
                        if (qFuzzyCompare(sym.size, inheritedGage.size)) {
                            sym.size = size;
                            changed = true;
                        }
                        inheritedGage.fillColor = fill.color();
                        inheritedGage.outlineColor = pen.color();
                        inheritedGage.outlineWidth = pen.widthF();
                        inheritedGage.size = size;
                        if (changed)
                            setRainGageSymbol(sym);
                    } else if (key.endsWith(QStringLiteral("/Subcatchment"))) {
                        const QPen pen = renderPrefs->nodePen(subKey);
                        const QBrush fill = renderPrefs->nodeBrush(subKey);
                        SWMMElementSymbol sym = m_subcatchSym;
                        bool changed = false;
                        if (sym.fillColor == inheritedSub.fillColor) {
                            sym.fillColor = fill.color();
                            changed = true;
                        }
                        if (sym.outlineColor == inheritedSub.outlineColor) {
                            sym.outlineColor = pen.color();
                            changed = true;
                        }
                        if (qFuzzyCompare(sym.outlineWidth, inheritedSub.outlineWidth)) {
                            sym.outlineWidth = pen.widthF();
                            changed = true;
                        }
                        inheritedSub.fillColor = fill.color();
                        inheritedSub.outlineColor = pen.color();
                        inheritedSub.outlineWidth = pen.widthF();
                        if (changed)
                            setSubcatchmentSymbol(sym);
                    }
                });
    }

    // Slice BI Phase 8.13.6.5 — initialize renderer so renderer() never
    // returns nullptr. Placeholder SingleSymbolRenderer is unused by the
    // current paint loop (which still reads m_*Sym directly); the paint
    // refactor swaps in a MultiKindRenderer adapter and flips the path.
    m_renderer = std::make_unique<OpenSWMM::Render::SingleSymbolRenderer>();

    // Per-kind opacity defaults to fully opaque (1.0) for every category.
    for (qreal &o : m_categoryOpacity)
        o = 1.0;

    // Slice BI-MK.1 / BI-MK.LT (2026-05-24) — seed the 11 per-kind
    // renderers from the matching SWMMElementSymbol defaults above so
    // first-open visuals are identical to today's hardcoded glyphs.
    m_kindRenderers.resize(static_cast<size_t>(NumCategories));
    m_kindRenderers[CatJunctions] = makeSingleSymbolRenderer(m_junctionSym, CatJunctions);
    m_kindRenderers[CatOutfalls] = makeSingleSymbolRenderer(m_outfallSym, CatOutfalls);
    m_kindRenderers[CatStorage] = makeSingleSymbolRenderer(m_storageSym, CatStorage);
    m_kindRenderers[CatDividers] = makeSingleSymbolRenderer(m_dividerSym, CatDividers);
    m_kindRenderers[CatConduits] = makeSingleSymbolRenderer(m_conduitSym, CatConduits);
    m_kindRenderers[CatPumps] = makeSingleSymbolRenderer(m_pumpSym, CatPumps);
    m_kindRenderers[CatOrifices] = makeSingleSymbolRenderer(m_orificeSym, CatOrifices);
    m_kindRenderers[CatWeirs] = makeSingleSymbolRenderer(m_weirSym, CatWeirs);
    // Outlets have a real symbol channel (m_outletSym) since the
    // adapter-ownership follow-up — seed the struct, then the renderer from
    // it, exactly like every other kind. Values match the historical
    // renderer-only seed so first-open visuals are unchanged. NOTE: the
    // outlet link PEN stays prefs-driven (linkPenForType case 4) — this
    // struct feeds flow arrows, labels, the renderer and persistence.
    m_outletSym.fillColor = QColor(140, 100, 60);
    m_outletSym.outlineWidth = 1.5;

    // Flow-direction arrows are on out of the box for every LINK kind —
    // direction is the thing a drainage network is read for. Node and
    // polygon kinds keep the struct default (off); their painters ignore
    // the flag, but their editors would show it ticked.
    m_conduitSym.showArrows = true;
    m_pumpSym.showArrows = true;
    m_orificeSym.showArrows = true;
    m_weirSym.showArrows = true;
    m_outletSym.showArrows = true;
    m_kindRenderers[CatOutlets] = makeSingleSymbolRenderer(m_outletSym, CatOutlets);
    m_kindRenderers[CatSubcatchments] = makeSingleSymbolRenderer(m_subcatchSym, CatSubcatchments);
    m_kindRenderers[CatRainGages] = makeSingleSymbolRenderer(m_gageSym, CatRainGages);

    // Derived-style-cache invalidation channel. Self-connections so EVERY
    // emitter is covered (several paths emit modelEdited directly instead of
    // calling markEdited, and attribute edits emit only attributeChanged):
    // bump the edit epoch (label-text cache staleness) and re-derive any
    // graduated independent size-attribute value ranges from the edited data.
    // Coalesced through a zero-timeout singleShot so a bulk edit loop that
    // fires per-object signals costs one rebuild, not N.
    const auto schedule = [this]() {
        ++m_editRevision; // epoch must move immediately for cache checks
        if (m_derivedStyleCachesPending)
            return;
        m_derivedStyleCachesPending = true;
        QTimer::singleShot(0, this, [this]() {
            m_derivedStyleCachesPending = false;
            invalidateDerivedStyleCaches();
        });
    };
    connect(this, &SWMMModelLayer::modelEdited, this, schedule);
    connect(this, &SWMMModelLayer::attributeChanged, this,
            [schedule](const QString &) { schedule(); });

    // Inlet host → capture-node connector overlay: the geometry is derived
    // from node coordinates and the engine's usage rows, so ANY attribute or
    // geometry edit can invalidate it (a node move, a capture-node change, a
    // usage add/remove). Rebuilt lazily on the next paint.
    connect(this, &SWMMModelLayer::geometryChanged, this,
            [this]() { m_inletConnectorsDirty = true; });
    connect(this, &SWMMModelLayer::attributeChanged, this,
            [this](const QString &) { m_inletConnectorsDirty = true; });
    // applyNodeMove emits only repaintRequested + modelEdited (a coordinate
    // is not "geometry" in that signal's sense), and a moved node IS an
    // endpoint of every connector touching it — so listen to modelEdited too.
    connect(this, &SWMMModelLayer::modelEdited, this, [this]() { m_inletConnectorsDirty = true; });
}

void SWMMModelLayer::invalidateDerivedStyleCaches()
{
    // Re-evaluate feature styles after attribute edits, including User Flags.
    // Independent graduated size ranges are derived again; user-authored
    // classification breaks remain intact.
    for (int i = 0; i < NumCategories; ++i) {
        const auto c = static_cast<Category>(i);
        auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(kindRenderer(c));
        if (g && g->sizeAxisIndependent())
            g->setSizeValueRange(0.0, 0.0);
        rebuildKindFeatureColors(c);
    }
    emit repaintRequested();
}

SWMMModelLayer::~SWMMModelLayer()
{
    closeEngine();

    if (m_transform) {
        OGRCoordinateTransformation::DestroyCT(m_transform);
        m_transform = nullptr;
    }
    if (m_inverseTransform) {
        OGRCoordinateTransformation::DestroyCT(m_inverseTransform);
        m_inverseTransform = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Model file
// ---------------------------------------------------------------------------

QString SWMMModelLayer::modelFilePath() const
{
    // Return the absolute path so the Properties window shows the full
    // on-disk location regardless of how the path was supplied (relative
    // paths from the CLI, drag-and-drop, project file, etc.).
    return m_modelFilePath.isEmpty() ? m_modelFilePath
                                     : QFileInfo(m_modelFilePath).absoluteFilePath();
}

QString SWMMModelLayer::sourceDescription() const
{
    const QString p = modelFilePath();
    return p.isEmpty() ? tr("(no model file)") : p;
}

QVector<QPair<QString, QString>> SWMMModelLayer::extendedMetadata() const
{
    QVector<QPair<QString, QString>> md;

    // Network element counts — list only non-empty categories.
    const struct {
        const char *label;
        Category cat;
    } elems[] = {
        {QT_TR_NOOP("Junctions"), CatJunctions},   {QT_TR_NOOP("Outfalls"), CatOutfalls},
        {QT_TR_NOOP("Storage units"), CatStorage}, {QT_TR_NOOP("Dividers"), CatDividers},
        {QT_TR_NOOP("Conduits"), CatConduits},     {QT_TR_NOOP("Pumps"), CatPumps},
        {QT_TR_NOOP("Orifices"), CatOrifices},     {QT_TR_NOOP("Weirs"), CatWeirs},
        {QT_TR_NOOP("Outlets"), CatOutlets},       {QT_TR_NOOP("Subcatchments"), CatSubcatchments},
        {QT_TR_NOOP("Rain gages"), CatRainGages},
    };
    for (const auto &e : elems) {
        const int n = categoryCount(e.cat);
        if (n > 0)
            md.append({tr(e.label), QString::number(n)});
    }

    // Data-object counts — list only non-empty categories.
    const struct {
        const char *label;
        DataCategory cat;
    } objs[] = {
        {QT_TR_NOOP("Curves"), DataCurves},       {QT_TR_NOOP("Time series"), DataTimeSeries},
        {QT_TR_NOOP("Patterns"), DataPatterns},   {QT_TR_NOOP("Pollutants"), DataPollutants},
        {QT_TR_NOOP("Transects"), DataTransects}, {QT_TR_NOOP("Controls"), DataControls},
    };
    for (const auto &o : objs) {
        const int n = dataObjectCount(o.cat);
        if (n > 0)
            md.append({tr(o.label), QString::number(n)});
    }

    return md;
}

void SWMMModelLayer::setModelFilePath(const QString &path)
{
    if (m_modelFilePath != path) {
        m_modelFilePath = path;
        emit modelFilePathChanged(path);
    }
}

SWMM_Engine SWMMModelLayer::engine() const
{
    return m_engine;
}

void SWMMModelLayer::closeEngine()
{
    if (m_engine) {
        emit engineAboutToClose();
        m_tsRegistryEngineHandle = nullptr;
        swmm_engine_close(m_engine);
        swmm_engine_destroy(m_engine);
        m_engine = nullptr;
    }
    m_nodes.clear();
    m_links.clear();
    m_catchments.clear();
    m_gages.clear();
    // Drop any per-object hides so opening a different model doesn't
    // accidentally hide a similarly-named object from the new project.
    m_hiddenObjects.clear();
    m_hiddenKindMask.clear();
    // Likewise drop the prior model's selection — a similarly-named
    // object in a different project has no business inheriting a
    // selection state from the model that used to be open. Cleared
    // directly (not via clearSelection()/setSelectedElements()) to match
    // the hidden-state clearing just above: no signal emission here, the
    // caller (loadModel()/adoptOpenEngine()) drives repaint/selection
    // notifications once the new model is actually in place.
    m_selectedElements.clear();
    m_selectedNames.clear();
    m_selectedKindMask.clear();
    // Per-category caches (populated in buildGeometryCache).
    for (auto &b : m_nodesByType)
        b.clear();
    for (auto &b : m_linksByType)
        b.clear();
    for (int &c : m_hiddenCountByCategory)
        c = 0;
    m_objectLocation.clear();
    m_kdTrees.reset();
    m_kdDirty = false; // no data to index — nothing to rebuild
    m_linkBboxes.clear();
    m_catchBboxes.clear();
    m_needsRebuild = true;
}

// Scan the [MAP] section of an .inp for the "Units" keyword.
// Returns "FEET", "METERS", "DEGREES", etc. (uppercased), or empty string if absent.
/**
 * @param[in] inpPath Readable INP filename, opened as UTF-8 text.
 * @return Uppercased second whitespace token after first MAP-section UNITS keyword, empty if
 *   absent/open failure. Ignores blank/semicolon-comment rows, compares section/key
 *   case-insensitively, performs no semantic unit validation.
 */
static QString readMapUnitsFromInp(const QString &inpPath)
{
    QFile f(inpPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    bool inMap = false;
    static const QRegularExpression ws(QStringLiteral("\\s+"));
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.startsWith('[')) {
            inMap = (line.compare(QStringLiteral("[MAP]"), Qt::CaseInsensitive) == 0);
            continue;
        }
        if (!inMap || line.startsWith(';') || line.isEmpty())
            continue;
        const QStringList tok = line.split(ws, Qt::SkipEmptyParts);
        if (tok.size() >= 2 && tok[0].compare(QStringLiteral("UNITS"), Qt::CaseInsensitive) == 0)
            return tok[1].toUpper();
    }
    return {};
}

bool SWMMModelLayer::loadModel(QList<QString> &warnings, QList<QString> &errors)
{
    closeEngine();

    QString detail;
    qint64 openMs = 0;
    SWMM_Engine eng = openEngineForPath(m_modelFilePath, &detail, &openMs);
    if (!eng) {
        errors.append(detail);
        return false;
    }
    // Same two-step the async path uses (buildFromEngine + adoptOpenEngine),
    // run inline here so the synchronous result is identical.
    qint64 soaMs = 0, geomMs = 0;
    buildFromEngine(eng, &soaMs, &geomMs);
    return adoptOpenEngine(eng, warnings, errors, openMs, soaMs, geomMs);
}

SWMM_Engine SWMMModelLayer::openEngineForPath(const QString &path, QString *errorDetail,
                                              qint64 *openMs)
{
    auto fail = [errorDetail](const QString &msg) -> SWMM_Engine {
        if (errorDetail)
            *errorDetail = msg;
        return nullptr;
    };

    if (path.isEmpty())
        return fail(QStringLiteral("No model file path specified."));

    if (!QFileInfo::exists(path))
        return fail(QStringLiteral("Model file not found: %1").arg(path));

    QElapsedTimer timer;
    timer.start();

    // Lenient engine open accepts malformed rows for editing, but binary
    // damage must not become garbled object IDs in the GUI's name pickers.
    if (QFileInfo(path).suffix().compare(QStringLiteral("inp"), Qt::CaseInsensitive) == 0) {
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly))
            return fail(
                QStringLiteral("Cannot read model file: %1\n%2").arg(path, input.errorString()));
        qint64 line = 1;
        while (!input.atEnd()) {
            const QByteArray chunk = input.read(1024 * 1024);
            if (input.error() != QFileDevice::NoError)
                return fail(QStringLiteral("Cannot read model file: %1\n%2")
                                .arg(path, input.errorString()));
            const auto invalid = std::find_if(chunk.cbegin(), chunk.cend(), [](unsigned char byte) {
                return (byte < 0x20 && byte != '\t' && byte != '\n' && byte != '\r' &&
                        byte != '\v' && byte != '\f') ||
                       byte == 0x7f;
            });
            if (invalid != chunk.cend()) {
                line += std::count(chunk.cbegin(), invalid, '\n');
                const QString byte = *invalid == '\0'
                                         ? QStringLiteral("NUL byte")
                                         : QStringLiteral("Control byte 0x%1")
                                               .arg(uchar(*invalid), 2, 16, QLatin1Char('0'));
                return fail(
                    QStringLiteral("Cannot open INP text: %1\n"
                                   "%2 at line %3. The file may be damaged or use an unsupported "
                                   "text encoding. Check the encoding or restore an intact copy; "
                                   "do not save over the original.")
                        .arg(path, byte)
                        .arg(line));
            }
            line += chunk.count('\n');
        }
    }

    // Open model (read-only: pass empty strings for rpt/out)
    SWMM_Engine eng = swmm_engine_create();
    if (!eng)
        return fail(QStringLiteral("Failed to create SWMM engine."));

    QByteArray inpPath = path.toUtf8();
    // Load as much of the model as feasible for editing: permissive open keeps
    // all parsed objects and leaves the engine OPENED even when there are
    // post-parse validation errors (undefined objects, missing curves, ...),
    // instead of discarding everything. The errors are still recorded and are
    // surfaced as diagnostics after the read-back (see adoptOpenEngine). A hard
    // reader failure (unreadable/corrupt file) still returns non-zero and aborts.
    // Running a model uses a fresh, strict open (SimulationRunner), so this does
    // not weaken run-time validation.
    swmm_engine_set_lenient_open(eng, 1);
    // The engine defaults to its INP reader; GeoPackage and HDF5 models must
    // explicitly select their built-in plugin, including on the async open path.
    const char *inputPlugin = openswmmvis::engineInputPluginFor(path);
    const int openRc = swmm_engine_open(eng, inpPath.constData(), "", "", inputPlugin);
    if (openRc != 0) {
        // Surface the engine's real diagnostic (e.g. the offending section
        // and line) instead of a generic failure — otherwise a parse error
        // looks identical to a missing file and needs a CLI repro to debug.
        //
        // Prefer the detailed last-error string the engine recorded during
        // open() (e.g. "[2D] [2D_BOUNDARY_CONDITIONS] invalid TRI index —
        // line: ...").  swmm_error_message(openRc) is only the generic
        // category for the numeric code, and that code is unreliable: 2D
        // section parse failures return code 1, which swmm_error_message maps
        // to "Out of memory" — turning a parse error into a bogus OOM report.
        // Grab the detail BEFORE swmm_engine_destroy() frees the engine.
        QString detail = QString::fromUtf8(swmm_get_last_error_msg(eng)).trimmed();
        if (detail.isEmpty())
            detail = QString::fromUtf8(swmm_error_message(openRc)).trimmed();
        // close() before destroy: the C++ destructor only closes a RUNNING /
        // ENDED engine, so a failed open skipped the IO-thread stop, file
        // closes and plugin unload — repeatable while iterating on a bad deck.
        swmm_engine_close(eng);
        swmm_engine_destroy(eng);
        return fail(
            detail.isEmpty()
                ? QStringLiteral("Failed to open model (error %1): %2").arg(openRc).arg(path)
                : QStringLiteral("Failed to open model: %1\n%2").arg(path, detail));
    }

    // The parser reverses adverse-slope conduits in place (From/To, offsets,
    // losses, InitFlow sign) for DYNWAVE/FV routing. That is a solver
    // convention, not an edit: the user must see and save the orientation they
    // authored — legacy SWMM-GUI never shows the reversal because it saves its
    // own object model. Runs use a separate strict open (SimulationRunner), so
    // restoring the edit context does not affect hydraulics.
    swmm_links_restore_authored_orientation(eng, nullptr);

    if (openMs)
        *openMs = timer.elapsed();
    return eng;
}

SWMM_Engine SWMMModelLayer::createBlankEngine(const NewProjectSpec &spec, QString *errorDetail)
{
    SWMM_Engine eng = swmm_engine_new();
    if (!eng) {
        if (errorDetail)
            *errorDetail = QStringLiteral("Failed to create a blank SWMM engine.");
        return nullptr;
    }

    QStringList failures;
    const auto set = [&](const char *key, const QString &value) {
        const QByteArray v = value.toUtf8();
        if (swmm_options_set(eng, key, v.constData()) != 0)
            failures.append(QStringLiteral("%1 = %2").arg(QString::fromLatin1(key), value));
    };
    const auto yn = [](bool v) { return v ? QStringLiteral("YES") : QStringLiteral("NO"); };

    {
        const QByteArray title = spec.name.toUtf8();
        swmm_title_set(eng, title.constData());
    }

    // The option sequence below is the in-memory form of the retired
    // synthesizeBlankInp() [OPTIONS] table — same keys, same value grammar
    // (steps as plain seconds; SYS/LAT_FLOW_TOL in percent, symmetric with
    // the C API on both get and set).
    const PreferencesManager::SimulationDefaults &d = spec.sim;
    const double variableStep = d.variableStepOn ? d.variableStepFactor : 0.0;

    set("FLOW_UNITS", d.flowUnits);
    set("INFILTRATION", d.infiltrationModel);
    set("FLOW_ROUTING", d.flowRouting);
    set("LINK_OFFSETS", QStringLiteral("DEPTH"));
    set("MIN_SLOPE", QString::number(d.minSlopePct, 'g', 6));
    set("ALLOW_PONDING", yn(d.allowPonding));
    set("SKIP_STEADY_STATE", yn(d.skipSteadyState));

    const QString startDate = spec.startDateTime.toString(QStringLiteral("MM/dd/yyyy"));
    const QString startTime = spec.startDateTime.toString(QStringLiteral("HH:mm:ss"));
    set("START_DATE", startDate);
    set("START_TIME", startTime);
    set("END_DATE", spec.endDateTime.toString(QStringLiteral("MM/dd/yyyy")));
    set("END_TIME", spec.endDateTime.toString(QStringLiteral("HH:mm:ss")));
    set("REPORT_START_DATE", startDate);
    set("REPORT_START_TIME", startTime);
    set("SWEEP_START", d.sweepStart);
    set("SWEEP_END", d.sweepEnd);
    set("DRY_DAYS", QString::number(d.dryDays, 'g', 6));
    set("REPORT_STEP", QString::number(d.reportStepSec));
    set("WET_STEP", QString::number(d.wetStepSec));
    set("DRY_STEP", QString::number(d.dryStepSec));
    set("ROUTING_STEP", QString::number(d.routingStepSec, 'g', 6));
    set("RULE_STEP", QString::number(d.ruleStepSec));

    set("IGNORE_RAINFALL", yn(d.ignoreRainfall));
    set("IGNORE_SNOWMELT", yn(d.ignoreSnowmelt));
    set("IGNORE_GROUNDWATER", yn(d.ignoreGroundwater));
    set("IGNORE_RDII", yn(d.ignoreRdii));
    set("IGNORE_QUALITY", yn(d.ignoreQuality));
    set("IGNORE_ROUTING", yn(d.ignoreRouting));

    set("INERTIAL_DAMPING", d.inertialDamping);
    set("NORMAL_FLOW_LIMITED", d.normalFlowLimited);
    set("FORCE_MAIN_EQUATION", d.forceMainEquation);
    set("SURCHARGE_METHOD", d.surchargeMethod);
    set("VARIABLE_STEP", QString::number(variableStep, 'g', 6));
    set("LENGTHENING_STEP", QString::number(d.lengtheningStepSec, 'g', 6));
    set("MINIMUM_STEP", QString::number(d.minRoutingStepSec, 'g', 6));
    set("MAX_TRIALS", QString::number(d.maxTrials));
    set("HEAD_TOLERANCE", QString::number(d.headTolerance, 'g', 6));
    set("SYS_FLOW_TOL", QString::number(d.sysFlowTolPct, 'g', 6));
    set("LAT_FLOW_TOL", QString::number(d.latFlowTolPct, 'g', 6));
    set("THREADS", QString::number(d.threads));

    set("RPT_INPUT", QStringLiteral("NO"));
    set("RPT_CONTROLS", QStringLiteral("NO"));
    set("RPT_SUBCATCHMENTS", QStringLiteral("ALL"));
    set("RPT_NODES", QStringLiteral("ALL"));
    set("RPT_LINKS", QStringLiteral("ALL"));

    if (spec.forNewEngine) {
#ifdef OPENSWMM_HAS_2D
        if (swmm_options_set_ext(eng, "BACKEND", "CPU") != 0)
            failures.append(QStringLiteral("BACKEND = CPU"));
#endif
        set("NODE_CONTINUITY", d.nodeContinuity);
        set("ANDERSON_ACCEL", yn(d.andersonAccel));
        // Unsteady friction (engine issue #156; GUI issue #10). Seeded only
        // when the preference departs from the engine default (NONE) so a
        // 6.x engine predating the #156 surface can still create blank
        // projects — set() failures are fatal here, unlike the 2D block.
        if (d.unsteadyFriction != QLatin1String("NONE")) {
            set("UNSTEADY_FRICTION", d.unsteadyFriction);
            set("UF_K3", QString::number(d.ufK3, 'g', 6));
        }
        // Same rule for XSECT_GEOMETRY (GUI issue #15): LEGACY is the engine default.
        if (d.xsectGeometry != QLatin1String("LEGACY"))
            set("XSECT_GEOMETRY", d.xsectGeometry);
    }

    // [2D_OPTIONS] seed — warn-don't-fail: an engine built without the 2D
    // module parks unknown ext keys instead of erroring, and a refusal
    // here must not kill project creation.
    if (spec.forNewEngine && d.module2DEnabled) {
        const PreferencesManager::TwoDDefaults &t = spec.twoD;
        const auto set2d = [&](const char *key, const QString &value) {
            const QByteArray v = value.toUtf8();
            if (swmm_options_set_ext(eng, key, v.constData()) != 0)
                qWarning() << "[SWMMModelLayer] blank-engine 2D option refused:" << key << value;
        };
        set2d("MAX_TIMESTEP", QString::number(t.maxTimestepSec, 'g', 8));
        set2d("THETA", QString::number(t.theta, 'g', 6));
        set2d("CFL_NUMBER", QString::number(t.cflNumber, 'g', 6));
        set2d("LTS_TIERS", QString::number(t.ltsTiers));
        set2d("H_MOVE", QString::number(t.hMove, 'g', 6));
        set2d("FROUDE_MAX", QString::number(t.froudeMax, 'g', 6));
        set2d("ADVECTION", yn(t.advection));
        set2d("DRY_DEPTH", QString::number(t.dryDepth, 'g', 8));
        set2d("LIMITER_EPSILON", QString::number(t.limiterEpsilon, 'g', 8));
        set2d("FLUX_DH_EPS", QString::number(t.fluxDhEps, 'g', 8));
        set2d("CELL_CLOSURE", t.cellClosure);
        set2d("FACE_RECONSTRUCTION", t.faceReconstruction);
        set2d("VFR_MIN_WET_FRAC", QString::number(t.vfrMinWetFrac, 'g', 6));
        set2d("COUPLING_CD", QString::number(t.couplingCd, 'f', 4));
        set2d("COUPLING_SYNC", QString::number(t.couplingSync, 'g', 6));
        set2d("COUPLING_AREA",
              t.couplingAreaAuto ? QStringLiteral("AUTO") : QStringLiteral("DEFAULT"));
        set2d("COUPLING_LAW", t.couplingLaw);
        set2d("COUPLING_HEAD", t.couplingHead);
        set2d("COUPLING_POND_MODE", t.couplingPondMode);
        set2d("RAINFALL_MODE", t.rainfallMode);
        set2d("REPORT_2D", yn(t.report2D));
    }

    // NOTE: [MAP] UNITS has no C-API setter — the CRS derivation in
    // adoptOpenEngine covers the in-session behavior, and the .oswp
    // sidecar written on first Save As preserves the CRS across reopen.

    if (!failures.isEmpty()) {
        if (errorDetail)
            *errorDetail = QStringLiteral("Blank project defaults were refused by the "
                                          "engine: %1")
                               .arg(failures.join(QStringLiteral("; ")));
        swmm_engine_close(eng); // see the failed-open path above
        swmm_engine_destroy(eng);
        return nullptr;
    }
    // Deliberately NOT calling swmm_finalize_model: validation requires at
    // least one node + outfall, which a blank project has not got. The
    // engine stays in BUILDING state; every property setter and
    // swmm_model_write accept that.
    return eng;
}

bool SWMMModelLayer::adoptNewEngine(const NewProjectSpec &spec, QList<QString> &warnings,
                                    QList<QString> &errors)
{
    closeEngine();

    QString detail;
    SWMM_Engine eng = createBlankEngine(spec, &detail);
    if (!eng) {
        errors.append(detail);
        return false;
    }
    // A blank engine builds in microseconds — run the loadModel two-step
    // inline on the GUI thread; no worker hop, no I/O.
    qint64 soaMs = 0, geomMs = 0;
    buildFromEngine(eng, &soaMs, &geomMs);
    return adoptOpenEngine(eng, warnings, errors, 0, soaMs, geomMs);
}

void SWMMModelLayer::buildFromEngine(SWMM_Engine engine, qint64 *soaMsOut, qint64 *geomMsOut)
{
    // Worker-thread half of a model open — pure data (see header). Reads
    // `engine` directly (NOT m_engine, which adoptOpenEngine assigns) and
    // writes plain member arrays; no signals / QObject creation / singletons.
    QElapsedTimer loadTimer;
    loadTimer.start();
    // Phase-0 sub-splits: cumulative loadTimer readings after each SoA section.
    qint64 soaNodes = 0, soaLinks = 0, soaCatch = 0;

    m_tablePartitionDirty = true;

    // ---- Nodes ----
    int nodeCount = swmm_node_count(engine);
    m_nodes.reserve(nodeCount);
    for (int i = 0; i < nodeCount; ++i)
        m_nodes.append(nodeGeomFromEngine(engine, i));

    soaNodes = loadTimer.elapsed();

    // ---- Links ----
    // m_links[i].vertices holds ONLY interior (bend) points.
    // The from/to node endpoint positions are looked up dynamically from
    // m_nodes[] via fromNodeIdx / toNodeIdx so that moving a node
    // automatically affects all attached links without patching vertex arrays.
    int linkCount = swmm_link_count(engine);
    m_links.reserve(linkCount);
    for (int i = 0; i < linkCount; ++i)
        m_links.append(linkGeomFromEngine(engine, i));

    soaLinks = loadTimer.elapsed();

    // ---- Subcatchments ----
    int catchCount = swmm_subcatch_count(engine);
    m_catchments.reserve(catchCount);
    for (int i = 0; i < catchCount; ++i)
        m_catchments.append(catchGeomFromEngine(engine, i));

    soaCatch = loadTimer.elapsed();

    // ---- Rain gages ----
    int gageCount = swmm_gage_count(engine);
    m_gages.reserve(gageCount);
    for (int i = 0; i < gageCount; ++i) {
        NodeGeom g;
        g.name = QString::fromUtf8(swmm_gage_id(engine, i));
        g.nodeType = 0;
        g.objectType = 1;
        double x = 0, y = 0;
        swmm_spatial_get_gage_coord(engine, i, &x, &y);
        g.x = x;
        g.y = y;
        m_gages.append(g);
    }

    // If a rain gage has no [SYMBOLS] coordinate it arrives as (0,0).
    // Reposition such gages to the centroid of the model's renderable
    // features so they don't stack at the origin.
    {
        double sx = 0.0;
        double sy = 0.0;
        std::size_t n = 0;

        auto acc = [&](double x, double y) {
            sx += x;
            sy += y;
            ++n;
        };

        for (const NodeGeom &node : m_nodes)
            acc(node.x, node.y);

        for (const LinkGeom &link : m_links)
            for (const QPointF &v : link.vertices)
                acc(v.x(), v.y());

        for (const CatchGeom &catchment : m_catchments)
            for (const QPointF &v : catchment.vertices)
                acc(v.x(), v.y());

        if (n > 0) {
            const double cx = sx / static_cast<double>(n);
            const double cy = sy / static_cast<double>(n);
            for (NodeGeom &g : m_gages) {
                if (qFuzzyIsNull(g.x) && qFuzzyIsNull(g.y)) {
                    g.x = cx;
                    g.y = cy;
                }
            }
        }
    }

    const qint64 msParse = loadTimer.elapsed(); // node/link/catch/gage SoA copy
    if (soaMsOut)
        *soaMsOut = msParse;
    qCInfo(lcLoadModel).noquote() << QStringLiteral(
                                         "SoA copy (ms): nodes=%1 links=%2 subcatch=%3 gages=%4 "
                                         "| counts n=%5 l=%6 s=%7 g=%8")
                                         .arg(soaNodes)
                                         .arg(soaLinks - soaNodes)
                                         .arg(soaCatch - soaLinks)
                                         .arg(msParse - soaCatch)
                                         .arg(m_nodes.size())
                                         .arg(m_links.size())
                                         .arg(m_catchments.size())
                                         .arg(m_gages.size());

    buildGeometryCache();
    if (geomMsOut)
        *geomMsOut = loadTimer.elapsed() - msParse; // geometry cache
    m_needsRebuild = true;
}

bool SWMMModelLayer::adoptOpenEngine(SWMM_Engine engine, QList<QString> &warnings,
                                     QList<QString> &errors, qint64 openMs, qint64 soaMs,
                                     qint64 geomMs)
{
    Q_UNUSED(errors);
    // Surface any diagnostics the engine accumulated during a permissive open
    // (undefined objects, missing curves, step-clamp/geometry warnings) so the
    // user sees what is wrong with the model even though it loaded. These are
    // routed as warnings (non-blocking) — the model is still usable for editing
    // and the messages appear in the log panel. Fixing them and re-running does
    // a fresh strict open that re-validates.
    const int nErr = swmm_get_error_count(engine);
    for (int i = 0; i < nErr; ++i)
        warnings.append(QString::fromUtf8(swmm_get_error_at(engine, i)).trimmed());
    const int nWarn = swmm_get_warning_count(engine);
    for (int i = 0; i < nWarn; ++i)
        warnings.append(QString::fromUtf8(swmm_get_warning_at(engine, i)).trimmed());

    if (m_engine && m_engine != engine)
        closeEngine();

    QFileInfo fi(m_modelFilePath);
    const qint64 msOpen = (openMs >= 0) ? openMs : 0;

    m_engine = engine;

    // Leave the engine in OPENED state at load time so that property
    // setters (CHECK_GEOMETRY only allows BUILDING/OPENED) succeed on
    // user edits in the Attribute Table + Property Browser.  The
    // simulation runner calls swmm_engine_initialize itself before
    // running — see src/simulation/simulationrunner.cpp:198 — so
    // skipping it here doesn't affect run behavior.

    QElapsedTimer crsTimer;
    crsTimer.start();

    // Sync this project's flow units from the loaded model. The facade would
    // write them into whichever project is active, which may be another one.
    (m_units ? m_units.data() : UnitSystem::instance())->syncFromEngine(m_engine);

    // The SoA arrays + geometry caches were populated by buildFromEngine()
    // (on the worker thread for the async open path). Here we do only the
    // GUI-affine finalization: engine adoption, unit sync, CRS resolution
    // (creates SpatialReferenceSystem QObjects), and the load signals.

    // ---- CRS ----
    // Resolution order:
    //   1. CRS stored in the .inp (via swmm_get_crs) — preferred.
    //   2a. LocalAuto mode (default): auto-generate a local CRS from the
    //       [MAP] Units field — gives a correct unit (ft/m) without
    //       requiring a geographic CRS or user prompt.
    //   2b. EPSG mode: user-configured authority/code (legacy behavior).
    //   3. Untitled local SRS — triggers the CRS picker in the project
    //      window (truly unknown, no [MAP] Units either).
    {
        SpatialReferenceSystem *layerSRS = nullptr;
        char crsBuf[512] = {};
        if (swmm_get_crs(m_engine, crsBuf, sizeof(crsBuf)) == 0 && crsBuf[0] != '\0')
            layerSRS = SpatialReferenceSystem::fromWktOrProj(QString::fromUtf8(crsBuf), this);
        const bool crsFromInp = layerSRS != nullptr;

        if (!layerSRS) {
            auto *prefs = PreferencesManager::instance();
            if (prefs->defaultCrsMode() == QStringLiteral("LocalAuto")) {
                QString mapUnits;
                const bool inpText = QFileInfo(m_modelFilePath)
                                         .suffix()
                                         .compare(QStringLiteral("inp"), Qt::CaseInsensitive) == 0;
                if (inpText) {
                    // Perf-plan Phase 0: this is a GUI-thread re-read of the
                    // whole .inp (second read of the open) — time it.
                    QElapsedTimer inpScanTimer;
                    inpScanTimer.start();
                    mapUnits = readMapUnitsFromInp(m_modelFilePath);
                    qCInfo(lcLoadModel) << "crs_inp_scan" << inpScanTimer.elapsed() << "ms";
                } else if (!m_modelFilePath.isEmpty()) {
                    // A GeoPackage or HDF5 model is not text to scan: the
                    // engine read its [MAP] units. Without them it fell
                    // through to the EPSG preference (EPSG:4326), which local
                    // coordinates are not.
                    char units[32] = {};
                    if (swmm_spatial_get_map_units(m_engine, units, int(sizeof units)) == SWMM_OK)
                        mapUnits = QString::fromUtf8(units).trimmed().toUpper();
                }
                // No [MAP] units to read: a new project with no file yet, or
                // a model that leaves the section out (a deck that holds only
                // a 2D mesh, for one). Derive them from the engine's flow
                // units, the same ft/m rule the synthetic [MAP] UNITS line
                // used. That keeps the SRS a concrete "Local (ft)"/"Local (m)",
                // so finishModelLoad never opens the CRS picker for File → New,
                // and local coordinates are not taken for degrees by the EPSG
                // preference below (EPSG:4326 by default).
                if (mapUnits.isEmpty()) {
                    char fu[16] = {};
                    swmm_options_get(m_engine, "FLOW_UNITS", fu, sizeof(fu));
                    const QString flow = QString::fromUtf8(fu).trimmed().toUpper();
                    const bool si = flow == QStringLiteral("CMS") ||
                                    flow == QStringLiteral("LPS") || flow == QStringLiteral("MLD");
                    mapUnits = si ? QStringLiteral("METERS") : QStringLiteral("FEET");
                }
                // "DEGREES" → geographic model, fall through to EPSG preference.
                if (!mapUnits.isEmpty() && mapUnits != QStringLiteral("DEGREES"))
                    layerSRS = SpatialReferenceSystem::localFromMapUnits(mapUnits, this);
            }
            if (!layerSRS)
                layerSRS = SpatialReferenceSystem::fromAuthCode(prefs->defaultCrsAuthority(),
                                                                prefs->defaultCrsCode(), this);
        }
        if (!layerSRS)
            layerSRS = SpatialReferenceSystem::untitled(this);
        setSRS(layerSRS, true);
        // setSRS's srsChanged marked this an assignment; it is one only when
        // the .inp itself carried the CRS. A [MAP]-derived or preferences
        // default is not written back on save (crsAssigned()).
        m_crsAssigned = crsFromInp;
    }

    const qint64 msCrs = crsTimer.elapsed(); // CRS resolve + PROJ init

    m_needsRebuild = true;
    emit repaintRequested(); // ensure canvas redraws after geometry is ready

    // Surface object counts + per-phase timing through the opt-in load
    // category (openswmm.load.model). The user-facing "Opened <path> …"
    // summary is emitted once by the GUI orchestration layer
    // (SWMMVis::finalizeSingleINPOpen); keeping these here as developer
    // telemetry avoids duplicating them as mis-typed "Warning" rows in the
    // Message Log.
    const QString counts =
        QStringLiteral("[SWMMModelLayer] %1: nodes=%2 links=%3 subcatchments=%4 gages=%5 "
                       "extent valid=%6")
            .arg(fi.fileName())
            .arg(m_nodes.size())
            .arg(m_links.size())
            .arg(m_catchments.size())
            .arg(m_gages.size())
            .arg(extent().isValid() ? "yes" : "no");
    qCInfo(lcLoadModel).noquote() << counts;

    const QString timing =
        QStringLiteral("[SWMMModelLayer] %1 load timing (ms): engine_open=%2 soa_copy=%3 "
                       "crs_init=%4 geometry_cache=%5 total=%6")
            .arg(fi.fileName())
            .arg(msOpen)
            .arg(soaMs)
            .arg(msCrs)
            .arg(geomMs)
            .arg(msOpen + soaMs + msCrs + geomMs);
    qCInfo(lcLoadModel).noquote() << timing;

    // Pathless (in-memory new project): keep the ctor's "Untitled" name —
    // an empty baseName would blank the Layers-panel row.
    if (!m_modelFilePath.isEmpty())
        setName(fi.baseName());
    emit modelFilePathChanged(m_modelFilePath);
    emit modelLoaded();
    return true;
}

void SWMMModelLayer::rebuildFromEngine()
{
    if (!m_engine)
        return;
    (m_units ? m_units.data() : UnitSystem::instance())->syncFromEngine(m_engine);
    char crs[512]{};
    if (swmm_get_crs(m_engine, crs, sizeof(crs)) == SWMM_OK && crs[0]) {
        if (auto *updated = SpatialReferenceSystem::fromWktOrProj(QString::fromUtf8(crs), this)) {
            if (!srs() || srs()->toWkt() != updated->toWkt())
                setSRS(updated, true);
            else
                delete updated;
        }
    }
    m_nodes.clear();
    m_links.clear();
    m_catchments.clear();
    m_gages.clear();
    buildFromEngine(m_engine);
    m_needsRebuild = true;
    emit geometryChanged();
    emit attributeChanged(QString());
    emit modelEdited();
    emit repaintRequested();
}

void SWMMModelLayer::replaceEngineForEdit(SWMM_Engine engine)
{
    if (!engine || engine == m_engine)
        return;
    const auto selection = m_selectedElements;
    const auto hidden = m_hiddenObjects;
    const auto hiddenKinds = m_hiddenKindMask;
    closeEngine();
    m_engine = engine;
    m_hiddenObjects = hidden;
    m_hiddenKindMask = hiddenKinds;
    rebuildFromEngine();
    setSelectedElements(selection);
}

// ---------------------------------------------------------------------------
// Element visibility toggles
// ---------------------------------------------------------------------------

bool SWMMModelLayer::showNodes() const
{
    return m_showNodes;
}
bool SWMMModelLayer::showLinks() const
{
    return m_showLinks;
}
bool SWMMModelLayer::showSubcatchments() const
{
    return m_showSubcatchments;
}
bool SWMMModelLayer::showRainGages() const
{
    return m_showRainGages;
}
bool SWMMModelLayer::showLabels() const
{
    return m_showLabels;
}

void SWMMModelLayer::setShowNodes(bool show)
{
    if (m_showNodes != show) {
        m_showNodes = show;
        m_needsRebuild = true;
        emit showNodesChanged(show);
        emit presentationChanged();
        emit repaintRequested();
    }
}
void SWMMModelLayer::setShowLinks(bool show)
{
    if (m_showLinks != show) {
        m_showLinks = show;
        m_needsRebuild = true;
        emit showLinksChanged(show);
        emit presentationChanged();
        emit repaintRequested();
    }
}
void SWMMModelLayer::setShowSubcatchments(bool show)
{
    if (m_showSubcatchments != show) {
        m_showSubcatchments = show;
        m_needsRebuild = true;
        emit showSubcatchmentsChanged(show);
        emit presentationChanged();
        emit repaintRequested();
    }
}
void SWMMModelLayer::setShowRainGages(bool show)
{
    if (m_showRainGages != show) {
        m_showRainGages = show;
        m_needsRebuild = true;
        emit showRainGagesChanged(show);
        emit presentationChanged();
        emit repaintRequested();
    }
}
void SWMMModelLayer::setShowLabels(bool show)
{
    if (m_showLabels != show) {
        m_showLabels = show;
        m_needsRebuild = true;
        emit showLabelsChanged(show);
        emit presentationChanged();
        emit repaintRequested();
    }
    // Keep the X.18 label config's `enabled` flag in sync — the canvas
    // paint path consults both for backwards compatibility. VS.10: the
    // config now lives on the base class, so mutate it through the accessor.
    if (labelConfig().enabled != show) {
        OpenSWMM::Render::LabelConfig cfg = labelConfig();
        cfg.enabled = show;
        OpenSWMMVisLayer::setLabelConfig(cfg); // emits labelConfigChanged + repaint
    }
}

void SWMMModelLayer::setQsgRenderKinds(QsgKinds kinds)
{
    if (m_qsgKinds == kinds)
        return;
    m_qsgKinds = kinds;
    emit qsgRenderKindsChanged(kinds);
    emit repaintRequested();
}

// VS.10 — labelConfig() is inherited from OpenSWMMVisLayer. SWMMModelLayer
// only overrides the setter to keep its legacy m_showLabels flag in sync,
// then chains to the base which stores the config + emits the signals.
void SWMMModelLayer::setLabelConfig(const OpenSWMM::Render::LabelConfig &cfg)
{
    if (labelConfig() == cfg)
        return;
    // Keep the legacy showLabels in sync so any code still reading the
    // bool (status bar checkbox, kind-row context menu) keeps working.
    if (m_showLabels != cfg.enabled) {
        m_showLabels = cfg.enabled;
        m_needsRebuild = true;
        emit showLabelsChanged(m_showLabels);
    }
    OpenSWMMVisLayer::setLabelConfig(cfg); // stores + emits labelConfigChanged + repaint
}

bool SWMMModelLayer::isObjectVisible(const QString &name) const
{
    return !m_hiddenObjects.contains(name);
}

quint8 SWMMModelLayer::kindBitForCategory(Category c) noexcept
{
    const int i = int(c);
    if (i >= int(CatJunctions) && i < int(CatJunctions) + 4)
        return kKindNode;
    if (i >= int(CatConduits) && i < int(CatConduits) + 5)
        return kKindLink;
    if (c == CatSubcatchments)
        return kKindCatch;
    if (c == CatRainGages)
        return kKindGage;
    return 0;
}

bool SWMMModelLayer::isObjectVisible(const QString &name, Category c) const
{
    const auto it = m_hiddenKindMask.constFind(name);
    if (it != m_hiddenKindMask.constEnd())
        return !(it.value() & kindBitForCategory(c));
    return !m_hiddenObjects.contains(name);
}

void SWMMModelLayer::setObjectVisible(const QString &name, bool visible)
{
    // Single-object visibility toggle routed through the same per-category
    // hidden-count bookkeeping that setObjectVisibleAt / setCategoryVisible
    // use. Keeps categoryCheckState() O(1) even when callers enter by
    // name (map tools, command-line edit paths, SelectionManager) rather
    // than by (category, row).
    bool changed = false;
    const auto it = m_objectLocation.constFind(name);
    const bool knownCat = it != m_objectLocation.constEnd();
    const Category cat = knownCat ? it->first : CatJunctions;

    if (visible) {
        if (m_hiddenObjects.remove(name) > 0) {
            m_hiddenKindMask.remove(name);
            if (knownCat && m_hiddenCountByCategory[cat] > 0)
                --m_hiddenCountByCategory[cat];
            changed = true;
        }
    } else if (!m_hiddenObjects.contains(name)) {
        // Name-only entry point carries no type info — hide every kind
        // bearing the name (legacy semantics).
        m_hiddenObjects.insert(name);
        m_hiddenKindMask.insert(name, kKindAll);
        if (knownCat)
            ++m_hiddenCountByCategory[cat];
        changed = true;
    }
    if (changed) {
        rebuildFlagArrays();
        m_needsRebuild = true;
        emit presentationChanged();
        emit repaintRequested();
    }
}

void SWMMModelLayer::setObjectsVisible(const QList<QString> &names, bool visible)
{
    bool changed = false;
    if (visible) {
        for (const QString &n : names) {
            if (m_hiddenObjects.remove(n) > 0) {
                m_hiddenKindMask.remove(n);
                const auto it = m_objectLocation.constFind(n);
                if (it != m_objectLocation.constEnd() && m_hiddenCountByCategory[it->first] > 0)
                    --m_hiddenCountByCategory[it->first];
                changed = true;
            }
        }
    } else {
        for (const QString &n : names) {
            if (!m_hiddenObjects.contains(n)) {
                m_hiddenObjects.insert(n);
                m_hiddenKindMask.insert(n, kKindAll);
                const auto it = m_objectLocation.constFind(n);
                if (it != m_objectLocation.constEnd())
                    ++m_hiddenCountByCategory[it->first];
                changed = true;
            }
        }
    }
    if (changed) {
        rebuildFlagArrays();
        m_needsRebuild = true;
        emit presentationChanged();
        emit repaintRequested();
    }
}

// ---------------------------------------------------------------------------
// Category-aware API (consumed by SWMMObjectTreeModel)
// ---------------------------------------------------------------------------

double SWMMModelLayer::maxMarkerHalfBoundPx() const
{
    // Circles: half-bound = radius = size / 2.
    // Squares / triangles / diamonds: the visible bound a click has to
    // reach is the shape's outer vertex. For a size-N square the
    // worst case (corner) sits at N / 2 * sqrt(2) from the center.
    // Legacy SWMM treats all glyphs as "within sym.size/2 of center"
    // for hit-testing so this is conservatively larger than what the
    // renderer strictly needs — but that's the entire point: it
    // guarantees every pixel inside the rendered bounds is pickable.
    constexpr double kDiagScale = 1.41421356; // sqrt(2)
    double best = 0.0;
    const auto consider = [&](const SWMMElementSymbol &s, double scale) {
        best = std::max(best, (s.size * 0.5) * scale);
    };
    consider(m_junctionSym, 1.0);       // circle
    consider(m_outfallSym, kDiagScale); // triangle (apex / base corner)
    consider(m_storageSym, kDiagScale); // square (corner)
    consider(m_dividerSym, kDiagScale); // diamond (axis tip)
    consider(m_gageSym, kDiagScale);    // diamond
    return best;
}

int SWMMModelLayer::categoryCount(Category c) const
{
    // Overrides don't change membership, just display order — the
    // count is always the count of the underlying SoA bucket.
    switch (c) {
    case CatJunctions:
    case CatOutfalls:
    case CatStorage:
    case CatDividers:
        return m_nodesByType[int(c) - int(CatJunctions)].size();
    case CatConduits:
    case CatPumps:
    case CatOrifices:
    case CatWeirs:
    case CatOutlets:
        return m_linksByType[int(c) - int(CatConduits)].size();
    case CatSubcatchments:
        return m_catchments.size();
    case CatRainGages:
        return m_gages.size();
    default:
        return 0;
    }
}

QString SWMMModelLayer::objectNameAt(Category c, int row) const
{
    if (row < 0)
        return {};

    // Intra-category override (Slice T.3): if set, visible `row` maps
    // straight through the user-defined permutation to the SoA index.
    const auto itOverride = m_objectOrderOverrides.constFind(c);
    if (itOverride != m_objectOrderOverrides.constEnd()) {
        const auto &ord = *itOverride;
        if (row >= ord.size())
            return {};
        const int soaIdx = ord[row];
        switch (c) {
        case CatJunctions:
        case CatOutfalls:
        case CatStorage:
        case CatDividers:
            return (soaIdx >= 0 && soaIdx < m_nodes.size()) ? m_nodes[soaIdx].name : QString();
        case CatConduits:
        case CatPumps:
        case CatOrifices:
        case CatWeirs:
        case CatOutlets:
            return (soaIdx >= 0 && soaIdx < m_links.size()) ? m_links[soaIdx].name : QString();
        case CatSubcatchments:
            return (soaIdx >= 0 && soaIdx < m_catchments.size()) ? m_catchments[soaIdx].name
                                                                 : QString();
        case CatRainGages:
            return (soaIdx >= 0 && soaIdx < m_gages.size()) ? m_gages[soaIdx].name : QString();
        default:
            return {};
        }
    }

    // Default path — per-category bucket built in rebuildCategoryIndex().
    switch (c) {
    case CatJunctions:
    case CatOutfalls:
    case CatStorage:
    case CatDividers: {
        const auto &b = m_nodesByType[int(c) - int(CatJunctions)];
        return (row < b.size()) ? m_nodes[b[row]].name : QString();
    }
    case CatConduits:
    case CatPumps:
    case CatOrifices:
    case CatWeirs:
    case CatOutlets: {
        const auto &b = m_linksByType[int(c) - int(CatConduits)];
        return (row < b.size()) ? m_links[b[row]].name : QString();
    }
    case CatSubcatchments:
        return (row < m_catchments.size()) ? m_catchments[row].name : QString();
    case CatRainGages:
        return (row < m_gages.size()) ? m_gages[row].name : QString();
    default:
        return {};
    }
}

int SWMMModelLayer::soaIndexAt(Category c, int row) const
{
    // Structural twin of objectNameAt() above — same guard, same override
    // branch, same per-category buckets — returning the index instead of
    // the name it resolves. They must stay in step; see the header note.
    if (row < 0)
        return -1;

    const auto itOverride = m_objectOrderOverrides.constFind(c);
    if (itOverride != m_objectOrderOverrides.constEnd()) {
        const auto &ord = *itOverride;
        if (row >= ord.size())
            return -1;
        const int soaIdx = ord[row];
        switch (c) {
        case CatJunctions:
        case CatOutfalls:
        case CatStorage:
        case CatDividers:
            return (soaIdx >= 0 && soaIdx < m_nodes.size()) ? soaIdx : -1;
        case CatConduits:
        case CatPumps:
        case CatOrifices:
        case CatWeirs:
        case CatOutlets:
            return (soaIdx >= 0 && soaIdx < m_links.size()) ? soaIdx : -1;
        case CatSubcatchments:
            return (soaIdx >= 0 && soaIdx < m_catchments.size()) ? soaIdx : -1;
        case CatRainGages:
            return (soaIdx >= 0 && soaIdx < m_gages.size()) ? soaIdx : -1;
        default:
            return -1;
        }
    }

    switch (c) {
    case CatJunctions:
    case CatOutfalls:
    case CatStorage:
    case CatDividers: {
        const auto &b = m_nodesByType[int(c) - int(CatJunctions)];
        return (row < b.size()) ? b[row] : -1;
    }
    case CatConduits:
    case CatPumps:
    case CatOrifices:
    case CatWeirs:
    case CatOutlets: {
        const auto &b = m_linksByType[int(c) - int(CatConduits)];
        return (row < b.size()) ? b[row] : -1;
    }
    case CatSubcatchments:
        return (row < m_catchments.size()) ? row : -1;
    case CatRainGages:
        return (row < m_gages.size()) ? row : -1;
    default:
        return -1;
    }
}

// ---------------------------------------------------------------------------
// Slice BM.0 — non-spatial Data Objects
// ---------------------------------------------------------------------------

namespace
{

// Engine TableType enum mirror — kept local; the canonical definition
// lives at openswmm/engine/data/TableData.hpp. Used only to partition the
// unified tables array into "time series" vs "curves" for the Object
// Browser data section.
constexpr int kTableTypeTimeSeries = 0;
constexpr int kTableTypeXpolygon = 13;

/*! The typed registry iff it exists AND is bound to \a eng — the single gate
 *  deciding registry-preferred vs engine-fallback reads, so dataObjectCount
 *  and dataObjectNameAt never mix sources for one category. The registry is
 *  authoritative while live: dialog submits stage providers BEFORE the
 *  deferred saveToEngine flush, and saveToEngine never deletes engine rows,
 *  so engine counts are wrong both right after an add and after a delete.
 * @param[in] member Nullable cached QObject registry, dynamically checked against Reg.
 * @param[in] cachedHandle Engine identity the registry was last loaded from.
 * @param[in] eng Current nonnull engine identity required for live binding.
 * @return Borrowed typed registry only if dynamic type and nonnull engine identity match; otherwise
 *   null. No reload/mutation; staged provider state remains authoritative while bound.
 */
template <typename Reg> Reg *liveRegistry(QObject *member, void *cachedHandle, void *eng)
{
    auto *r = qobject_cast<Reg *>(member);
    return (r && eng && cachedHandle == eng) ? r : nullptr;
}

/**
 * @param[in] r Required nonnull typed registry.
 * @param[in] row Nonnegative provider-list index; caller guards negative rows.
 * @return Provider name copied, or empty when row too large/null provider. Does not independently
 *   guard negative index or transfer provider ownership.
 */
template <typename Reg> QString providerNameAt(const Reg *r, int row)
{
    const auto ps = r->providers();
    return (row < ps.size() && ps[row]) ? ps[row]->name() : QString();
}

} // anonymous

void SWMMModelLayer::ensureTablePartition() const
{
    // Auto-invalidate when the engine table count moves out from under us
    // (registry imports, comprehensive-editor commits) — saves having to
    // poke every external mutator individually.
    const int engCount = m_engine ? swmm_table_count(m_engine) : 0;
    if (!m_tablePartitionDirty &&
        engCount == m_curveTableIdx.size() + m_tsTableIdx.size() + m_sectionTableIdx.size())
        return;

    m_curveTableIdx.clear();
    m_tsTableIdx.clear();
    m_sectionTableIdx.clear();
    if (!m_engine) {
        m_tablePartitionDirty = false;
        return;
    }
    m_curveTableIdx.reserve(engCount);
    m_tsTableIdx.reserve(engCount);
    for (int i = 0; i < engCount; ++i) {
        int type = -1;
        if (swmm_table_get_type(m_engine, i, &type) != SWMM_OK)
            continue;
        if (type == kTableTypeTimeSeries)
            m_tsTableIdx.append(i);
        else if (type == kTableTypeXpolygon)
            m_sectionTableIdx.append(i);
        else
            m_curveTableIdx.append(i);
    }
    m_tablePartitionDirty = false;
}

int SWMMModelLayer::dataObjectCount(DataCategory c) const
{
    if (!m_engine)
        return 0;
    // Registry-preferred (see liveRegistry above); engine fallback covers
    // the pre-registry window right after open. Controls and Hydrographs
    // stay engine-sourced — both commit to the engine immediately.
    switch (c) {
    case DataCurves: {
        // XPOLYGON curves follow the table curves (the CurveRegistry holds types 1-11 only). They
        // come from the engine: SectionGeometryRegistry creates, renames and removes them there
        // at once, and marks the partition dirty.
        ensureTablePartition();
        const int nSections = int(m_sectionTableIdx.size());
        if (auto *r = liveRegistry<openswmmvis::curve::CurveRegistry>(
                m_curveRegistry, m_curveRegistryEngineHandle, m_engine))
            return r->providerCount() + nSections;
        return int(m_curveTableIdx.size()) + nSections;
    }
    case DataTimeSeries:
        if (auto *r = liveRegistry<openswmmvis::timeseries::TimeseriesRegistry>(
                m_tsRegistry, m_tsRegistryEngineHandle, m_engine))
            return r->providerCount();
        ensureTablePartition();
        return m_tsTableIdx.size();
    case DataPatterns:
        if (auto *r = liveRegistry<openswmmvis::pattern::PatternRegistry>(
                m_patternRegistry, m_patternRegistryEngineHandle, m_engine))
            return r->providerCount();
        return swmm_pattern_count(m_engine);
    case DataLIDControls:
        if (auto *r = liveRegistry<openswmmvis::lid::LidControlRegistry>(
                m_lidControlRegistry, m_lidControlRegistryEngineHandle, m_engine))
            return r->providerCount();
        return swmm_lid_count(m_engine);
    case DataPollutants:
        if (auto *r = liveRegistry<openswmmvis::pollutant::PollutantRegistry>(
                m_pollutantRegistry, m_pollutantRegistryEngineHandle, m_engine))
            return r->providerCount();
        return swmm_pollutant_count(m_engine);
    case DataLandUses:
        if (auto *r = liveRegistry<openswmmvis::landuse::LandUseRegistry>(
                m_landUseRegistry, m_landUseRegistryEngineHandle, m_engine))
            return r->providerCount();
        return swmm_landuse_count(m_engine);
    case DataAquifers:
        if (auto *r = liveRegistry<openswmmvis::aquifer::AquiferRegistry>(
                m_aquiferRegistry, m_aquiferRegistryEngineHandle, m_engine))
            return r->providerCount();
        return swmm_aquifer_count(m_engine);
    case DataSnowpacks:
        if (auto *r = liveRegistry<openswmmvis::snowpack::SnowpackRegistry>(
                m_snowpackRegistry, m_snowpackRegistryEngineHandle, m_engine))
            return r->providerCount();
        return swmm_snowpack_count(m_engine);
    case DataControls:
        return swmm_control_count(m_engine);
    case DataTransects:
        if (auto *r = liveRegistry<openswmmvis::transect::TransectRegistry>(
                m_transectRegistry, m_transectRegistryEngineHandle, m_engine))
            return r->providerCount();
        return swmm_transect_count(m_engine);
    // Slice DA.1 — return the *unique group* count, not the raw per-
    // (group, month, response) entry count. The engine surfaces it via
    // `swmm_hydrograph_group_count` (DA-ENG-01). The legacy
    // `swmm_hydrograph_count` returns parameter rows (12 or 36 per
    // group), which left the Object Browser showing mostly blank rows.
    case DataHydrographs:
        return swmm_hydrograph_group_count(m_engine);
    case DataStreets:
        if (auto *r = liveRegistry<openswmmvis::street::StreetRegistry>(
                m_streetRegistry, m_streetRegistryEngineHandle, m_engine))
            return r->providerCount();
        return swmm_street_count(m_engine);
    case DataInlets:
        if (auto *r = liveRegistry<openswmmvis::inlet::InletRegistry>(
                m_inletRegistry, m_inletRegistryEngineHandle, m_engine))
            return r->providerCount();
        return swmm_inlet_count(m_engine);
    default:
        return 0;
    }
}

QString SWMMModelLayer::dataObjectNameAt(DataCategory c, int row) const
{
    if (!m_engine || row < 0)
        return {};

    auto nameOrEmpty = [](const char *p) -> QString {
        return p ? QString::fromUtf8(p) : QString();
    };

    // Same registry-preferred gate as dataObjectCount — the two MUST agree
    // on the source or rows and names go out of sync mid-refresh.
    switch (c) {
    case DataCurves: {
        ensureTablePartition();
        const auto *curves = liveRegistry<openswmmvis::curve::CurveRegistry>(
            m_curveRegistry, m_curveRegistryEngineHandle, m_engine);
        const int nCurves = curves ? curves->providerCount() : int(m_curveTableIdx.size());
        if (row < nCurves)
            return curves ? providerNameAt(curves, row)
                          : nameOrEmpty(swmm_table_id(m_engine, m_curveTableIdx[row]));
        row -= nCurves; // then the XPOLYGON curves, as dataObjectCount counts them
        if (row >= m_sectionTableIdx.size())
            return {};
        return nameOrEmpty(swmm_table_id(m_engine, m_sectionTableIdx[row]));
    }
    case DataTimeSeries: {
        if (auto *r = liveRegistry<openswmmvis::timeseries::TimeseriesRegistry>(
                m_tsRegistry, m_tsRegistryEngineHandle, m_engine))
            return providerNameAt(r, row);
        ensureTablePartition();
        if (row >= m_tsTableIdx.size())
            return {};
        return nameOrEmpty(swmm_table_id(m_engine, m_tsTableIdx[row]));
    }
    case DataPatterns:
        if (auto *r = liveRegistry<openswmmvis::pattern::PatternRegistry>(
                m_patternRegistry, m_patternRegistryEngineHandle, m_engine))
            return providerNameAt(r, row);
        return nameOrEmpty(swmm_pattern_id(m_engine, row));
    case DataLIDControls:
        if (auto *r = liveRegistry<openswmmvis::lid::LidControlRegistry>(
                m_lidControlRegistry, m_lidControlRegistryEngineHandle, m_engine))
            return providerNameAt(r, row);
        return nameOrEmpty(swmm_lid_id(m_engine, row));
    case DataPollutants:
        if (auto *r = liveRegistry<openswmmvis::pollutant::PollutantRegistry>(
                m_pollutantRegistry, m_pollutantRegistryEngineHandle, m_engine))
            return providerNameAt(r, row);
        return nameOrEmpty(swmm_pollutant_id(m_engine, row));
    case DataLandUses:
        if (auto *r = liveRegistry<openswmmvis::landuse::LandUseRegistry>(
                m_landUseRegistry, m_landUseRegistryEngineHandle, m_engine))
            return providerNameAt(r, row);
        return nameOrEmpty(swmm_landuse_id(m_engine, row));
    case DataAquifers:
        if (auto *r = liveRegistry<openswmmvis::aquifer::AquiferRegistry>(
                m_aquiferRegistry, m_aquiferRegistryEngineHandle, m_engine))
            return providerNameAt(r, row);
        return nameOrEmpty(swmm_aquifer_id(m_engine, row));
    case DataSnowpacks:
        if (auto *r = liveRegistry<openswmmvis::snowpack::SnowpackRegistry>(
                m_snowpackRegistry, m_snowpackRegistryEngineHandle, m_engine))
            return providerNameAt(r, row);
        return nameOrEmpty(swmm_snowpack_id(m_engine, row));
    case DataControls: {
        // Slice DA.1 — surface the user-supplied RULE name via the new
        // engine accessor `swmm_control_get_id` (DA-ENG-02), which parses
        // the first token after the RULE keyword. Only fall back to a
        // sentinel "Rule N [unnamed]" when the rule text is malformed —
        // previously we always synthesized "Rule N" regardless of the
        // user-supplied identifier.
        char buf[128] = {};
        const int rc = swmm_control_get_id(m_engine, row, buf, sizeof(buf));
        if (rc == SWMM_OK)
            return QString::fromUtf8(buf);
        if (rc == SWMM_ERR_BADPARAM)
            return QObject::tr("Rule %1 [unnamed]").arg(row + 1);
        return {};
    }
    case DataTransects:
        if (auto *r = liveRegistry<openswmmvis::transect::TransectRegistry>(
                m_transectRegistry, m_transectRegistryEngineHandle, m_engine))
            return providerNameAt(r, row);
        return nameOrEmpty(swmm_transect_id(m_engine, row));
    case DataHydrographs: {
        // Slice DA.1 — group enumeration via `swmm_hydrograph_group_id`
        // (DA-ENG-01) replaces the prior iterate-and-dedup loop. The
        // engine already walks parameter entries + gage assignments in
        // first-occurrence order and emits the unique sequence.
        char buf[128] = {};
        if (swmm_hydrograph_group_id(m_engine, row, buf, sizeof(buf)) != SWMM_OK)
            return {};
        return QString::fromUtf8(buf);
    }
    case DataStreets:
        if (auto *r = liveRegistry<openswmmvis::street::StreetRegistry>(
                m_streetRegistry, m_streetRegistryEngineHandle, m_engine))
            return providerNameAt(r, row);
        return nameOrEmpty(swmm_street_id(m_engine, row));
    case DataInlets:
        if (auto *r = liveRegistry<openswmmvis::inlet::InletRegistry>(
                m_inletRegistry, m_inletRegistryEngineHandle, m_engine))
            return providerNameAt(r, row);
        return nameOrEmpty(swmm_inlet_id(m_engine, row));
    default:
        return {};
    }
}

QString SWMMModelLayer::suggestUniqueDataObjectName(DataCategory c) const
{
    // Per-category prefix table — matches the convention specified in
    // docs/GUI_IMPLEMENTATION_PLAN.md slice DA.3.
    auto prefixFor = [](DataCategory dc) -> QString {
        switch (dc) {
        case DataCurves:
            return QStringLiteral("Curve");
        case DataTimeSeries:
            return QStringLiteral("TS");
        case DataPatterns:
            return QStringLiteral("Pattern");
        case DataLIDControls:
            return QStringLiteral("LID");
        case DataPollutants:
            return QStringLiteral("Pollut");
        case DataLandUses:
            return QStringLiteral("LandUse");
        case DataAquifers:
            return QStringLiteral("Aquifer");
        case DataSnowpacks:
            return QStringLiteral("Snowpack");
        case DataControls:
            return QStringLiteral("Rule");
        case DataTransects:
            return QStringLiteral("Transect");
        case DataHydrographs:
            return QStringLiteral("UH");
        case DataStreets:
            return QStringLiteral("Street");
        case DataInlets:
            return QStringLiteral("Inlet");
        default:
            return QStringLiteral("Object");
        }
    };

    const QString prefix = prefixFor(c);
    const int n = dataObjectCount(c);

    // Materialize the existing name set once (case-insensitive). For
    // typical N (< 1000) this is well within budget; suggestUniqueDataObjectName
    // runs at most once per New… dialog open.
    QSet<QString> existing;
    existing.reserve(n);
    for (int i = 0; i < n; ++i)
        existing.insert(dataObjectNameAt(c, i).toLower());

    for (int k = 1;; ++k) {
        const QString candidate = QStringLiteral("%1%2").arg(prefix).arg(k);
        if (!existing.contains(candidate.toLower()))
            return candidate;
    }
}

// ---------------------------------------------------------------------------
// Slice DA.4.3 — engine-table filter helper for picker pop-up lists
// ---------------------------------------------------------------------------
QStringList SWMMModelLayer::tableIdsOfType(int tableType) const
{
    QStringList out;
    if (!m_engine)
        return out;
    const int n = swmm_table_count(m_engine);
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        int t = -1;
        if (swmm_table_get_type(m_engine, i, &t) != SWMM_OK)
            continue;
        const bool keep = (tableType < 0) ? (t != 0) : (t == tableType);
        if (!keep)
            continue;
        if (const char *id = swmm_table_id(m_engine, i))
            if (*id)
                out << QString::fromUtf8(id);
    }
    return out;
}

QStringList SWMMModelLayer::tableIdsOfTypes(const QList<int> &tableTypes) const
{
    QStringList out;
    if (!m_engine)
        return out;
    const int n = swmm_table_count(m_engine);
    for (int i = 0; i < n; ++i) {
        int t = -1;
        if (swmm_table_get_type(m_engine, i, &t) != SWMM_OK || !tableTypes.contains(t))
            continue;
        if (const char *id = swmm_table_id(m_engine, i))
            if (*id)
                out << QString::fromUtf8(id);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Slice DB.4b — createDataObject (extracted from ObjectBrowserPanel)
// ---------------------------------------------------------------------------
//
// Engine-commit switch for every non-spatial DataCategory. Promoted out
// of ObjectBrowserPanel so non-panel callers (e.g. the picker buttons in
// NodeCompoundEditDialog) can create a new time series / pattern / UH
// inline without dispatching through the browser. The panel's
// `addNewDataObject` is now a thin wrapper that calls this and then
// runs its own refresh + select side effects.

namespace
{

/*! Canonical RULE skeleton text for the four pre-canned templates
 *  surfaced by NewDataObjectDialog's "skeleton" combo. Mirrors the
 *  former private helper of the same name in objectbrowserpanel.cpp.
 * @param[in] skeleton Exact preset key pump/orifice/weir, otherwise header-only template.
 * @param[in] name Rule name substituted verbatim without identifier escaping.
 * @return Owned RULE text with example J1/P1/O1/W1 references; no object-existence/grammar
 *   validation or engine mutation.
 */
QString buildRuleSkeleton(const QString &skeleton, const QString &name)
{
    if (skeleton == QLatin1String("pump"))
        return QStringLiteral("RULE %1\n"
                              "IF NODE J1 DEPTH > 5.0\n"
                              "THEN PUMP P1 STATUS = ON")
            .arg(name);
    if (skeleton == QLatin1String("orifice"))
        return QStringLiteral("RULE %1\n"
                              "IF NODE J1 DEPTH > 5.0\n"
                              "THEN ORIFICE O1 SETTING = 0.5")
            .arg(name);
    if (skeleton == QLatin1String("weir"))
        return QStringLiteral("RULE %1\n"
                              "IF LINK W1 FLOW > 10.0\n"
                              "THEN WEIR W1 SETTING = 0\n"
                              "ELSE WEIR W1 SETTING = 1")
            .arg(name);
    // "empty" or unknown → headerless template; user fills the body in.
    return QStringLiteral("RULE %1\n").arg(name);
}

} // namespace

bool SWMMModelLayer::createDataObject(DataCategory c, const QString &name,
                                      const QVariantMap &options, QString *outError)
{
    auto fail = [outError](const QString &msg) {
        if (outError)
            *outError = msg;
        return false;
    };

    SWMM_Engine eng = engine();
    if (!eng)
        return fail(tr("No active engine handle."));
    if (name.trimmed().isEmpty())
        return fail(tr("Name is required."));

    const QByteArray utf = name.toUtf8();
    const char *idC = utf.constData();

    // Per-type defaults match the legacy SWMM 5 first-entry-per-type
    // fallback when the caller didn't surface a control for the value.
    constexpr int kCurveTypeStorage = 0;
    constexpr int kPatternTypeMonthly = 0;
    constexpr int kLidTypeBioCell = 0;
    constexpr int kPollutantUnitsMgPerL = 0;

    int rc = -1;
    switch (c) {
    case DataCurves: {
        const int t = options.value(QStringLiteral("curveType"), kCurveTypeStorage).toInt();
        rc = swmm_curve_add(eng, idC, t);
        break;
    }
    case DataTimeSeries:
        rc = swmm_timeseries_add(eng, idC);
        break;
    case DataPatterns: {
        const int t = options.value(QStringLiteral("patternType"), kPatternTypeMonthly).toInt();
        rc = swmm_pattern_add(eng, idC, t);
        break;
    }
    case DataLIDControls: {
        const int t = options.value(QStringLiteral("lidType"), kLidTypeBioCell).toInt();
        rc = swmm_lid_add(eng, idC, t);
        break;
    }
    case DataPollutants: {
        const int u = options.value(QStringLiteral("units"), kPollutantUnitsMgPerL).toInt();
        rc = swmm_pollutant_add(eng, idC, u);
        break;
    }
    case DataLandUses:
        rc = swmm_landuse_add(eng, idC);
        break;
    case DataAquifers:
        rc = swmm_aquifer_add(eng, idC);
        break;
    case DataSnowpacks:
        rc = swmm_snowpack_add(eng, idC);
        break;
    case DataTransects:
        rc = swmm_transect_add(eng, idC);
        break;
    case DataStreets:
        rc = swmm_street_add(eng, idC);
        break;
    case DataInlets: {
        const QString t =
            options.value(QStringLiteral("inletType"), QStringLiteral("GRATE")).toString();
        const QByteArray tu = t.toUtf8();
        rc = swmm_inlet_add(eng, idC, tu.constData());
        break;
    }
    case DataControls: {
        const QString skeleton =
            options.value(QStringLiteral("skeleton"), QStringLiteral("empty")).toString();
        const QByteArray body = buildRuleSkeleton(skeleton, name).toUtf8();
        rc = swmm_control_add_rule(eng, body.constData());
        break;
    }
    case DataHydrographs: {
        const QString gage = options.value(QStringLiteral("rainGage")).toString().trimmed();
        const int response = options.value(QStringLiteral("response"), 0).toInt();
        if (!gage.isEmpty()) {
            const QByteArray gu = gage.toUtf8();
            swmm_hydrograph_add_gage(eng, idC, gu.constData());
        }
        rc = swmm_hydrograph_add(eng, idC, -1 /*ALL*/, response, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
        break;
    }
    default:
        return fail(tr("Unsupported data category."));
    }

    if (rc != SWMM_OK)
        return fail(tr("Engine rejected create (code %1).").arg(rc));

    // Engine-table cache (curves/timeseries) is stale after add — bump
    // the dirty flag so the Object Browser refresh rebuilds it on the
    // next dataObjectCount/At query.
    if (c == DataCurves || c == DataTimeSeries)
        m_tablePartitionDirty = true;

    // Registry-preferred counts (see liveRegistry) would miss this direct
    // engine add — mirror it into the live registry, if one exists, via the
    // idempotent loadFromEngine (pre-existing providers are skipped by
    // name). Categories without a live registry fall back to engine reads.
    switch (c) {
    case DataCurves:
        if (auto *r = liveRegistry<openswmmvis::curve::CurveRegistry>(
                m_curveRegistry, m_curveRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    case DataTimeSeries:
        if (auto *r = liveRegistry<openswmmvis::timeseries::TimeseriesRegistry>(
                m_tsRegistry, m_tsRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    case DataPatterns:
        if (auto *r = liveRegistry<openswmmvis::pattern::PatternRegistry>(
                m_patternRegistry, m_patternRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    case DataLIDControls:
        if (auto *r = liveRegistry<openswmmvis::lid::LidControlRegistry>(
                m_lidControlRegistry, m_lidControlRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    case DataPollutants:
        if (auto *r = liveRegistry<openswmmvis::pollutant::PollutantRegistry>(
                m_pollutantRegistry, m_pollutantRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    case DataLandUses:
        if (auto *r = liveRegistry<openswmmvis::landuse::LandUseRegistry>(
                m_landUseRegistry, m_landUseRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    case DataAquifers:
        if (auto *r = liveRegistry<openswmmvis::aquifer::AquiferRegistry>(
                m_aquiferRegistry, m_aquiferRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    case DataSnowpacks:
        if (auto *r = liveRegistry<openswmmvis::snowpack::SnowpackRegistry>(
                m_snowpackRegistry, m_snowpackRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    case DataTransects:
        if (auto *r = liveRegistry<openswmmvis::transect::TransectRegistry>(
                m_transectRegistry, m_transectRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    case DataStreets:
        if (auto *r = liveRegistry<openswmmvis::street::StreetRegistry>(
                m_streetRegistry, m_streetRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    case DataInlets:
        if (auto *r = liveRegistry<openswmmvis::inlet::InletRegistry>(
                m_inletRegistry, m_inletRegistryEngineHandle, eng))
            r->loadFromEngine(eng);
        break;
    default:
        break; // Controls / Hydrographs are engine-sourced
    }

    // Slice BS Phase 6.9.2 — generic create path doesn't go through the
    // applyHydrograph* MVC seam (it predates BS-02). Emit the signal here
    // so the editor, Object Browser, and any open property panel sync
    // when a hydrograph is created via NewDataObjectDialog.
    if (c == DataHydrographs)
        emit hydrographChanged(name);

    // Unconditional — the registry mirror above only fires providerAdded
    // when a live registry exists; engine-sourced categories (and the
    // pre-registry window) still need the Object Browser to refresh.
    emit dataObjectsChanged();

    if (outError)
        outError->clear();
    return true;
}

// ---------------------------------------------------------------------------
// Slice T.3 — intra-category object order
// ---------------------------------------------------------------------------

QVector<int> SWMMModelLayer::objectOrder(Category c) const
{
    return m_objectOrderOverrides.value(c);
}

QVector<int> SWMMModelLayer::defaultObjectOrder(Category c) const
{
    switch (c) {
    case CatJunctions:
    case CatOutfalls:
    case CatStorage:
    case CatDividers:
        return m_nodesByType[int(c) - int(CatJunctions)];
    case CatConduits:
    case CatPumps:
    case CatOrifices:
    case CatWeirs:
    case CatOutlets:
        return m_linksByType[int(c) - int(CatConduits)];
    case CatSubcatchments: {
        QVector<int> v;
        v.reserve(m_catchments.size());
        for (int i = 0; i < m_catchments.size(); ++i)
            v.append(i);
        return v;
    }
    case CatRainGages: {
        QVector<int> v;
        v.reserve(m_gages.size());
        for (int i = 0; i < m_gages.size(); ++i)
            v.append(i);
        return v;
    }
    default:
        return {};
    }
}

void SWMMModelLayer::clearObjectOrder(Category c)
{
    if (m_objectOrderOverrides.remove(c) == 0)
        return;
    // Rebuild m_objectLocation for this category against the default
    // bucket order, so findObjectLocation() returns the default row
    // the Object Browser now displays.
    const int n = categoryCount(c);
    for (int r = 0; r < n; ++r)
        m_objectLocation.insert(objectNameAt(c, r), {c, r});
    emit categoryOrderChanged();
}

void SWMMModelLayer::setObjectOrder(Category c, const QVector<int> &soaIndices)
{
    const int expected = categoryCount(c);
    if (soaIndices.size() != expected)
        return;

    // soaIndices must be a permutation of the default SoA index set
    // (guards against silent drop / duplicate from a malformed drag
    // or stale .oswp payload).
    const QVector<int> def = defaultObjectOrder(c);
    if (def.size() != expected)
        return;
    const QSet<int> defaults(def.cbegin(), def.cend());
    const QSet<int> given(soaIndices.cbegin(), soaIndices.cend());
    if (given != defaults)
        return;

    m_objectOrderOverrides.insert(c, soaIndices);

    // Rewrite m_objectLocation for this category so findObjectLocation
    // returns the new display row. Other categories untouched.
    for (int r = 0; r < soaIndices.size(); ++r) {
        const QString name = objectNameAt(c, r);
        if (!name.isEmpty())
            m_objectLocation.insert(name, {c, r});
    }

    emit categoryOrderChanged();
}

Qt::CheckState SWMMModelLayer::categoryCheckState(Category c) const
{
    const int total = categoryCount(c);
    if (total <= 0)
        return Qt::Checked;
    const int hidden = m_hiddenCountByCategory[c];
    if (hidden == 0)
        return Qt::Checked;
    if (hidden == total)
        return Qt::Unchecked;
    return Qt::PartiallyChecked;
}

void SWMMModelLayer::setObjectVisibleAt(Category c, int row, bool visible)
{
    const QString name = objectNameAt(c, row);
    if (name.isEmpty())
        return;

    // Typed toggle: only this category's kind bit moves, so hiding a rain
    // gage leaves a same-named subcatchment (separate SWMM namespace)
    // visible, and vice versa.
    const quint8 bit = kindBitForCategory(c);

    bool changed = false;
    if (visible) {
        auto it = m_hiddenKindMask.find(name);
        // Defensive: membership without a mask entry (state predating the
        // mask, or an unmigrated path) means "all kinds hidden".
        if (it == m_hiddenKindMask.end() && m_hiddenObjects.contains(name))
            it = m_hiddenKindMask.insert(name, kKindAll);
        if (it != m_hiddenKindMask.end() && (it.value() & bit)) {
            it.value() &= ~bit;
            if (it.value() == 0) {
                m_hiddenKindMask.erase(it);
                m_hiddenObjects.remove(name);
            }
            if (m_hiddenCountByCategory[c] > 0)
                --m_hiddenCountByCategory[c];
            changed = true;
        }
    } else if (!(m_hiddenKindMask.value(name, 0) & bit)) {
        m_hiddenKindMask[name] |= bit;
        m_hiddenObjects.insert(name);
        ++m_hiddenCountByCategory[c];
        changed = true;
    }
    if (changed) {
        rebuildFlagArrays();
        m_needsRebuild = true;
        emit presentationChanged();
        emit repaintRequested();
    }
}

void SWMMModelLayer::setCategoryVisible(Category c, bool visible)
{
    const int total = categoryCount(c);
    if (total <= 0)
        return;

    const quint8 bit = kindBitForCategory(c);

    bool changed = false;
    for (int r = 0; r < total; ++r) {
        const QString name = objectNameAt(c, r);
        if (name.isEmpty())
            continue;
        if (visible) {
            auto it = m_hiddenKindMask.find(name);
            if (it == m_hiddenKindMask.end() && m_hiddenObjects.contains(name))
                it = m_hiddenKindMask.insert(name, kKindAll);
            if (it != m_hiddenKindMask.end() && (it.value() & bit)) {
                it.value() &= ~bit;
                if (it.value() == 0) {
                    m_hiddenKindMask.erase(it);
                    m_hiddenObjects.remove(name);
                }
                changed = true;
            }
        } else if (!(m_hiddenKindMask.value(name, 0) & bit)) {
            m_hiddenKindMask[name] |= bit;
            m_hiddenObjects.insert(name);
            changed = true;
        }
    }

    // One-shot counter update — avoids NumCategories comparison per leaf.
    m_hiddenCountByCategory[c] = visible ? 0 : total;

    if (changed) {
        rebuildFlagArrays();
        m_needsRebuild = true;
        emit presentationChanged();
        emit repaintRequested();
    }
}

qreal SWMMModelLayer::categoryOpacity(Category c) const
{
    const int i = static_cast<int>(c);
    if (i < 0 || i >= static_cast<int>(NumCategories))
        return 1.0;
    return m_categoryOpacity[i];
}

void SWMMModelLayer::setCategoryOpacity(Category c, qreal opacity)
{
    const int i = static_cast<int>(c);
    if (i < 0 || i >= static_cast<int>(NumCategories))
        return;
    const qreal clamped = std::clamp(opacity, 0.0, 1.0);
    if (qFuzzyCompare(m_categoryOpacity[i] + 1.0, clamped + 1.0))
        return;
    m_categoryOpacity[i] = clamped;
    m_needsRebuild = true; // re-bake per-feature colors with new alpha
    emit presentationChanged();
    emit repaintRequested();
}

bool SWMMModelLayer::findObjectLocation(const QString &name, Category *cat, int *row) const
{
    const auto it = m_objectLocation.constFind(name);
    if (it == m_objectLocation.constEnd())
        return false;
    if (cat)
        *cat = it->first;
    if (row)
        *row = it->second;
    return true;
}

// ---------------------------------------------------------------------------
// Category index rebuild — called from buildGeometryCache() and after any
// SoA-mutating add/remove so the model + counters stay in sync.
// ---------------------------------------------------------------------------

QVector<SWMMModelLayer::Category> SWMMModelLayer::categoryOrder() const
{
    return m_categoryOrder;
}

void SWMMModelLayer::setCategoryOrder(const QVector<Category> &order)
{
    if (order.size() != int(NumCategories))
        return;

    // Sanity-check: the vector must contain each enum value exactly
    // once. Otherwise a malformed input (from a stale .oswp or a drag
    // glitch) could silently hide a category or duplicate a header.
    std::array<int, NumCategories> counts = {};
    for (Category c : order) {
        if (int(c) < 0 || int(c) >= int(NumCategories))
            return;
        ++counts[int(c)];
    }
    for (int c : counts)
        if (c != 1)
            return;

    if (order == m_categoryOrder)
        return;
    m_categoryOrder = order;
    emit categoryOrderChanged();
}

void SWMMModelLayer::rebuildCategoryIndex()
{
    for (auto &b : m_nodesByType)
        b.clear();
    for (auto &b : m_linksByType)
        b.clear();
    m_objectLocation.clear();
    m_nameToSoa.clear();
    m_nameToSoa.reserve(m_nodes.size() + m_links.size() + m_catchments.size() + m_gages.size());
    m_nodeByName.clear();
    m_nodeByName.reserve(m_nodes.size());
    m_linkByName.clear();
    m_linkByName.reserve(m_links.size());
    m_catchByName.clear();
    m_catchByName.reserve(m_catchments.size());
    m_gageByName.clear();
    m_gageByName.reserve(m_gages.size());
    // Drop intra-category overrides — the underlying SoA has been
    // rebuilt (add / remove / reload), so stored SoA indices could
    // now reference garbage.  .oswp restore will reinstall any
    // user-saved overrides after this routine returns.
    m_objectOrderOverrides.clear();

    // Seed the display-order vector to the enum sequence if empty
    // (fresh layer) — otherwise leave whatever the user picked
    // untouched across geometry rebuilds.
    if (m_categoryOrder.size() != int(NumCategories)) {
        m_categoryOrder.clear();
        m_categoryOrder.reserve(int(NumCategories));
        for (int i = 0; i < int(NumCategories); ++i)
            m_categoryOrder.append(static_cast<Category>(i));
    }

    // Nodes — bucket by nodeType (0..3). Unknown types fold into CatJunctions.
    for (int i = 0; i < m_nodes.size(); ++i) {
        const int t =
            (m_nodes[i].nodeType >= 0 && m_nodes[i].nodeType < 4) ? m_nodes[i].nodeType : 0;
        const Category cat = Category(int(CatJunctions) + t);
        m_nodesByType[t].append(i);
        m_objectLocation.insert(m_nodes[i].name, {cat, m_nodesByType[t].size() - 1});
        m_nameToSoa.insert(m_nodes[i].name, {SoaKind::Node, i});
        // First definition wins, matching the linear scan this replaces.
        if (!m_nodeByName.contains(m_nodes[i].name))
            m_nodeByName.insert(m_nodes[i].name, i);
    }

    // Links — linkType 0..4 matches Category 0..4 offset from CatConduits.
    //
    // SWMM allows a node and a link to share a name (separate namespaces
    // in the engine — e.g. an outfall "WWTP" and the conduit "WWTP"
    // draining into it).  Our `m_nameToSoa` / `m_objectLocation` are
    // single-keyed hashes, so we can only keep one entry per name.  When
    // a link's name collides with an already-inserted node, prefer the
    // node — visible node glyphs are the dominant click target for
    // selection / profile pick.  The link is still reachable by name
    // via `linkIndex(name)` (linear scan) and by engine index via
    // `swmm_link_index`, so internal flows that already know they're
    // looking at a link aren't affected.
    for (int i = 0; i < m_links.size(); ++i) {
        const int t =
            (m_links[i].linkType >= 0 && m_links[i].linkType < 5) ? m_links[i].linkType : 0;
        const Category cat = Category(int(CatConduits) + t);
        m_linksByType[t].append(i);
        const QString &lname = m_links[i].name;
        if (!m_objectLocation.contains(lname))
            m_objectLocation.insert(lname, {cat, m_linksByType[t].size() - 1});
        if (!m_nameToSoa.contains(lname))
            m_nameToSoa.insert(lname, {SoaKind::Link, i});
        // Per-kind map is namespaced, so a colliding node name does NOT
        // suppress the link here — only an earlier link of the same name does.
        if (!m_linkByName.contains(lname))
            m_linkByName.insert(lname, i);
    }

    // Subcatchments + gages are their own categories; row = SoA index.
    for (int i = 0; i < m_catchments.size(); ++i) {
        m_objectLocation.insert(m_catchments[i].name, {CatSubcatchments, i});
        m_nameToSoa.insert(m_catchments[i].name, {SoaKind::Catch, i});
        if (!m_catchByName.contains(m_catchments[i].name))
            m_catchByName.insert(m_catchments[i].name, i);
    }
    for (int i = 0; i < m_gages.size(); ++i) {
        m_objectLocation.insert(m_gages[i].name, {CatRainGages, i});
        m_nameToSoa.insert(m_gages[i].name, {SoaKind::Gage, i});
        if (!m_gageByName.contains(m_gages[i].name))
            m_gageByName.insert(m_gages[i].name, i);
    }

    // Recompute hidden-count per category from m_hiddenObjects (which
    // survives across reloads of the same file — re-derive from whatever
    // state is currently in the set).
    for (int &c : m_hiddenCountByCategory)
        c = 0;
    for (const QString &n : m_hiddenObjects) {
        const auto it = m_objectLocation.constFind(n);
        if (it != m_objectLocation.constEnd())
            ++m_hiddenCountByCategory[it->first];
    }
}

// ---------------------------------------------------------------------------
// Symbology
// ---------------------------------------------------------------------------

SWMMElementSymbol SWMMModelLayer::junctionSymbol() const
{
    return m_junctionSym;
}
SWMMElementSymbol SWMMModelLayer::outfallSymbol() const
{
    return m_outfallSym;
}
SWMMElementSymbol SWMMModelLayer::storageSymbol() const
{
    return m_storageSym;
}
SWMMElementSymbol SWMMModelLayer::dividerSymbol() const
{
    return m_dividerSym;
}
SWMMElementSymbol SWMMModelLayer::virtualJunctionSymbol() const
{
    return m_virtualJunctionSym;
}
SWMMElementSymbol SWMMModelLayer::inletJunctionSymbol() const
{
    return m_inletJunctionSym;
}
SWMMElementSymbol SWMMModelLayer::inletConnectorSymbol() const
{
    return m_inletConnectorSym;
}
SWMMElementSymbol SWMMModelLayer::conduitSymbol() const
{
    return m_conduitSym;
}
SWMMElementSymbol SWMMModelLayer::pumpSymbol() const
{
    return m_pumpSym;
}
SWMMElementSymbol SWMMModelLayer::orificeSymbol() const
{
    return m_orificeSym;
}
SWMMElementSymbol SWMMModelLayer::weirSymbol() const
{
    return m_weirSym;
}
SWMMElementSymbol SWMMModelLayer::outletSymbol() const
{
    return m_outletSym;
}
SWMMElementSymbol SWMMModelLayer::subcatchmentSymbol() const
{
    return m_subcatchSym;
}
SWMMElementSymbol SWMMModelLayer::rainGageSymbol() const
{
    return m_gageSym;
}

// M2 — when a kind's renderer is SingleSymbol, mirror the just-set struct
// onto the renderer's SymbolStyle (in place, no signal) so the renderer
// stays the single source of truth regardless of which edit path was used.
// Classified renderers (Graduated/Categorized) keep their own state. Marks
// the RuleList stale so the next dialog open reflects the change. Called
// from setKindRenderer's regen path too, where the renderer is replaced
// immediately after — harmless (the in-place style write is simply
// superseded), and crucially never re-enters a struct setter (no recursion).
void SWMMModelLayer::syncSingleRendererFromStruct(Category c, const SWMMElementSymbol &s)
{
    const size_t idx = static_cast<size_t>(c);
    if (idx >= m_kindRenderers.size())
        return;
    if (auto *ss =
            dynamic_cast<OpenSWMM::Render::SingleSymbolRenderer *>(m_kindRenderers[idx].get()))
        ss->setSymbol(styleFromElementSymbol(s, c));
    m_ruleListDirty = true;
}

// Each setter also resyncs the layer's persistent adapter for that kind so
// every mounted editor reflects changes made through ANY path (renderer
// back-write, style import, Cancel rollback). resyncSymbolAdapter never
// re-invokes the writer, so there is no recursion.
// Each setter emits kindSymbolChanged as well as repaintRequested: the 2D canvas
// repaints on the latter, and the 3D view (GlobeView) rebuilds its network snapshot and
// labels on the former, and its subcatchment drape for the subcatchments' symbol only
// (owner 2026-12-09: style edits did not reach the 3D view; the other kinds' edits leave
// the drape as it is).
void SWMMModelLayer::setJunctionSymbol(const SWMMElementSymbol &s)
{
    m_junctionSym = s;
    syncSingleRendererFromStruct(CatJunctions, s);
    resyncSymbolAdapter(QStringLiteral("model.junctions"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.junctions"));
    emit repaintRequested();
}
void SWMMModelLayer::setOutfallSymbol(const SWMMElementSymbol &s)
{
    m_outfallSym = s;
    syncSingleRendererFromStruct(CatOutfalls, s);
    resyncSymbolAdapter(QStringLiteral("model.outfalls"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.outfalls"));
    emit repaintRequested();
}
void SWMMModelLayer::setStorageSymbol(const SWMMElementSymbol &s)
{
    m_storageSym = s;
    syncSingleRendererFromStruct(CatStorage, s);
    resyncSymbolAdapter(QStringLiteral("model.storage"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.storage"));
    emit repaintRequested();
}
void SWMMModelLayer::setDividerSymbol(const SWMMElementSymbol &s)
{
    m_dividerSym = s;
    syncSingleRendererFromStruct(CatDividers, s);
    resyncSymbolAdapter(QStringLiteral("model.dividers"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.dividers"));
    emit repaintRequested();
}
// Virtual junctions share CatJunctions (D-G1: no persisted 5th category), so
// there is no per-kind renderer to sync — that would clobber the regular
// junction renderer's style. Struct write + repaint is the whole contract.
void SWMMModelLayer::setVirtualJunctionSymbol(const SWMMElementSymbol &s)
{
    m_virtualJunctionSym = s;
    resyncSymbolAdapter(QStringLiteral("model.virtualjunctions"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.virtualjunctions"));
    emit repaintRequested();
}
// Inlet junctions share CatJunctions too — same no-renderer-sync contract.
void SWMMModelLayer::setInletJunctionSymbol(const SWMMElementSymbol &s)
{
    m_inletJunctionSym = s;
    resyncSymbolAdapter(QStringLiteral("model.inletjunctions"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.inletjunctions"));
    emit repaintRequested();
}
// The connector overlay has no features and no category; only a repaint.
void SWMMModelLayer::setInletConnectorSymbol(const SWMMElementSymbol &s)
{
    m_inletConnectorSym = s;
    resyncSymbolAdapter(QStringLiteral("model.inletconnectors"), s);
    emit kindSymbolChanged(QStringLiteral("model.inletconnectors"));
    emit repaintRequested();
}
void SWMMModelLayer::setConduitSymbol(const SWMMElementSymbol &s)
{
    m_conduitSym = s;
    syncSingleRendererFromStruct(CatConduits, s);
    resyncSymbolAdapter(QStringLiteral("model.conduits"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.conduits"));
    emit repaintRequested();
}
void SWMMModelLayer::setPumpSymbol(const SWMMElementSymbol &s)
{
    m_pumpSym = s;
    syncSingleRendererFromStruct(CatPumps, s);
    resyncSymbolAdapter(QStringLiteral("model.pumps"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.pumps"));
    emit repaintRequested();
}
void SWMMModelLayer::setOrificeSymbol(const SWMMElementSymbol &s)
{
    m_orificeSym = s;
    syncSingleRendererFromStruct(CatOrifices, s);
    resyncSymbolAdapter(QStringLiteral("model.orifices"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.orifices"));
    emit repaintRequested();
}
void SWMMModelLayer::setWeirSymbol(const SWMMElementSymbol &s)
{
    m_weirSym = s;
    syncSingleRendererFromStruct(CatWeirs, s);
    resyncSymbolAdapter(QStringLiteral("model.weirs"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.weirs"));
    emit repaintRequested();
}
void SWMMModelLayer::setOutletSymbol(const SWMMElementSymbol &s)
{
    m_outletSym = s;
    syncSingleRendererFromStruct(CatOutlets, s);
    resyncSymbolAdapter(QStringLiteral("model.outlets"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.outlets"));
    emit repaintRequested();
}
void SWMMModelLayer::setSubcatchmentSymbol(const SWMMElementSymbol &s)
{
    m_subcatchSym = s;
    syncSingleRendererFromStruct(CatSubcatchments, s);
    resyncSymbolAdapter(QStringLiteral("model.subcatchments"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.subcatchments"));
    emit repaintRequested();
}
void SWMMModelLayer::setRainGageSymbol(const SWMMElementSymbol &s)
{
    m_gageSym = s;
    syncSingleRendererFromStruct(CatRainGages, s);
    resyncSymbolAdapter(QStringLiteral("model.raingages"), s);
    m_needsRebuild = true;
    emit kindSymbolChanged(QStringLiteral("model.raingages"));
    emit repaintRequested();
}

void SWMMModelLayer::resyncSymbolAdapter(const QString &routingId, const SWMMElementSymbol &s)
{
    const auto it = m_symbolAdapters.constFind(routingId);
    if (it != m_symbolAdapters.constEnd() && it.value())
        it.value()->resyncFrom(s);
}

namespace
{
/*! \brief The fields a kind draws (the symbol editor offers only those), by routing id. */
SwmmElementSymbolAdapter::KindTraits kindTraitsFor(const QString &routingId)
{
    using Traits = SwmmElementSymbolAdapter::KindTraits;
    Traits t;
    if (routingId == QLatin1String("model.conduits") || routingId == QLatin1String("model.pumps") ||
        routingId == QLatin1String("model.orifices") || routingId == QLatin1String("model.weirs")) {
        // A link is a line in the kind's fill color, `size` wide, with flow arrows.
        t.outlineColor = false;
        t.outlineWidth = false;
        t.sizeIsLineWidth = true;
        t.arrows = true;
    } else if (routingId == QLatin1String("model.outlets")) {
        // The outlet pen is the preferences' (linkPenForType): only labels and arrows are its own.
        t.fill = false;
        t.outlineColor = false;
        t.outlineWidth = false;
        t.size = false;
        t.arrows = true;
    } else if (routingId == QLatin1String("model.subcatchments")) {
        t.size = false;     // an area has no marker size
        t.extrusion = true; // 2026-12-09: it can rise to a value in 3D
    } else if (routingId == QLatin1String("model.inletconnectors")) {
        // A dashed line in the fill color, outlineWidth wide; no features, so no labels.
        t.outlineColor = false;
        t.size = false;
        t.labels = false;
    } else if (routingId == QLatin1String("model.virtualjunctions") ||
               routingId == QLatin1String("model.inletjunctions")) {
        t.labels = false; // they share CatJunctions: the Junctions' labels apply
        t.groundMarker = true;
    } else if (routingId != QLatin1String("model.raingages")) {
        t.groundMarker = true; // R39: junctions, outfalls, storage, dividers meet the ground
        t.body = routingId == QLatin1String("model.storage"); // T1
    }
    return t;
}
} // namespace

SwmmElementSymbolAdapter *SWMMModelLayer::elementSymbolAdapter(const QString &routingId)
{
    // Table of routing id → (reader, writer). Outlets bind to their own
    // symbol channel (m_outletSym); the outlet link PEN remains prefs-driven
    // (see linkPenForType case 4) but arrows/labels/renderer/persistence
    // all flow through this struct.
    struct KindBinding {
        const char *id;
        SWMMElementSymbol (SWMMModelLayer::*read)() const;
        void (SWMMModelLayer::*write)(const SWMMElementSymbol &);
    };
    static constexpr KindBinding kBindings[] = {
        {"model.junctions", &SWMMModelLayer::junctionSymbol, &SWMMModelLayer::setJunctionSymbol},
        {"model.outfalls", &SWMMModelLayer::outfallSymbol, &SWMMModelLayer::setOutfallSymbol},
        {"model.storage", &SWMMModelLayer::storageSymbol, &SWMMModelLayer::setStorageSymbol},
        {"model.dividers", &SWMMModelLayer::dividerSymbol, &SWMMModelLayer::setDividerSymbol},
        {"model.virtualjunctions", &SWMMModelLayer::virtualJunctionSymbol,
         &SWMMModelLayer::setVirtualJunctionSymbol},
        {"model.inletjunctions", &SWMMModelLayer::inletJunctionSymbol,
         &SWMMModelLayer::setInletJunctionSymbol},
        {"model.inletconnectors", &SWMMModelLayer::inletConnectorSymbol,
         &SWMMModelLayer::setInletConnectorSymbol},
        {"model.conduits", &SWMMModelLayer::conduitSymbol, &SWMMModelLayer::setConduitSymbol},
        {"model.pumps", &SWMMModelLayer::pumpSymbol, &SWMMModelLayer::setPumpSymbol},
        {"model.orifices", &SWMMModelLayer::orificeSymbol, &SWMMModelLayer::setOrificeSymbol},
        {"model.weirs", &SWMMModelLayer::weirSymbol, &SWMMModelLayer::setWeirSymbol},
        {"model.outlets", &SWMMModelLayer::outletSymbol, &SWMMModelLayer::setOutletSymbol},
        {"model.subcatchments", &SWMMModelLayer::subcatchmentSymbol,
         &SWMMModelLayer::setSubcatchmentSymbol},
        {"model.raingages", &SWMMModelLayer::rainGageSymbol, &SWMMModelLayer::setRainGageSymbol},
    };

    if (auto it = m_symbolAdapters.constFind(routingId);
        it != m_symbolAdapters.constEnd() && it.value()) {
        // Refresh the cached struct on every fetch so a freshly-mounted
        // editor never shows stale state.
        for (const auto &b : kBindings)
            if (routingId == QLatin1String(b.id)) {
                it.value()->resyncFrom((this->*b.read)());
                break;
            }
        return it.value();
    }

    for (const auto &b : kBindings) {
        if (routingId != QLatin1String(b.id))
            continue;
        auto write = b.write;
        auto *adapter = new SwmmElementSymbolAdapter(
            (this->*b.read)(), [this, write](const SWMMElementSymbol &s) { (this->*write)(s); },
            this);
        adapter->setKindTraits(kindTraitsFor(routingId));
        m_symbolAdapters.insert(routingId, adapter);
        return adapter;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Slice U-4 — styleSubjects() exposes the 12 per-kind SWMMElementSymbol
// adapters for the unified LayerStyleDialog.
//
// Adapter-ownership refactor: the subjects wrap the layer's PERSISTENT
// adapter set (elementSymbolAdapter) instead of allocating a fresh set on
// every call. One adapter per kind for the layer's lifetime means: no leak
// per dialog open, and every UI surface (dialog subjects, SingleSymbolPanel,
// kind tree) edits the same instance — which is what makes the dialog's
// Cancel snapshot/rollback authoritative.
// ---------------------------------------------------------------------------

std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>> SWMMModelLayer::styleSubjects()
{
    using openswmmvis::ui::ILayerStyleSubject;
    using openswmmvis::ui::LayerStyleSubject;

    std::vector<std::unique_ptr<ILayerStyleSubject>> out;

    auto addKind = [&](const QString &title, const QString &routingId, const QString &section) {
        if (auto *adapter = elementSymbolAdapter(routingId))
            out.push_back(std::make_unique<LayerStyleSubject>(title, adapter, routingId, section));
    };

    addKind(tr("Junctions"), QStringLiteral("model.junctions"), QStringLiteral("Nodes"));
    addKind(tr("Outfalls"), QStringLiteral("model.outfalls"), QStringLiteral("Nodes"));
    addKind(tr("Storage"), QStringLiteral("model.storage"), QStringLiteral("Nodes"));
    addKind(tr("Dividers"), QStringLiteral("model.dividers"), QStringLiteral("Nodes"));
    addKind(tr("Virtual junctions"), QStringLiteral("model.virtualjunctions"),
            QStringLiteral("Nodes"));
    addKind(tr("Inlet junctions"), QStringLiteral("model.inletjunctions"), QStringLiteral("Nodes"));
    addKind(tr("Inlet connectors"), QStringLiteral("model.inletconnectors"),
            QStringLiteral("Nodes"));
    addKind(tr("Conduits"), QStringLiteral("model.conduits"), QStringLiteral("Links"));
    addKind(tr("Pumps"), QStringLiteral("model.pumps"), QStringLiteral("Links"));
    addKind(tr("Orifices"), QStringLiteral("model.orifices"), QStringLiteral("Links"));
    addKind(tr("Weirs"), QStringLiteral("model.weirs"), QStringLiteral("Links"));
    addKind(tr("Outlets"), QStringLiteral("model.outlets"), QStringLiteral("Links"));
    addKind(tr("Subcatchments"), QStringLiteral("model.subcatchments"), QStringLiteral("Areas"));
    addKind(tr("Rain gages"), QStringLiteral("model.raingages"), QStringLiteral("Other"));

    return out;
}

// ---------------------------------------------------------------------------
// Renderer (Slice BI Phase 8.13.6.5)
// ---------------------------------------------------------------------------
//
// API additions only. The paint loop in SWMMLayerItem still reads m_*Sym
// directly; sub-phase 8.13.6.4 (deferred until Slice BB lands ColorRamp)
// will swap the paint loop to consult m_renderer instead.

OpenSWMM::Render::IFeatureRenderer *SWMMModelLayer::renderer() const
{
    return m_renderer.get();
}

void SWMMModelLayer::setRenderer(std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> r)
{
    if (!r) // contract: renderer() never returns null
        return;
    if (r.get() == m_renderer.get())
        return; // same-pointer self-assignment is a no-op
    m_renderer = std::move(r);
    emit rendererChanged();
}

// ---------------------------------------------------------------------------
// Flow-direction arrows (Slice BI Phase 8.13.8-mini, 2026-05-24)
// ---------------------------------------------------------------------------

namespace
{
/*! Subject routing id for a link kind — the arrow setters below mutate the
 *  symbol structs in place (bypassing set*Symbol), so they must resync the
 *  persistent adapters themselves.
 * @param[in] c Spatial link category.
 * @return Exact model.* symbol adapter key, empty for non-link kind. No allocation of adapters or
 *   mutation.
 */
QString linkKindRoutingId(SWMMModelLayer::Category c)
{
    switch (c) {
    case SWMMModelLayer::CatConduits:
        return QStringLiteral("model.conduits");
    case SWMMModelLayer::CatPumps:
        return QStringLiteral("model.pumps");
    case SWMMModelLayer::CatOrifices:
        return QStringLiteral("model.orifices");
    case SWMMModelLayer::CatWeirs:
        return QStringLiteral("model.weirs");
    case SWMMModelLayer::CatOutlets:
        return QStringLiteral("model.outlets");
    default:
        return QString();
    }
}
} // namespace

bool SWMMModelLayer::linkArrowsEnabled(Category c) const
{
    switch (c) {
    case CatConduits:
        return m_conduitSym.showArrows;
    case CatPumps:
        return m_pumpSym.showArrows;
    case CatOrifices:
        return m_orificeSym.showArrows;
    case CatWeirs:
        return m_weirSym.showArrows;
    case CatOutlets:
        return m_outletSym.showArrows; // Slice FX.1
    default:
        return false;
    }
}

void SWMMModelLayer::setLinkArrowsEnabled(Category c, bool enabled)
{
    SWMMElementSymbol *sym = nullptr;
    switch (c) {
    case CatConduits:
        sym = &m_conduitSym;
        break;
    case CatPumps:
        sym = &m_pumpSym;
        break;
    case CatOrifices:
        sym = &m_orificeSym;
        break;
    case CatWeirs:
        sym = &m_weirSym;
        break;
    case CatOutlets:
        sym = &m_outletSym;
        break; // Slice FX.1
    default:
        return;
    }
    if (sym->showArrows == enabled)
        return;
    sym->showArrows = enabled;
    resyncSymbolAdapter(linkKindRoutingId(c), *sym);
    emit kindSymbolChanged(linkKindRoutingId(c));
    emit repaintRequested();
}

// Slice FX.1 — per-kind arrow style getters/setters. Inline switch
// mirrors the linkArrowsEnabled/setLinkArrowsEnabled pattern above.
double SWMMModelLayer::linkArrowSize(Category c) const
{
    switch (c) {
    case CatConduits:
        return m_conduitSym.arrowSize;
    case CatPumps:
        return m_pumpSym.arrowSize;
    case CatOrifices:
        return m_orificeSym.arrowSize;
    case CatWeirs:
        return m_weirSym.arrowSize;
    case CatOutlets:
        return m_outletSym.arrowSize;
    default:
        return 10.0;
    }
}

void SWMMModelLayer::setLinkArrowSize(Category c, double pixels)
{
    SWMMElementSymbol *sym = nullptr;
    switch (c) {
    case CatConduits:
        sym = &m_conduitSym;
        break;
    case CatPumps:
        sym = &m_pumpSym;
        break;
    case CatOrifices:
        sym = &m_orificeSym;
        break;
    case CatWeirs:
        sym = &m_weirSym;
        break;
    case CatOutlets:
        sym = &m_outletSym;
        break;
    default:
        return;
    }
    if (sym->arrowSize == pixels)
        return;
    sym->arrowSize = pixels;
    resyncSymbolAdapter(linkKindRoutingId(c), *sym);
    emit kindSymbolChanged(linkKindRoutingId(c));
    emit repaintRequested();
}

double SWMMModelLayer::linkArrowWidth(Category c) const
{
    switch (c) {
    case CatConduits:
        return m_conduitSym.arrowWidth;
    case CatPumps:
        return m_pumpSym.arrowWidth;
    case CatOrifices:
        return m_orificeSym.arrowWidth;
    case CatWeirs:
        return m_weirSym.arrowWidth;
    case CatOutlets:
        return m_outletSym.arrowWidth;
    default:
        return 12.0;
    }
}

void SWMMModelLayer::setLinkArrowWidth(Category c, double pixels)
{
    SWMMElementSymbol *sym = nullptr;
    switch (c) {
    case CatConduits:
        sym = &m_conduitSym;
        break;
    case CatPumps:
        sym = &m_pumpSym;
        break;
    case CatOrifices:
        sym = &m_orificeSym;
        break;
    case CatWeirs:
        sym = &m_weirSym;
        break;
    case CatOutlets:
        sym = &m_outletSym;
        break;
    default:
        return;
    }
    if (sym->arrowWidth == pixels)
        return;
    sym->arrowWidth = pixels;
    resyncSymbolAdapter(linkKindRoutingId(c), *sym);
    emit kindSymbolChanged(linkKindRoutingId(c));
    emit repaintRequested();
}

QColor SWMMModelLayer::linkArrowColor(Category c) const
{
    switch (c) {
    case CatConduits:
        return m_conduitSym.arrowColor;
    case CatPumps:
        return m_pumpSym.arrowColor;
    case CatOrifices:
        return m_orificeSym.arrowColor;
    case CatWeirs:
        return m_weirSym.arrowColor;
    case CatOutlets:
        return m_outletSym.arrowColor;
    default:
        return QColor(34, 34, 34);
    }
}

void SWMMModelLayer::setLinkArrowColor(Category c, const QColor &col)
{
    if (!col.isValid())
        return;
    SWMMElementSymbol *sym = nullptr;
    switch (c) {
    case CatConduits:
        sym = &m_conduitSym;
        break;
    case CatPumps:
        sym = &m_pumpSym;
        break;
    case CatOrifices:
        sym = &m_orificeSym;
        break;
    case CatWeirs:
        sym = &m_weirSym;
        break;
    case CatOutlets:
        sym = &m_outletSym;
        break;
    default:
        return;
    }
    if (sym->arrowColor == col)
        return;
    sym->arrowColor = col;
    resyncSymbolAdapter(linkKindRoutingId(c), *sym);
    emit kindSymbolChanged(linkKindRoutingId(c));
    emit repaintRequested();
}

bool SWMMModelLayer::linkArrowOnlyWhenFlowPos(Category c) const
{
    switch (c) {
    case CatConduits:
        return m_conduitSym.arrowOnlyWhenFlowPos;
    case CatPumps:
        return m_pumpSym.arrowOnlyWhenFlowPos;
    case CatOrifices:
        return m_orificeSym.arrowOnlyWhenFlowPos;
    case CatWeirs:
        return m_weirSym.arrowOnlyWhenFlowPos;
    case CatOutlets:
        return m_outletSym.arrowOnlyWhenFlowPos;
    default:
        return false;
    }
}

void SWMMModelLayer::setLinkArrowOnlyWhenFlowPos(Category c, bool onlyPos)
{
    SWMMElementSymbol *sym = nullptr;
    switch (c) {
    case CatConduits:
        sym = &m_conduitSym;
        break;
    case CatPumps:
        sym = &m_pumpSym;
        break;
    case CatOrifices:
        sym = &m_orificeSym;
        break;
    case CatWeirs:
        sym = &m_weirSym;
        break;
    case CatOutlets:
        sym = &m_outletSym;
        break;
    default:
        return;
    }
    if (sym->arrowOnlyWhenFlowPos == onlyPos)
        return;
    sym->arrowOnlyWhenFlowPos = onlyPos;
    resyncSymbolAdapter(linkKindRoutingId(c), *sym);
    emit kindSymbolChanged(linkKindRoutingId(c));
    emit repaintRequested();
}

double SWMMModelLayer::linkFlow(int linkIdx) const
{
    if (!m_engine || linkIdx < 0)
        return 0.0;
    double v = 0.0;
    if (swmm_link_get_flow(m_engine, linkIdx, &v) != 0)
        return 0.0;
    return v;
}

// ---------------------------------------------------------------------------
// Per-kind renderer plumbing (Slice BI-MK.1 / BI-MK.LT, 2026-05-24)
// ---------------------------------------------------------------------------

QString SWMMModelLayer::kindKey(Category c)
{
    switch (c) {
    case CatJunctions:
        return QStringLiteral("Junctions");
    case CatOutfalls:
        return QStringLiteral("Outfalls");
    case CatStorage:
        return QStringLiteral("Storage");
    case CatDividers:
        return QStringLiteral("Dividers");
    case CatConduits:
        return QStringLiteral("Conduits");
    case CatPumps:
        return QStringLiteral("Pumps");
    case CatOrifices:
        return QStringLiteral("Orifices");
    case CatWeirs:
        return QStringLiteral("Weirs");
    case CatOutlets:
        return QStringLiteral("Outlets");
    case CatSubcatchments:
        return QStringLiteral("Subcatchments");
    case CatRainGages:
        return QStringLiteral("RainGages");
    case NumCategories:
        break;
    }
    return {};
}

namespace
{
/** The element types' renderers, types with elements first (they are the legend's rows). */
QList<OpenSWMM::Render::IFeatureRenderer *> kindRenderersOf(const SWMMModelLayer *layer)
{
    QList<OpenSWMM::Render::IFeatureRenderer *> withElements, others;
    for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i) {
        const auto c = static_cast<SWMMModelLayer::Category>(i);
        (layer->categoryCount(c) > 0 ? withElements : others).append(layer->kindRenderer(c));
    }
    return withElements + others;
}
} // namespace

bool SWMMModelLayer::legendNumberFormat(OpenSWMM::Render::NumberLabelFormat *out) const
{
    return legendNumberFormatOf(kindRenderersOf(this), out);
}

bool SWMMModelLayer::setLegendNumberFormat(const OpenSWMM::Render::NumberLabelFormat &f)
{
    return setLegendNumberFormatOn(kindRenderersOf(this), f);
}

OpenSWMM::Render::IFeatureRenderer *SWMMModelLayer::kindRenderer(Category c) const
{
    const size_t idx = static_cast<size_t>(c);
    if (idx >= m_kindRenderers.size())
        return nullptr;
    return m_kindRenderers[idx].get();
}

// ----- X4: legend-as-editor facade ----------------------------------------

namespace
{
// Kind-qualified legend class key: "<kindKey><innerClassKey>". The
// unit-separator never appears in renderer class keys, so the split is
// unambiguous even when the inner key is empty.
const QChar kKindClassSep = QChar(0x1F); // ASCII unit separator
} // namespace

// Decode an X4 legend class key back to (Category, innerClassKey). Returns
// false when the key isn't kind-qualified or the kind is unknown.
bool SWMMModelLayer::decodeLegendClassKey(const QString &key, Category *catOut,
                                          QString *innerOut) const
{
    const int sep = key.indexOf(kKindClassSep);
    if (sep < 0)
        return false;
    const QString kk = key.left(sep);
    for (int i = 0; i < static_cast<int>(NumCategories); ++i) {
        const Category c = static_cast<Category>(i);
        if (kindKey(c) == kk) {
            if (catOut)
                *catOut = c;
            if (innerOut)
                *innerOut = key.mid(sep + 1);
            return true;
        }
    }
    return false;
}

QList<OpenSWMM::Render::LegendSymbolItem> SWMMModelLayer::legendSymbolItems() const
{
    QList<OpenSWMM::Render::LegendSymbolItem> out;
    for (int i = 0; i < static_cast<int>(NumCategories); ++i) {
        const Category c = static_cast<Category>(i);
        if (categoryCount(c) <= 0)
            continue; // skip empty kinds
        auto *r = kindRenderer(c);
        if (!r)
            continue;
        const QString kk = kindKey(c);
        for (OpenSWMM::Render::LegendSymbolItem item : r->legendSymbolItems()) {
            const QString innerLabel = !item.userLabel.isEmpty() ? item.userLabel : item.label;
            item.userLabel = innerLabel.isEmpty() ? kk : kk + QStringLiteral(" / ") + innerLabel;
            // Kind-qualify the class key so edits route back to this kind.
            item.classKey = kk + kKindClassSep + item.classKey;
            out.append(item);
        }
    }
    if (m_engine) {
        for (int i = 0; i < swmm_node_count(m_engine); ++i) {
            int control = -1;
            double saturation = 0.0;
            swmm_node_get_lid(m_engine, i, &control, &saturation);
            if (control < 0)
                continue;
            OpenSWMM::Render::LegendSymbolItem item;
            item.label = tr("LID storage (green leaf badge)");
            auto symbol = m_storageSym;
            symbol.fillColor = QColor("#66ba69");
            symbol.outlineColor = QColor("#176b35");
            item.symbol = styleFromElementSymbol(symbol, CatStorage);
            out.append(item);
            break;
        }
    }
    return out;
}

bool SWMMModelLayer::supportsClassEdit(OpenSWMM::Render::ClassEditKind kind) const
{
    for (int i = 0; i < static_cast<int>(NumCategories); ++i) {
        if (auto *r = kindRenderer(static_cast<Category>(i)); r && r->supportsClassEdit(kind))
            return true;
    }
    return false;
}

QColor SWMMModelLayer::colorForClass(const QString &classKey) const
{
    Category c;
    QString inner;
    if (!decodeLegendClassKey(classKey, &c, &inner))
        return {};
    auto *r = kindRenderer(c);
    return r ? r->colorForClass(inner) : QColor{};
}

void SWMMModelLayer::setColorForClass(const QString &classKey, const QColor &color)
{
    Category c;
    QString inner;
    if (!decodeLegendClassKey(classKey, &c, &inner))
        return;
    auto *r = kindRenderer(c);
    if (!r)
        return;
    // Clone → mutate → reinstall via the canonical setKindRenderer path. That
    // path writes a SingleSymbol edit back to the legacy SWMMElementSymbol
    // struct the bucketed painter reads, rebuilds the per-feature override
    // cache for classified renderers, and emits repaint — so the edit shows
    // up regardless of which kind of renderer the class belongs to.
    auto fresh = r->clone();
    fresh->setColorForClass(inner, color);
    setKindRenderer(c, std::move(fresh));
}

qreal SWMMModelLayer::sizeForClass(const QString &classKey) const
{
    Category c;
    QString inner;
    if (!decodeLegendClassKey(classKey, &c, &inner))
        return -1.0;
    auto *r = kindRenderer(c);
    return r ? r->sizeForClass(inner) : -1.0;
}

void SWMMModelLayer::setSizeForClass(const QString &classKey, qreal size)
{
    Category c;
    QString inner;
    if (!decodeLegendClassKey(classKey, &c, &inner))
        return;
    auto *r = kindRenderer(c);
    if (!r)
        return;
    auto fresh = r->clone();
    fresh->setSizeForClass(inner, size);
    setKindRenderer(c, std::move(fresh)); // struct write-back + override rebuild + repaint
}

void SWMMModelLayer::setKindRenderer(Category c,
                                     std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> r)
{
    if (!r)
        return;
    const size_t idx = static_cast<size_t>(c);
    if (idx >= m_kindRenderers.size())
        return;

    // When the new renderer is a SingleSymbol, write its color / outline /
    // size back to the legacy SWMMElementSymbol field for that kind so the
    // existing bucketed paint loop reflects the change. For Graduated /
    // Categorized / Rule-based renderers, we just store; canvas paint stays
    // at the prior single-symbol look until the Phase 8.13.6.4 refactor
    // routes paint through symbolFor().
    if (auto *ssr = dynamic_cast<OpenSWMM::Render::SingleSymbolRenderer *>(r.get())) {
        const SymbolStyle &style = ssr->symbol();
        switch (c) {
        case CatJunctions:
            setJunctionSymbol(elementSymbolFromStyle(style, m_junctionSym));
            break;
        case CatOutfalls:
            setOutfallSymbol(elementSymbolFromStyle(style, m_outfallSym));
            break;
        case CatStorage:
            setStorageSymbol(elementSymbolFromStyle(style, m_storageSym));
            break;
        case CatDividers:
            setDividerSymbol(elementSymbolFromStyle(style, m_dividerSym));
            break;
        case CatConduits:
            setConduitSymbol(elementSymbolFromStyle(style, m_conduitSym));
            break;
        case CatPumps:
            setPumpSymbol(elementSymbolFromStyle(style, m_pumpSym));
            break;
        case CatOrifices:
            setOrificeSymbol(elementSymbolFromStyle(style, m_orificeSym));
            break;
        case CatWeirs:
            setWeirSymbol(elementSymbolFromStyle(style, m_weirSym));
            break;
        case CatOutlets:
            setOutletSymbol(elementSymbolFromStyle(style, m_outletSym));
            break;
        case CatSubcatchments:
            setSubcatchmentSymbol(elementSymbolFromStyle(style, m_subcatchSym));
            break;
        case CatRainGages:
            setRainGageSymbol(elementSymbolFromStyle(style, m_gageSym));
            break;
        case NumCategories:
            break;
        }
    }

    m_kindRenderers[idx] = std::move(r);

    // M1 — the per-kind renderer just changed; mark the RuleList stale so the
    // next ruleList() (next dialog open) rebuilds from the live renderers and
    // reflects this edit instead of a frozen mirror.
    m_ruleListDirty = true;

    // Phase 8.13.6.4 + 8.13.43-α — rebuildKindFeatureColors decides on its
    // own whether overrides are active: it samples the renderer's output
    // for every feature and flags overrides when per-feature color OR
    // per-feature size varies (covering both Graduated/Categorized and
    // SingleSymbol with data-defined size).
    rebuildKindFeatureColors(c);

    emit rendererChanged();
    emit repaintRequested();
}

// ─── Slice B.4 — Rule Model mirror over per-kind renderers ─────────────

OpenSWMM::Render::RuleList *SWMMModelLayer::ruleList()
{
    if (!m_ruleList || m_ruleListDirty)
        buildRuleListLazy(); // (re)build from the live per-kind renderers
    return m_ruleList.get();
}

const OpenSWMM::Render::RuleList *SWMMModelLayer::ruleList() const
{
    if (!m_ruleList || m_ruleListDirty)
        buildRuleListLazy();
    return m_ruleList.get();
}

// ---------------------------------------------------------------------------
// Slice DM.3 — IAttributeProvider
// ---------------------------------------------------------------------------
//
// Returns the static engine fields a user can theme by, per category.
// Canonical names follow the SWMM .inp convention so they round-trip
// through the project file unchanged. Display strings carry units.
// All entries are isDynamic=false — statics don't change per
// animation frame. The list is the minimum useful set for the near-
// term theming demo (RENDERING_DIALOG_DEMO_PLAN.md §7); engine fields
// not covered here (e.g. shape geometry sub-fields) can be appended
// without changing call sites.

QVector<OpenSWMM::Render::AttributeField>
SWMMModelLayer::availableAttributes(OpenSWMMVis::SwmmCategory cat) const
{
    using OpenSWMM::Render::AttributeField;

    // The engine holds these in the project's units; name them so.
    const UnitSystem *units = m_units ? m_units.data() : UnitSystem::instance();
    const QString length = units ? units->lengthLabel() : QString();
    const QString area = units ? units->areaLabel() : QString();
    const QString lengthSquared = length + QStringLiteral("²");
    auto make = [](const char *name, const char *display, const QString &unit,
                   QMetaType::Type type = QMetaType::Double) -> AttributeField {
        AttributeField f;
        f.name = QString::fromLatin1(name);
        f.displayName = unit.isEmpty()
                            ? QString::fromLatin1(display)
                            : QStringLiteral("%1 (%2)").arg(QLatin1String(display), unit);
        f.type = type;
        f.isDynamic = false;
        f.unit = unit;
        return f;
    };

    QVector<AttributeField> out;
    switch (cat) {
    case CatJunctions:
    case CatOutfalls:
    case CatStorage:
    case CatDividers:
        out.append(make("invertElev", "invert elevation", length));
        out.append(make("maxDepth", "max depth", length));
        out.append(make("initDepth", "initial depth", length));
        out.append(make("surfaceArea", "surface area", lengthSquared));
        if (cat == CatJunctions)
            out.append(make("storageArea", "junction storage area", lengthSquared));
        out.append(make("tag", "tag", QString(), QMetaType::QString));
        break;
    case CatConduits:
    case CatPumps:
    case CatOrifices:
    case CatWeirs:
    case CatOutlets:
        out.append(make("length", "length", length));
        out.append(make("slope", "slope", QString()));
        out.append(make("roughness", "roughness", QString()));
        out.append(make("maxDepth", "max depth", length));
        out.append(make("diameter", "diameter", length));
        out.append(make("inletOffset", "inlet offset", length));
        out.append(make("outletOffset", "outlet offset", length));
        out.append(make("tag", "tag", QString(), QMetaType::QString));
        break;
    case CatSubcatchments:
        out.append(make("area", "area", area));
        out.append(make("width", "width", length));
        out.append(make("slope", "slope", QString()));
        out.append(make("impervPct", "% impervious", QString()));
        out.back().unit = QStringLiteral("%");
        out.append(make("nImperv", "Manning n (imperv)", QString()));
        out.append(make("nPerv", "Manning n (perv)", QString()));
        out.append(make("tag", "tag", QString(), QMetaType::QString));
        break;
    case CatRainGages:
        // No per-feature engine fields surfaced today.
        break;
    default:
        break;
    }
    if (auto *flags = const_cast<SWMMModelLayer *>(this)->ensureUserFlagsModel()) {
        using FlagType = openswmmvis::ui::UserFlagsModel::FlagType;
        for (const auto &def : flags->defs()) {
            AttributeField field;
            field.name = QStringLiteral("uf:") + def.name;
            field.displayName = tr("User flag: %1").arg(def.name);
            switch (def.type) {
            case FlagType::Boolean:
                field.type = QMetaType::Bool;
                break;
            case FlagType::Integer:
                field.type = QMetaType::LongLong;
                break;
            case FlagType::Real:
                field.type = QMetaType::Double;
                break;
            case FlagType::String:
                field.type = QMetaType::QString;
                break;
            }
            out.append(field);
        }
    }
    out.append(openswmmvis::extensionAttributeFields(this, cat));
    return out;
}

void SWMMModelLayer::buildRuleListLazy() const
{
    // Const-correctness: m_ruleList is `mutable`. The lazy build is
    // semantically observable but doesn't alter the layer's painted
    // output — the RuleList mirrors current renderer state.
    auto *self = const_cast<SWMMModelLayer *>(this);
    m_ruleList = std::make_unique<OpenSWMM::Render::RuleList>(self);
    // M1 — this build reflects the current per-kind renderers, so it is no
    // longer stale. (Replacing m_ruleList frees any prior list; callers only
    // hold the pointer for a single dialog session, between which a rebuild
    // is safe.)
    m_ruleListDirty = false;

    // Append one Rule per Category. Each Rule's name is the stable
    // kindKey string ("Junctions", "Outfalls", ...). The Rule owns a
    // clone of the matching kindRenderer so the dialog can edit it
    // independently of the live paint-time renderer.
    for (int i = 0; i < NumCategories; ++i) {
        const Category c = static_cast<Category>(i);
        OpenSWMM::Render::IFeatureRenderer *src =
            (i < static_cast<int>(m_kindRenderers.size()))
                ? m_kindRenderers[static_cast<size_t>(i)].get()
                : nullptr;
        std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> cloned =
            src ? src->clone() : std::make_unique<OpenSWMM::Render::SingleSymbolRenderer>();
        auto *rule = m_ruleList->append(
            std::make_unique<OpenSWMM::Render::Rule>(kindKey(c), std::move(cloned)));

        // Rule-side renderer swaps propagate back to the layer through
        // attachRuleToKind → applyRuleToKind, the same hook the Style
        // Manager's in-place reload path uses (feedback C1).
        self->attachRuleToKind(rule, c);
    }

    // Feedback C1 — RuleListIO::load repopulates THIS list in place
    // (clear + fromJson), replacing every Rule object. The fresh Rules
    // carried no hooks, so the loaded renderers never reached the painter,
    // and the next ruleList() rebuilt the list from the untouched live
    // renderers and discarded the applied style. Connected after the loop
    // above so the initial appends don't re-install their own clones.
    QObject::connect(m_ruleList.get(), &OpenSWMM::Render::RuleList::ruleListChanged, self,
                     &SWMMModelLayer::onRuleListRepopulated);
}

void SWMMModelLayer::attachRuleToKind(OpenSWMM::Render::Rule *rule, Category c)
{
    if (!rule || rule->property("swmmvis.kindAttached").toBool())
        return;
    rule->setProperty("swmmvis.kindAttached", true);
    QObject::connect(rule, &OpenSWMM::Render::Rule::rendererReplaced, this,
                     [this, c, rule]() { applyRuleToKind(rule, c); });
}

void SWMMModelLayer::applyRuleToKind(OpenSWMM::Render::Rule *rule, Category c)
{
    // Push the Rule's renderer onto the layer via setKindRenderer with a
    // fresh clone. This keeps the legacy paint-time override caches +
    // signal dispatch intact.
    //
    // Slice SS.4 — also back-propagate single-symbol attribute edits onto
    // the matching legacy SWMMElementSymbol so the painter (which still
    // reads m_*Sym for fill / outline / markerShape / labels / arrows)
    // renders the change. No-op when the renderer isn't SingleSymbol —
    // Graduated / Categorized modes feed the painter via the per-feature
    // override caches instead (see plan §4.5).
    if (!rule)
        return;
    if (auto *r = rule->renderer()) {
        // Classify the Rule's own renderer in place so the editor — which
        // reads the Rule's renderer (currentRenderer()) — sees the
        // data-derived breaks + range. The clone below then inherits them,
        // so paint + dialog stay in lockstep.
        if (auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(r))
            classifyGraduatedIfNeeded(c, g);
        setKindRenderer(c, r->clone());
    }

    // Slice SS.4 — back-propagate to legacy struct.
    using L = SWMMModelLayer;
    auto applyAndWrite = [&](auto getter, auto setter) {
        SWMMElementSymbol sym = (this->*getter)();
        backPropRuleSymbolToElement(rule, c, sym);
        (this->*setter)(sym);
    };
    switch (c) {
    case L::CatJunctions:
        applyAndWrite(&L::junctionSymbol, &L::setJunctionSymbol);
        break;
    case L::CatOutfalls:
        applyAndWrite(&L::outfallSymbol, &L::setOutfallSymbol);
        break;
    case L::CatStorage:
        applyAndWrite(&L::storageSymbol, &L::setStorageSymbol);
        break;
    case L::CatDividers:
        applyAndWrite(&L::dividerSymbol, &L::setDividerSymbol);
        break;
    case L::CatConduits:
        applyAndWrite(&L::conduitSymbol, &L::setConduitSymbol);
        break;
    case L::CatPumps:
        applyAndWrite(&L::pumpSymbol, &L::setPumpSymbol);
        break;
    case L::CatOrifices:
        applyAndWrite(&L::orificeSymbol, &L::setOrificeSymbol);
        break;
    case L::CatWeirs:
        applyAndWrite(&L::weirSymbol, &L::setWeirSymbol);
        break;
    case L::CatOutlets:
        // Outlets have their own symbol channel now — the whole struct
        // (incl. the arrow fields the per-kind arrow paint reads from
        // m_outletSym) writes through setOutletSymbol.
        applyAndWrite(&L::outletSymbol, &L::setOutletSymbol);
        break;
    case L::CatSubcatchments:
        applyAndWrite(&L::subcatchmentSymbol, &L::setSubcatchmentSymbol);
        break;
    case L::CatRainGages:
        applyAndWrite(&L::rainGageSymbol, &L::setRainGageSymbol);
        break;
    default:
        break;
    }
}

void SWMMModelLayer::onRuleListRepopulated()
{
    if (!m_ruleList)
        return;
    bool applied = false;
    for (int i = 0; i < m_ruleList->count(); ++i) {
        auto *rule = m_ruleList->at(i);
        if (!rule || rule->property("swmmvis.kindAttached").toBool())
            continue;
        for (int k = 0; k < NumCategories; ++k) {
            const Category c = static_cast<Category>(k);
            if (rule->name() != kindKey(c))
                continue; // foreign rule: leave it
            attachRuleToKind(rule, c);
            applyRuleToKind(rule, c);
            applied = true;
            break;
        }
    }
    // The list now mirrors the live renderers exactly, so the next
    // ruleList() must not rebuild over the style that was just applied.
    if (applied)
        m_ruleListDirty = false;
}

bool SWMMModelLayer::kindUsesOverrides(Category c) const
{
    if (c < 0 || c >= NumCategories)
        return false;
    return m_kindUsesOverrides[c];
}

QColor SWMMModelLayer::featureColor(Category c, int idx) const
{
    if (c < 0 || c >= NumCategories)
        return {};
    const auto &v = m_kindFeatureColors[c];
    if (idx < 0 || idx >= v.size())
        return {};
    return v[idx];
}

double SWMMModelLayer::featureSize(Category c, int idx) const
{
    if (c < 0 || c >= NumCategories)
        return -1.0;
    const auto &v = m_kindFeatureSizes[c];
    if (idx < 0 || idx >= v.size())
        return -1.0;
    return v[idx]; // negative sentinel = no override
}

int SWMMModelLayer::featureShape(Category c, int idx) const
{
    if (c < 0 || c >= NumCategories)
        return -1;
    const auto &v = m_kindFeatureShapes[c];
    if (idx < 0 || idx >= v.size())
        return -1;
    return v[idx]; // -1 sentinel = no override
}

double SWMMModelLayer::featureOffset(Category c, int idx) const
{
    if (c < 0 || c >= NumCategories)
        return 0.0;
    const auto &v = m_kindFeatureOffsets[c];
    if (idx < 0 || idx >= v.size())
        return 0.0;
    return v[idx]; // 0.0 = no override
}

bool SWMMModelLayer::kindHasAnyOffset(Category c) const
{
    if (c < 0 || c >= NumCategories)
        return false;
    return m_kindHasAnyOffset[c];
}

void SWMMModelLayer::classifyGraduatedIfNeeded(Category c, OpenSWMM::Render::GraduatedRenderer *g)
{
    if (!g)
        return;

    const int n = categoryCount(c);
    if (n <= 0)
        return;

    // Gather one static attribute across this kind's features. Model fields
    // are static (invertElev, diameter, length, …); identifyForDisplay returns
    // them (offsets in the LINK_OFFSETS convention). A dynamic results name
    // (e.g. "depth") simply isn't present here, so samples stay empty —
    // dynamic classification is the results layer's job.
    auto sampleAttr = [&](const QString &attr) {
        QVector<double> samples;
        samples.reserve(n);
        for (int i = 0; i < n; ++i) {
            const QVariant v =
                identifyForDisplay(objectNameAt(c, i), kindBitForCategory(c)).value(attr);
            bool ok = false;
            const double dv = v.toDouble(&ok);
            if (ok && std::isfinite(dv))
                samples.push_back(dv);
        }
        return samples;
    };

    // Classify only when breaks are absent (a fresh renderer, or after the
    // editor's clearBreaks / setBinner request a re-classify).
    if (g->lastBreaks().isEmpty() && !g->classifyAttribute().isEmpty())
        OpenSWMM::Render::GraduatedRenderer::classifyIfNeeded(g,
                                                              sampleAttr(g->classifyAttribute()));

    // Independent size attribute — derive its value range once (invalidated
    // by setSizeAttribute) so sizeForValue/widthForValue can normalize.
    if (g->sizeAxisIndependent() && !g->sizeValueRangeValid()) {
        const QVector<double> samples = sampleAttr(g->sizeAttribute());
        double mn = std::numeric_limits<double>::infinity();
        double mx = -std::numeric_limits<double>::infinity();
        for (double v : samples) {
            mn = std::min(mn, v);
            mx = std::max(mx, v);
        }
        if (mx > mn)
            g->setSizeValueRange(mn, mx);
    }
}

void SWMMModelLayer::rebuildKindFeatureColors(Category c)
{
    if (c < 0 || c >= NumCategories)
        return;
    m_kindFeatureColors[c].clear();
    m_kindFeatureSizes[c].clear();
    m_kindFeatureShapes[c].clear(); // M3
    m_kindUsesOverrides[c] = false;

    auto *r = kindRenderer(c);
    if (!r)
        return;
    // Data-derive Graduated breaks + range from the kind's own attribute
    // values before sampling per-feature colors. Without this the renderer
    // stays at its default range ([0,1]) and every feature clamps into one
    // bin. No-op once classified (the editor clears breaks to re-classify).
    if (auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(r))
        classifyGraduatedIfNeeded(c, g);
    // Slice BI Phase 8.13.43-α — even a SingleSymbol renderer may carry a
    // data-defined size override; only short-circuit when the renderer is
    // a Single WITHOUT data-defined size. We detect by sampling the
    // symbolFor output for feature 0 below — if the resolved size differs
    // across two probe features, we know an override is active.
    const bool isSingle = (r->rendererId() == QStringLiteral("single"));

    const int n = categoryCount(c);
    if (n <= 0)
        return;

    // Slice FX.2 — cache is indexed by **SoA index** (m_nodes / m_links /
    // m_catchments / m_gages), not by per-category row. The painter
    // builds buckets using SoA indices (see swmmlayeritem.cpp), so the
    // lookup has to match. Previously the cache was sized to the
    // per-category count and indexed by the kind-row iteration variable
    // `i`, which caused size-by-attribute to silently miss every node
    // beyond the first few junctions (and corrupt other categories'
    // lookups by aliasing the same indices).
    int soaSize = 0;
    switch (c) {
    case CatJunctions:
    case CatOutfalls:
    case CatStorage:
    case CatDividers:
        soaSize = m_nodes.size();
        break;
    case CatConduits:
    case CatPumps:
    case CatOrifices:
    case CatWeirs:
    case CatOutlets:
        soaSize = m_links.size();
        break;
    case CatSubcatchments:
        soaSize = m_catchments.size();
        break;
    case CatRainGages:
        soaSize = m_gages.size();
        break;
    default:
        return;
    }

    m_kindFeatureColors[c].resize(soaSize);
    m_kindFeatureSizes[c].resize(soaSize);
    m_kindFeatureSizes[c].fill(-1.0); // -1 sentinel = no override
    // Slice Z.5b-paint-graduated — per-feature line offset cache.
    // Default 0 = no offset; populated from symbolFor below.
    m_kindFeatureOffsets[c].resize(soaSize);
    m_kindFeatureOffsets[c].fill(0.0);
    m_kindHasAnyOffset[c] = false;
    // M3 — per-feature marker shape (-1 sentinel = use the kind base shape).
    m_kindFeatureShapes[c].resize(soaSize);
    m_kindFeatureShapes[c].fill(-1);

    using OpenSWMM::Render::FeatureRef;
    const QString kind = kindKey(c);

    auto soaIndexFor = [&](int row) -> int {
        switch (c) {
        case CatJunctions:
        case CatOutfalls:
        case CatStorage:
        case CatDividers: {
            const auto &b = m_nodesByType[int(c) - int(CatJunctions)];
            return (row < b.size()) ? b[row] : -1;
        }
        case CatConduits:
        case CatPumps:
        case CatOrifices:
        case CatWeirs:
        case CatOutlets: {
            const auto &b = m_linksByType[int(c) - int(CatConduits)];
            return (row < b.size()) ? b[row] : -1;
        }
        case CatSubcatchments:
            return row; // single SoA
        case CatRainGages:
            return row;
        default:
            return -1;
        }
    };

    bool anyColorOverride = false;
    bool anySizeOverride = false;
    double firstSize = -1.0;
    for (int i = 0; i < n; ++i) {
        const int soa = soaIndexFor(i);
        if (soa < 0 || soa >= soaSize)
            continue;

        const QString name = objectNameAt(c, i);
        const QVariantMap attrs = identifyForDisplay(name, kindBitForCategory(c));

        FeatureRef ref;
        ref.layerId = QStringLiteral("swmm_model");
        ref.featureIndex = soa; // pass SoA index so renderers can correlate
        ref.categoryHint = kind;

        const auto style = r->symbolFor(ref, attrs);
        QColor col;
        double sz = -1.0;
        // A Graduated renderer drives geometry ONLY through its explicit
        // output axes; its base symbol is an archetype skeleton (gap A1.3)
        // whose size/width/shape placeholders are NOT user intent and must
        // not shadow the kind's style knobs. SingleSymbol / Categorized
        // symbols are user-authored, so theirs remain authoritative.
        const auto *gR = dynamic_cast<const OpenSWMM::Render::GraduatedRenderer *>(r);
        const bool sizeAuthoritative = !gR || gR->outputSizeEnabled() || gR->outputWidthEnabled();
        const bool shapeAuthoritative = !gR;
        if (!style.layers.isEmpty()) {
            const auto &props = style.layers.first().props;

            // Accept the adapter's "fillColor" (QColor variant) or the
            // renderer/regen "color" (hex string) — see propColor.
            if (const QColor parsed = propColor(props, "fillColor", "color"); parsed.isValid())
                col = parsed;
            // Extract per-feature size if the renderer wrote one (Graduated
            // with outputSizeEnabled or SingleSymbol with sizeData set).
            if (sizeAuthoritative) {
                QVariant sv = props.value(QStringLiteral("size"));
                if (!sv.isValid())
                    sv = props.value(QStringLiteral("width"));
                bool ok = false;
                const double v = sv.toDouble(&ok);
                if (ok && v > 0.0)
                    sz = v;
            }

            // Slice Z.5b-paint-graduated — per-feature line offset (px).
            // Only meaningful when the symbol layer is a line kind, but
            // the prop value carries through unchanged for non-line
            // kinds so we don't gate here.
            const QVariant ov = props.value(QStringLiteral("offsetPx"));
            if (ov.isValid()) {
                bool oOk = false;
                const double ovd = ov.toDouble(&oOk);
                if (oOk && std::abs(ovd) > 1e-12) {
                    m_kindFeatureOffsets[c][soa] = ovd;
                    m_kindHasAnyOffset[c] = true;
                }
            }

            // M3 — per-feature marker shape (Categorized / Rule-based vary it).
            // propShape accepts an int (adapter) or a token string (regen).
            // Skipped for Graduated — shape is not a graduated output axis,
            // so the skeleton's Circle placeholder must not shadow the
            // kind's configured shape.
            if (shapeAuthoritative) {
                if (const int sh = propShape(props); sh >= 0)
                    m_kindFeatureShapes[c][soa] = sh;
            }
        }
        m_kindFeatureColors[c][soa] = col;
        m_kindFeatureSizes[c][soa] = sz;

        if (col.isValid())
            anyColorOverride = true;
        if (i == 0)
            firstSize = sz;
        else if (sz > 0.0 && (firstSize < 0.0 || std::abs(sz - firstSize) > 1e-6))
            anySizeOverride = true;
    }

    // Mark overrides active when either a non-single renderer produced
    // distinct per-feature output, OR a single renderer with sizeData
    // produced varying sizes. Single-without-overrides falls back to the
    // legacy bucketed paint path.
    if (!isSingle) {
        m_kindUsesOverrides[c] = true;
    } else if (anySizeOverride) {
        // SingleSymbol + data-defined size — clear the color cache so the
        // painter uses the legacy color but per-feature size.
        m_kindFeatureColors[c].fill(QColor());
        m_kindUsesOverrides[c] = true;
    } else {
        // SingleSymbol without overrides → drop the caches entirely.
        m_kindFeatureColors[c].clear();
        m_kindFeatureSizes[c].clear();
        m_kindFeatureShapes[c].clear(); // M3
    }
    (void)anyColorOverride; // reserved for future smarter routing
}

void SWMMModelLayer::resetKindRendererToDefaults(Category c)
{
    const size_t idx = static_cast<size_t>(c);
    if (idx >= m_kindRenderers.size())
        return;

    // Re-seed from the current legacy m_*Sym fields (which themselves
    // hold the compile-time factory defaults until the user edits them).
    // The dialog's "Reset Kind to Defaults" button hits this path.
    SWMMElementSymbol seed;
    switch (c) {
    case CatJunctions:
        seed = m_junctionSym;
        break;
    case CatOutfalls:
        seed = m_outfallSym;
        break;
    case CatStorage:
        seed = m_storageSym;
        break;
    case CatDividers:
        seed = m_dividerSym;
        break;
    case CatConduits:
        seed = m_conduitSym;
        break;
    case CatPumps:
        seed = m_pumpSym;
        break;
    case CatOrifices:
        seed = m_orificeSym;
        break;
    case CatWeirs:
        seed = m_weirSym;
        break;
    case CatOutlets: {
        SWMMElementSymbol outletDefault;
        outletDefault.fillColor = QColor(140, 100, 60);
        outletDefault.outlineWidth = 1.5;
        seed = outletDefault;
        break;
    }
    case CatSubcatchments:
        seed = m_subcatchSym;
        break;
    case CatRainGages:
        seed = m_gageSym;
        break;
    case NumCategories:
        return;
    }
    m_kindRenderers[idx] = makeSingleSymbolRenderer(seed, c);
    emit rendererChanged();
    emit repaintRequested();
}

// ---------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------

QStringList SWMMModelLayer::selectedElementNames() const
{
    return m_selectedNames;
}

void SWMMModelLayer::setSelectedElements(const QVector<SelectedElement> &sel)
{
    if (sel == m_selectedElements)
        return;
    QElapsedTimer t;
    t.start();
    m_selectedElements = sel;
    // Derived mirrors: ordered names for legacy readers + the signal
    // payload, per-name kind mask for the O(1) flag rebuild.
    m_selectedNames.clear();
    m_selectedNames.reserve(sel.size());
    m_selectedKindMask.clear();
    m_selectedKindMask.reserve(sel.size());
    for (const SelectedElement &e : sel) {
        quint8 &m = m_selectedKindMask[e.name];
        if (m == 0)
            m_selectedNames.append(e.name); // first occurrence keeps order
        m |= e.kinds;
    }
    rebuildFlagArrays();
    const qint64 t_flags = t.elapsed();
    // Selection does not change geometry — SWMMLayerItem::paint() reads
    // m_*SelectedFlag live each frame, so a repaint is sufficient.
    // Flipping m_needsRebuild here would force depopulate/populate of the
    // batched layer item on every rubber-band tick (see refreshScene()),
    // which is the dominant cost on large models (100k+ links).
    emit selectionChanged(m_selectedNames);
    const qint64 t_emit = t.elapsed() - t_flags;
    emit repaintRequested();
    // Gated: this runs on every selection change — including each
    // rubber-band tick and each query Apply — and the QString formatting
    // plus the unbuffered stderr write is not free at 100k+ refs.
    qCDebug(lcSelPerf).noquote() << "[setSelectedElements] count=" << sel.size()
                                 << " flags_ms=" << t_flags << " emit_ms=" << t_emit
                                 << " total_ms=" << t.elapsed();
}

void SWMMModelLayer::setSelectedElementNames(const QStringList &names)
{
    // Legacy name-only form — no kind information, so each name selects
    // every kind bearing it.
    QVector<SelectedElement> sel;
    sel.reserve(names.size());
    for (const QString &n : names)
        sel.append({n, kKindAll});
    setSelectedElements(sel);
}

void SWMMModelLayer::clearSelection()
{
    setSelectedElementNames({});
}

// ---------------------------------------------------------------------------
// Identify
// ---------------------------------------------------------------------------

QVariantMap SWMMModelLayer::identifyAt(double mapX, double mapY, double tolerance) const
{
    return identifyAt(mapX, mapY, nullptr, tolerance);
}

QVariantMap SWMMModelLayer::identifyByName(const QString &name, quint8 kindMask) const
{
    QVariantMap m;
    if (name.isEmpty())
        return m;
    const auto addFlags = [&](const QString &type) {
        auto *flags = const_cast<SWMMModelLayer *>(this)->ensureUserFlagsModel();
        if (!flags)
            return;
        using FlagType = openswmmvis::ui::UserFlagsModel::FlagType;
        for (const auto &def : flags->defs()) {
            bool found = false;
            const QString value = flags->value(type, name, def.name, &found);
            if (!found)
                continue;
            QVariant typed = value;
            switch (def.type) {
            case FlagType::Boolean:
                typed = value.compare(QStringLiteral("YES"), Qt::CaseInsensitive) == 0;
                break;
            case FlagType::Integer:
                typed = value.toLongLong();
                break;
            case FlagType::Real:
                typed = value.toDouble();
                break;
            case FlagType::String:
                break;
            }
            m.insert(QStringLiteral("uf:") + def.name, typed);
        }
    };

    // Hash lookups, not scans. These four used to be linear searches, which
    // made every caller that iterates a category quadratic — restoring a
    // 13 KB .oswp on a 122k-link model spent 22 s here, because a link had
    // to fail a full node scan before its own scan even started. The maps
    // reproduce the old semantics exactly: same kind precedence (node →
    // link → catchment → gage, enforced by the order of the tests below),
    // same lowest-index winner within a kind.
    // kindMask gates each map so a category-scoped caller isn't shadowed by
    // a same-named object of an earlier kind (SWMM namespaces are per-type).
    auto lookup = [&name, kindMask](const QHash<QString, int> &h, quint8 kindBit) -> int {
        if (!(kindMask & kindBit))
            return -1;
        const auto it = h.constFind(name);
        return (it == h.constEnd()) ? -1 : it.value();
    };
    auto findNode = [&]() { return lookup(m_nodeByName, kKindNode); };
    auto findLink = [&]() { return lookup(m_linkByName, kKindLink); };
    auto findCatch = [&]() { return lookup(m_catchByName, kKindCatch); };
    auto findGage = [&]() { return lookup(m_gageByName, kKindGage); };

    if (int i = findNode(); i >= 0) {
        const NodeGeom &n = m_nodes[i];
        m[QStringLiteral("Type")] = QStringLiteral("Node");
        m[QStringLiteral("Name")] = n.name;
        m[QStringLiteral("X")] = n.x;
        m[QStringLiteral("Y")] = n.y;
        const char *kinds[] = {"Junction", "Outfall", "Storage", "Divider"};
        // An inlet junction is also virtual, so it must be tested first.
        if (n.nodeType == 0 && n.isInlet) {
            m[QStringLiteral("Node type")] = QStringLiteral("Inlet Junction");
            if (m_engine) {
                const int ni = swmm_node_index(m_engine, n.name.toUtf8().constData());
                SWMM_InletUsage u{};
                if (ni >= 0 && inletUsageFor(SWMM_INLET_HOST_NODE, ni, &u)) {
                    QString design, capture;
                    if (const char *d = swmm_inlet_id(m_engine, u.design_idx))
                        design = QString::fromUtf8(d);
                    if (const char *c = swmm_node_id(m_engine, u.capture_node_idx))
                        capture = QString::fromUtf8(c);
                    m[QStringLiteral("Inlet")] =
                        tr("%1 → %2").arg(design.isEmpty() ? tr("(none)") : design,
                                          capture.isEmpty() ? tr("(none)") : capture);
                }
            }
        } else if (n.nodeType == 0 && n.isVirtual)
            m[QStringLiteral("Node type")] = QStringLiteral("Virtual Junction");
        else if (n.nodeType >= 0 && n.nodeType <= 3)
            m[QStringLiteral("Node type")] = QString::fromLatin1(kinds[n.nodeType]);

        // Slice DB — read-only computed + statistics summary fields. Crown
        // elev / full volume / degree are input-time properties (computed
        // when links connect). The stat_* values are populated only after
        // a simulation run; pre-run they read back as zero. The attribute
        // table and property browser surface these so users can see node
        // results without opening the Status Report.
        if (m_engine) {
            const int idx = swmm_node_index(m_engine, n.name.toUtf8().constData());
            if (idx >= 0) {
                double v = 0.0;
                int iv = 0;
                if (swmm_node_get_crown_elev(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("Crown elev")] = v;
                if (swmm_node_get_full_volume(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("Full volume")] = v;
                if (swmm_node_get_degree(m_engine, idx, &iv) == SWMM_OK)
                    m[QStringLiteral("Degree")] = iv;
                if (swmm_node_get_stat_max_depth(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("Max depth (stat)")] = v;
                if (swmm_node_get_stat_max_overflow(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("Max overflow")] = v;
                if (swmm_node_get_stat_vol_flooded(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("Vol flooded")] = v;
                // Engine reports SECONDS; the key advertises hours.
                if (swmm_node_get_stat_time_flooded(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("Time flooded (hr)")] = v / 3600.0;
                // Canonical static fields, keyed exactly as advertised by
                // availableAttributes(). Graduated/categorized classification
                // (classifyGraduatedIfNeeded) and the per-feature symbolFor
                // attrs both read THESE names — without them sampling came
                // back empty and the graduated renderer never classified.
                if (swmm_node_get_invert_elev(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("invertElev")] = v;
                if (swmm_node_get_max_depth(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("maxDepth")] = v;
                if (swmm_node_get_initial_depth(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("initDepth")] = v;
                if (swmm_node_get_storage_area(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("Storage area")] = m[QStringLiteral("storageArea")] = v;
                if (swmm_node_get_ponded_area(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("surfaceArea")] = v;
                char tag[256] = {0};
                if (swmm_node_get_tag(m_engine, idx, tag, sizeof(tag)) == SWMM_OK && tag[0])
                    m[QStringLiteral("tag")] = QString::fromUtf8(tag);
            }
        }
        addFlags(QStringLiteral("NODE"));
        return openswmmvis::extensionAttributeValues(this, static_cast<Category>(int(CatJunctions) + n.nodeType), name, m);
    }
    if (int i = findLink(); i >= 0) {
        const LinkGeom &l = m_links[i];
        m[QStringLiteral("Type")] = QStringLiteral("Link");
        m[QStringLiteral("Name")] = l.name;
        const char *kinds[] = {"Conduit", "Pump", "Orifice", "Weir", "Outlet"};
        if (l.linkType >= 0 && l.linkType <= 4)
            m[QStringLiteral("Link type")] = QString::fromLatin1(kinds[l.linkType]);
        m[QStringLiteral("Vertex count")] = cachedLinkPolyline(i).size();
        // Canonical static fields (see node branch above for why).
        if (m_engine) {
            const int idx = swmm_link_index(m_engine, l.name.toUtf8().constData());
            if (idx >= 0) {
                double v = 0.0;
                if (swmm_link_get_length(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("length")] = v;
                if (swmm_link_get_slope(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("slope")] = v;
                if (swmm_link_get_roughness(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("roughness")] = v;
                if (swmm_link_get_offset_up(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("inletOffset")] = v;
                if (swmm_link_get_offset_dn(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("outletOffset")] = v;
                int shape = 0;
                double g1 = 0, g2 = 0, g3 = 0, g4 = 0;
                if (swmm_link_get_xsect(m_engine, idx, &shape, &g1, &g2, &g3, &g4) == SWMM_OK) {
                    m[QStringLiteral("maxDepth")] = g1; // xsect full depth
                    // SWMM_XSectShape 0/1 = CIRCULAR / FILLED_CIRCULAR,
                    // where full depth IS the diameter.
                    if (shape == 0 || shape == 1)
                        m[QStringLiteral("diameter")] = g1;
                }
                char tag[256] = {0};
                if (swmm_link_get_tag(m_engine, idx, tag, sizeof(tag)) == SWMM_OK && tag[0])
                    m[QStringLiteral("tag")] = QString::fromUtf8(tag);
            }
        }
        addFlags(QStringLiteral("LINK"));
        return openswmmvis::extensionAttributeValues(this, static_cast<Category>(int(CatConduits) + l.linkType), name, m);
    }
    if (int i = findCatch(); i >= 0) {
        const CatchGeom &c = m_catchments[i];
        m[QStringLiteral("Type")] = QStringLiteral("Subcatchment");
        m[QStringLiteral("Name")] = c.name;
        m[QStringLiteral("Polygon vertices")] = c.vertices.size();
        // Canonical static fields (see node branch above for why).
        if (m_engine) {
            const int idx = swmm_subcatch_index(m_engine, c.name.toUtf8().constData());
            if (idx >= 0) {
                double v = 0.0;
                if (swmm_subcatch_get_area(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("area")] = v;
                if (swmm_subcatch_get_width(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("width")] = v;
                if (swmm_subcatch_get_slope(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("slope")] = v;
                if (swmm_subcatch_get_imperv_pct(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("impervPct")] = v;
                if (swmm_subcatch_get_n_imperv(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("nImperv")] = v;
                if (swmm_subcatch_get_n_perv(m_engine, idx, &v) == SWMM_OK)
                    m[QStringLiteral("nPerv")] = v;
                char tag[256] = {0};
                if (swmm_subcatch_get_tag(m_engine, idx, tag, sizeof(tag)) == SWMM_OK && tag[0])
                    m[QStringLiteral("tag")] = QString::fromUtf8(tag);
            }
        }
        addFlags(QStringLiteral("SUBCATCHMENT"));
        return openswmmvis::extensionAttributeValues(this, CatSubcatchments, name, m);
    }
    if (int i = findGage(); i >= 0) {
        const NodeGeom &g = m_gages[i];
        m[QStringLiteral("Type")] = QStringLiteral("Rain Gage");
        m[QStringLiteral("Name")] = g.name;
        m[QStringLiteral("X")] = g.x;
        m[QStringLiteral("Y")] = g.y;
        addFlags(QStringLiteral("GAGE"));
        return openswmmvis::extensionAttributeValues(this, CatRainGages, name, m);
    }
    return m;
}

QVariantMap SWMMModelLayer::identifyForDisplay(const QString &name, quint8 kindMask) const
{
    QVariantMap m = identifyByName(name, kindMask);
    if (!m_engine || m.value(QStringLiteral("Type")).toString() != QLatin1String("Link") ||
        !linkoffsetdisplay::elevationMode(m_engine))
        return m;
    const int idx = swmm_link_index(m_engine, name.toUtf8().constData());
    double v = 0.0;
    if (m.contains(QStringLiteral("inletOffset")) &&
        linkoffsetdisplay::getOffsetUp(m_engine, idx, &v) == SWMM_OK)
        m[QStringLiteral("inletOffset")] = v;
    if (m.contains(QStringLiteral("outletOffset")) &&
        linkoffsetdisplay::getOffsetDn(m_engine, idx, &v) == SWMM_OK)
        m[QStringLiteral("outletOffset")] = v;
    return m;
}

MapExtent SWMMModelLayer::objectExtent(const QString &name) const
{
    // A default-constructed MapExtent is all zeros — indistinguishable
    // from a node that sits at the origin. Use a NaN sentinel for "not
    // found" so callers can reliably tell unknown-object from degenerate
    // zero-point via std::isfinite / MapExtent::isValid (isValid fails
    // for non-finite bounds).
    const double kNaN = std::numeric_limits<double>::quiet_NaN();
    const MapExtent kUnknown(kNaN, kNaN, kNaN, kNaN);
    if (name.isEmpty())
        return kUnknown;

    SWMMModelLayer::Category cat;
    int row = 0;
    if (!findObjectLocation(name, &cat, &row))
        return kUnknown;

    auto bboxOf = [&](const auto &pts) -> MapExtent {
        if (pts.isEmpty())
            return kUnknown;
        double x0 = pts.first().x(), x1 = x0;
        double y0 = pts.first().y(), y1 = y0;
        for (const auto &p : pts) {
            if (p.x() < x0)
                x0 = p.x();
            if (p.x() > x1)
                x1 = p.x();
            if (p.y() < y0)
                y0 = p.y();
            if (p.y() > y1)
                y1 = p.y();
        }
        return {x0, y0, x1, y1};
    };

    switch (cat) {
    case CatJunctions:
    case CatOutfalls:
    case CatStorage:
    case CatDividers: {
        const int idx = m_nodesByType[int(cat) - int(CatJunctions)].value(row, -1);
        if (idx < 0)
            return kUnknown;
        const auto &n = m_nodes[idx];
        return {n.x, n.y, n.x, n.y};
    }
    case CatConduits:
    case CatPumps:
    case CatOrifices:
    case CatWeirs:
    case CatOutlets: {
        const int idx = m_linksByType[int(cat) - int(CatConduits)].value(row, -1);
        if (idx < 0)
            return kUnknown;
        return bboxOf(cachedLinkPolyline(idx));
    }
    case CatSubcatchments:
        if (row < 0 || row >= m_catchments.size())
            return kUnknown;
        return bboxOf(m_catchments[row].vertices);
    case CatRainGages:
        if (row < 0 || row >= m_gages.size())
            return kUnknown;
        return {m_gages[row].x, m_gages[row].y, m_gages[row].x, m_gages[row].y};
    default:
        return kUnknown;
    }
}

QVariantMap SWMMModelLayer::identifyAt(double mapX, double mapY,
                                       const SpatialReferenceSystem * /*canvasSRS*/,
                                       double tolerance,
                                       const std::function<bool(Category, int)> &visibility) const
{
    // CRS-aware hit-testing.
    //
    // SoA coordinates (m_nodes[i].x/y, etc.) are stored in the LAYER's
    // native CRS. The caller's (mapX, mapY) is in CANVAS CRS (the
    // MapToolSelect converted from pixel → canvas-map via the view
    // transform). When the two CRSes differ, raw (n.x - mapX) is
    // nonsense — the distances aren't comparable and nothing ever
    // falls inside `tolerance` — which is why users felt nodes were
    // "impossible to select" after reprojecting a layer.
    //
    // Fix: convert the click into LAYER coords once per call via the
    // inverse of the layer's forward transform (layer → canvas), then
    // compare against the stored SoA coords. `tolerance` is interpreted
    // in LAYER units — MapToolSelect already passes the layer-unit
    // equivalent of its pixel tolerance, so that side's already right.
    double clickLX = mapX, clickLY = mapY;
    double tolerLayer = tolerance; // default: caller-supplied units
    if (m_transform) {
        auto *inv = m_transform->GetInverse();
        if (inv) {
            // Transform click and a tolerance-offset point; the offset's
            // layer-space delta is the correct tolerance to compare
            // against layer-unit distances below.
            double offX = mapX + tolerance, offY = mapY + tolerance;
            inv->Transform(1, &clickLX, &clickLY);
            inv->Transform(1, &offX, &offY);
            OGRCoordinateTransformation::DestroyCT(inv);
            tolerLayer = std::max(std::abs(offX - clickLX), std::abs(offY - clickLY));
        }
    }

    // Tiered priority — matches what users expect from a SWMM editor:
    //
    //   1. NODES + RAIN GAGES (generous tolerance — tolerLayer).
    //      If any point feature is within tolerance, pick the nearest.
    //      Links and subcatchments passing near the click NEVER steal
    //      the pick from a point feature, because previously that
    //      meant a conduit hugging a junction always won the
    //      "closest" race even when the user clicked squarely on the
    //      junction's glyph.
    //
    //   2. LINKS (TIGHTER tolerance — tolerLayer / 3). Only considered
    //      when no node / gage was in range. Users reported links were
    //      "too easy" — the pick had to be near the drawn stroke, not
    //      anywhere in the neighborhood.
    //
    //   3. SUBCATCHMENTS (point-in-polygon only). No tolerance — the
    //      click has to land inside the polygon. Matches the "works
    //      perfectly" feedback.
    const double linkTolerLayer = tolerLayer / 3.0;
    QVariantMap best;

    // Typed hidden test — hit-testing must skip only the KIND that is
    // hidden. The old name-based check made a same-named gage
    // unselectable whenever its subcatchment was hidden (and vice versa).
    const auto hiddenKind = [this, &visibility](const QString &n, quint8 bit, int index) -> bool {
        // Outputs render the same geometry with independent visibility.
        if (visibility) {
            Category cat = CatRainGages;
            if (bit == kKindNode)
                cat = Category(int(CatJunctions) + qBound(0, m_nodes[index].nodeType, 3));
            else if (bit == kKindLink)
                cat = Category(int(CatConduits) + qBound(0, m_links[index].linkType, 4));
            else if (bit == kKindCatch)
                cat = CatSubcatchments;
            return !visibility(cat, index);
        }
        const auto it = m_hiddenKindMask.constFind(n);
        if (it != m_hiddenKindMask.constEnd())
            return (it.value() & bit) != 0;
        return m_hiddenObjects.contains(n);
    };

    // --- Tier 1: nodes + gages (KD-tree O(log N + k)) -------------------
    {
        ensureKdTrees();
        double bestDist2 = tolerLayer * tolerLayer;
        const double qpt[2] = {clickLX, clickLY};

        auto searchTree = [&](const Kd2 *tree, const QVector<NodeGeom> &src, const char *elemType,
                              quint8 kindBit) {
            if (!tree || src.isEmpty())
                return;
            std::vector<nanoflann::ResultItem<uint32_t, double>> matches;
            tree->radiusSearch(qpt, bestDist2, matches, nanoflann::SearchParameters());
            for (const auto &hit : matches) {
                if (hit.second >= bestDist2)
                    continue;
                const int i = static_cast<int>(hit.first);
                if (hiddenKind(src[i].name, kindBit, i))
                    continue;
                bestDist2 = hit.second;
                best.clear();
                best[QStringLiteral("elementType")] = QString::fromLatin1(elemType);
                best[QStringLiteral("elementName")] = src[i].name;
                best[QStringLiteral("x")] = src[i].x;
                best[QStringLiteral("y")] = src[i].y;
            }
        };

        const Kd2 *nodeTree = m_kdTrees ? m_kdTrees->nodeTree.get() : nullptr;
        const Kd2 *gageTree = m_kdTrees ? m_kdTrees->gageTree.get() : nullptr;
        searchTree(nodeTree, m_nodes, "Node", kKindNode);
        searchTree(gageTree, m_gages, "RainGage", kKindGage);

        // Safety net: if the KD-tree yielded nothing, linear-scan so a stale
        // or empty index can never make point-feature selection silently
        // fail. Only runs on a miss, so the fast path is unaffected.
        if (best.isEmpty()) {
            auto scan = [&](const QVector<NodeGeom> &src, const char *elemType, quint8 kindBit) {
                for (int i = 0; i < src.size(); ++i) {
                    const double dx = src[i].x - clickLX;
                    const double dy = src[i].y - clickLY;
                    const double d2 = dx * dx + dy * dy;
                    if (d2 < bestDist2) {
                        if (hiddenKind(src[i].name, kindBit, i))
                            continue;
                        bestDist2 = d2;
                        best.clear();
                        best[QStringLiteral("elementType")] = QString::fromLatin1(elemType);
                        best[QStringLiteral("elementName")] = src[i].name;
                        best[QStringLiteral("x")] = src[i].x;
                        best[QStringLiteral("y")] = src[i].y;
                    }
                }
            };
            scan(m_nodes, "Node", kKindNode);
            scan(m_gages, "RainGage", kKindGage);
        }

        if (!best.isEmpty())
            return best;
    }

    // --- Tier 2: links (tighter tolerance) -----------------------------
    {
        double bestDist2 = linkTolerLayer * linkTolerLayer;

        // Reject by cached bounding box before touching geometry. This runs
        // on every mouse MOVE (the select tool's hover feedback and the snap
        // engine both call identifyAt), and it used to build a fresh
        // QVector<QPointF> for all 121,902 links every time — a heap
        // allocation per link per mouse move. The bbox test is four
        // comparisons against a value already maintained alongside m_links,
        // so only the handful of links actually near the cursor pay for a
        // polyline.
        //
        // m_linkBboxes is layer-space, matching clickLX/clickLY, and holds
        // min/max rather than a QRectF, so there is no top/bottom orientation
        // trap. Guard on size: fall back to testing everything if the cache
        // has not been built yet (identifyAt can be called before
        // buildGeometryCache on a partially constructed layer).
        const bool haveBboxes = (m_linkBboxes.size() == m_links.size());
        for (int li = 0; li < m_links.size(); ++li) {
            const LinkGeom &l = m_links[li];
            if (haveBboxes) {
                const MapExtent &bb = m_linkBboxes[li];
                // NaN bbox (empty polyline) fails every comparison, so such a
                // link is skipped — it has no geometry to hit anyway.
                if (!(clickLX >= bb.xMin() - linkTolerLayer &&
                      clickLX <= bb.xMax() + linkTolerLayer &&
                      clickLY >= bb.yMin() - linkTolerLayer &&
                      clickLY <= bb.yMax() + linkTolerLayer))
                    continue;
            }
            if (hiddenKind(l.name, kKindLink, li))
                continue;
            const QVector<QPointF> verts = cachedLinkPolyline(li);
            for (int i = 1; i < verts.size(); ++i) {
                const double ax = verts[i - 1].x(), ay = verts[i - 1].y();
                const double bx = verts[i].x(), by = verts[i].y();
                const double vx = bx - ax, vy = by - ay;
                const double wx = clickLX - ax, wy = clickLY - ay;
                const double len2 = vx * vx + vy * vy;
                double t = len2 > 0.0 ? (vx * wx + vy * wy) / len2 : 0.0;
                if (t < 0.0)
                    t = 0.0;
                else if (t > 1.0)
                    t = 1.0;
                const double px = ax + t * vx, py = ay + t * vy;
                const double dx = px - clickLX, dy = py - clickLY;
                const double d2 = dx * dx + dy * dy;
                if (d2 < bestDist2) {
                    bestDist2 = d2;
                    best.clear();
                    best[QStringLiteral("elementType")] = QStringLiteral("Link");
                    best[QStringLiteral("elementName")] = l.name;
                }
            }
        }
        // The per-call trace that used to live here (a 12-operand qDebug plus
        // the six locals that fed it) ran on every mouse move and formatted
        // its string whether or not anything consumed the output. It was
        // scaffolding for the 2026-05-25 last-link-unselectable bug, which is
        // fixed; the last link is covered by test_selectionops now.
        if (!best.isEmpty())
            return best;
    }

    // --- Tier 3: subcatchments (point-in-polygon) ----------------------
    for (int ci = 0; ci < m_catchments.size(); ++ci) {
        const auto &c = m_catchments[ci];
        if (hiddenKind(c.name, kKindCatch, ci))
            continue;
        const auto &v = c.vertices;
        if (v.size() < 3)
            continue;
        const bool inside = OpenSWMM::Render::SubcatchmentGeometry::contains(
            v, QPointF(clickLX, clickLY));
        if (inside) {
            best.clear();
            best[QStringLiteral("elementType")] = QStringLiteral("Subcatchment");
            best[QStringLiteral("elementName")] = c.name;
            break;
        }
    }

    return best;
}

// ---------------------------------------------------------------------------
// Scene population
// ---------------------------------------------------------------------------

void SWMMModelLayer::populateScene(QGraphicsScene *scene, const MapExtent &canvasExtent,
                                   const SpatialReferenceSystem * /*canvasSRS*/)
{
    // Gated: this builds an 11-argument QString BEFORE the isVisible()
    // early-out below, so it ran in full on every populate of every model.
    qCDebug(lcLoadModel).noquote()
        << QStringLiteral(
               "[populateScene] visible=%1 nodes=%2 links=%3 catch=%4 gages=%5 needsRebuild=%6 show(N/L/S/G)=%7/%8/%9/%10 hidden=%11")
               .arg(isVisible() ? "yes" : "no")
               .arg(m_nodes.size())
               .arg(m_links.size())
               .arg(m_catchments.size())
               .arg(m_gages.size())
               .arg(m_needsRebuild ? "yes" : "no")
               .arg(m_showNodes)
               .arg(m_showLinks)
               .arg(m_showSubcatchments)
               .arg(m_showRainGages)
               .arg(m_hiddenObjects.size());

    if (!isVisible())
        return;

    const double baseZ = layerZValue();

    // Slice R Phase 3: the scene now carries ONE batched `SWMMLayerItem`
    // per layer — no per-object `NodeGraphicsItem` / `LinkGraphicsItem`
    // / `CatchmentGraphicsItem` placeholders. Every interactive tool
    // (MoveNode, EditVertex, Select, Identify, etc.) hit-tests through
    // the layer's `pickAt` / `identifyAt` APIs, so the placeholders are
    // no longer needed for hit-testing either. Memory for 1 M-object
    // models drops from > 1 GB (per-item approach) to the SoA +
    // batched-item footprint (~200 MB per the Slice R memory target).
    m_batchedItem = new SWMMLayerItem(this);
    m_batchedItem->setZValue(baseZ);
    scene->addItem(m_batchedItem);
}

void SWMMModelLayer::depopulateScene(QGraphicsScene *scene)
{
    if (!scene)
        return;

    // Post Slice R Phase 3: only the batched `SWMMLayerItem` lives in
    // the scene on our behalf — no per-object placeholders. Picking out
    // "our" batched item is a single dynamic_cast + ownerLayer check.
    // VS.1 — accumulate the vacated region so we can mark it dirty after
    // deletion. Without this, toggling the model layer OFF removes the
    // batched item but leaves its pixels on screen until an unrelated
    // repaint (the reported "artifacts remain after turning the layer off").
    QRectF dirty;
    bool removedAny = false;
    const auto items = scene->items();
    for (auto *item : items) {
        if (auto *b = dynamic_cast<SWMMLayerItem *>(item); b && b->ownerLayer() == this) {
            dirty = dirty.united(item->sceneBoundingRect());
            scene->removeItem(item);
            delete item;
            removedAny = true;
        }
    }
    m_batchedItem = nullptr;
    if (removedAny) {
        if (dirty.isNull())
            scene->update();
        else
            scene->invalidate(dirty);
    }

    // After depopulation the scene no longer carries this layer's item;
    // a subsequent refreshScene() must rebuild from the geometry cache
    // rather than short-circuit on `!m_needsRebuild`. This is what makes
    // the visibility checkbox round-trip correctly (off → on repopulates
    // the network without a manual extent change to force a rebuild).
    m_needsRebuild = true;
}

void SWMMModelLayer::onCanvasCRSChanged(const SpatialReferenceSystem *newCanvasSRS)
{
    rebuildTransform(newCanvasSRS);
    m_needsRebuild = true;
}

void SWMMModelLayer::refreshScene(QGraphicsScene *scene, const MapExtent &canvasExtent,
                                  const SpatialReferenceSystem *canvasSRS)
{
    if (!m_needsRebuild)
        return; // Items already in scene at correct positions

    depopulateScene(scene);
    populateScene(scene, canvasExtent, canvasSRS);
    // populateScene() bails on hidden layers without creating m_batchedItem.
    // Clearing the flag in that state strands the layer with no scene item
    // and nothing left to trigger a rebuild — applyNodeAdd's
    // `if (m_batchedItem) refreshBoundingRect()` no-ops and newly added
    // objects stay invisible until a visibility toggle re-arms the flag via
    // depopulateScene(). The load path hits exactly this: the srsChanged
    // handler in MapCanvas::insertLayer runs refreshScene while the layer is
    // still force-hidden by loadModelAsync. Keep the flag armed until a
    // visible populate succeeds.
    m_needsRebuild = !isVisible();
}

void SWMMModelLayer::reloadGeometry()
{
    buildGeometryCache();
    emit repaintRequested();
}

int SWMMModelLayer::objectTypeFor(const QString &name) const
{
    // Match SWMMObjectRef::ObjectType integer values: 1=Node, 2=Link,
    // 3=Subcatchment, 4=RainGage. Avoid pulling the selection header into
    // this layer header to keep the dependency one-way (project window
    // bridges between the two).
    const auto it = m_objectLocation.constFind(name);
    if (it == m_objectLocation.constEnd())
        return 0;
    const Category c = it.value().first;
    if (c <= CatDividers)
        return 1; // Junctions / Outfalls / Storage / Dividers
    if (c <= CatOutlets)
        return 2; // Conduits / Pumps / Orifices / Weirs / Outlets
    if (c == CatSubcatchments)
        return 3;
    if (c == CatRainGages)
        return 4;
    return 0;
}

// ---------------------------------------------------------------------------
// Geometry editing API (Phase 2)
// ---------------------------------------------------------------------------

int SWMMModelLayer::nodeIndex(const QString &name) const
{
    const auto it = m_nodeByName.constFind(name);
    return (it == m_nodeByName.constEnd()) ? -1 : it.value();
}

int SWMMModelLayer::linkIndex(const QString &name) const
{
    // Namespaced per kind, so this still finds a link whose name collides
    // with a node's — the behavior the old linear scan had, and which the
    // single-keyed m_nameToSoa cannot express (see the header).
    const auto it = m_linkByName.constFind(name);
    return (it == m_linkByName.constEnd()) ? -1 : it.value();
}

bool SWMMModelLayer::cachedNodeCoord(int idx, double *x, double *y) const
{
    if (idx < 0 || idx >= m_nodes.size())
        return false;
    if (x)
        *x = m_nodes[idx].x;
    if (y)
        *y = m_nodes[idx].y;
    return true;
}

bool SWMMModelLayer::elementPosition(const QString &name, double *x, double *y) const
{
    const auto it = m_nameToSoa.constFind(name);
    if (it == m_nameToSoa.constEnd())
        return false;

    const SoaLocation &loc = it.value();
    switch (loc.kind) {
    case SoaKind::Node:
    case SoaKind::Gage:
        return cachedNodeCoord(loc.soaIdx, x, y);

    case SoaKind::Link: {
        const QVector<QPointF> &poly = cachedLinkPolyline(loc.soaIdx);
        if (poly.isEmpty())
            return false;
        // Return the midpoint of the polyline.
        const int mid = poly.size() / 2;
        if (x)
            *x = poly[mid].x();
        if (y)
            *y = poly[mid].y();
        return true;
    }

    case SoaKind::Catch: {
        // Return the centroid stored as the first vertex of the polygon,
        // or the average of all vertices if only interior points exist.
        const MapExtent ext = objectExtent(name);
        if (!std::isfinite(ext.xMin()))
            return false;
        if (x)
            *x = (ext.xMin() + ext.xMax()) * 0.5;
        if (y)
            *y = (ext.yMin() + ext.yMax()) * 0.5;
        return true;
    }
    }
    return false;
}

QVector<QPointF> SWMMModelLayer::cachedLinkPolyline(int idx) const
{
    if (idx < 0 || idx >= m_links.size())
        return {};
    const LinkGeom &lg = m_links[idx];
    QVector<QPointF> result;
    result.reserve(lg.vertices.size() + 2);
    const bool fromOk = (lg.fromNodeIdx >= 0 && lg.fromNodeIdx < m_nodes.size());
    const bool toOk = (lg.toNodeIdx >= 0 && lg.toNodeIdx < m_nodes.size());
    if (fromOk)
        result.append(QPointF(m_nodes[lg.fromNodeIdx].x, m_nodes[lg.fromNodeIdx].y));
    result.append(lg.vertices);
    if (toOk)
        result.append(QPointF(m_nodes[lg.toNodeIdx].x, m_nodes[lg.toNodeIdx].y));
    return result;
}

QVector<QPointF> SWMMModelLayer::cachedLinkInteriorVertices(int idx) const
{
    if (idx < 0 || idx >= m_links.size())
        return {};
    // vertices stores interior bend points only — return directly.
    return m_links[idx].vertices;
}

QVector<QPointF> SWMMModelLayer::cachedSubcatchVertices(int idx) const
{
    if (idx < 0 || idx >= m_catchments.size())
        return {};
    return m_catchments[idx].vertices;
}

int SWMMModelLayer::cachedSubcatchCount() const
{
    return m_catchments.size();
}

int SWMMModelLayer::cachedNodeCount() const
{
    return m_nodes.size();
}
int SWMMModelLayer::cachedLinkCount() const
{
    return m_links.size();
}
int SWMMModelLayer::cachedGageCount() const
{
    return m_gages.size();
}

bool SWMMModelLayer::cachedGageCoord(int idx, double *x, double *y) const
{
    if (!m_engine || idx < 0 || idx >= m_gages.size())
        return false;
    double gx = 0.0, gy = 0.0;
    // Straight from the engine, NOT m_gages — see the header note on why the
    // cached position is unsafe for spatial work.
    if (swmm_spatial_get_gage_coord(m_engine, idx, &gx, &gy) != SWMM_OK)
        return false;
    if (x)
        *x = gx;
    if (y)
        *y = gy;
    return true;
}

SWMMModelLayer::PickResult
SWMMModelLayer::pickAt(double sceneX, double sceneY, double tolerance,
                       const std::function<bool(Category, int)> &visibility) const
{
    // Reuse identifyAt — it already does CRS-aware, tiered-priority
    // hit-testing, and returns both the element type and the name.
    // This wrapper just translates the result into the typed struct
    // tools consume.
    const QVariantMap hit = identifyAt(sceneX, sceneY, nullptr, tolerance, visibility);
    PickResult r;
    const QString name = hit.value(QStringLiteral("elementName")).toString();
    const QString type = hit.value(QStringLiteral("elementType")).toString();
    if (name.isEmpty())
        return r;

    // Resolve category using the elementType hint from identifyAt rather
    // than going through the name-keyed m_objectLocation, which can
    // collide when the SWMM model has a node and a link sharing a name
    // (e.g. an outfall "WWTP" and the conduit "WWTP" draining into it).
    // In that case the second insertion wins, so an outfall click would
    // return cat=CatConduits and the Select / Profile tools would treat
    // the click as a link hit.  Looking up the SoA directly by name
    // within the correct kind avoids the ambiguity entirely.
    bool resolved = false;
    if (type == QLatin1String("Node")) {
        const int ni = nodeIndex(name);
        if (ni >= 0) {
            const int nt =
                (m_nodes[ni].nodeType >= 0 && m_nodes[ni].nodeType < 4) ? m_nodes[ni].nodeType : 0;
            r.cat = Category(int(CatJunctions) + nt);
            r.soaIndex = ni;
            resolved = true;
        }
    } else if (type == QLatin1String("Link")) {
        const int li = linkIndex(name);
        if (li >= 0) {
            const int lt =
                (m_links[li].linkType >= 0 && m_links[li].linkType < 5) ? m_links[li].linkType : 0;
            r.cat = Category(int(CatConduits) + lt);
            r.soaIndex = li;
            resolved = true;
        }
    } else if (type == QLatin1String("Subcatchment")) {
        for (int i = 0; i < m_catchments.size(); ++i) {
            if (m_catchments[i].name == name) {
                r.cat = CatSubcatchments;
                r.soaIndex = i;
                resolved = true;
                break;
            }
        }
    } else if (type == QLatin1String("RainGage")) {
        for (int i = 0; i < m_gages.size(); ++i) {
            if (m_gages[i].name == name) {
                r.cat = CatRainGages;
                r.soaIndex = i;
                resolved = true;
                break;
            }
        }
    }

    // Fallback for unknown/missing type strings — preserve the legacy
    // path so callers that bypass identifyAt's tier metadata still work.
    if (!resolved && !findObjectLocation(name, &r.cat, &r.soaIndex))
        return r;
    // When we resolved by elementType directly, soaIndex is already the
    // SoA-level index — skip the display-row mapping below.
    if (resolved) {
        r.valid = true;
        r.name = name;
        return r;
    }

    // `soaIndex` returned by findObjectLocation is the display row
    // (reflects any Slice T.3 override). Tools expect the SoA-level
    // index so they can reach m_nodes / m_links directly — map
    // through the override if one's installed.
    const auto it = m_objectOrderOverrides.constFind(r.cat);
    if (it != m_objectOrderOverrides.constEnd() && r.soaIndex >= 0 && r.soaIndex < it->size())
        r.soaIndex = (*it)[r.soaIndex];
    else {
        // No override — the default display row maps through
        // m_nodesByType / m_linksByType for sub-typed categories.
        switch (r.cat) {
        case CatJunctions:
        case CatOutfalls:
        case CatStorage:
        case CatDividers: {
            const auto &b = m_nodesByType[int(r.cat) - int(CatJunctions)];
            if (r.soaIndex < b.size())
                r.soaIndex = b[r.soaIndex];
            break;
        }
        case CatConduits:
        case CatPumps:
        case CatOrifices:
        case CatWeirs:
        case CatOutlets: {
            const auto &b = m_linksByType[int(r.cat) - int(CatConduits)];
            if (r.soaIndex < b.size())
                r.soaIndex = b[r.soaIndex];
            break;
        }
        default:
            break; // Subcatchments / Gages: display row == SoA index
        }
    }

    r.valid = true;
    r.name = name;
    return r;
}

bool SWMMModelLayer::previewNodeMove(int idx, double newX, double newY)
{
    if (idx < 0 || idx >= m_nodes.size())
        return false;

    m_nodes[idx].x = newX;
    m_nodes[idx].y = newY;
    refreshSceneCoordsForNode(idx);

    // Link endpoints are looked up dynamically from m_nodes[], so just
    // refresh scene coords for all attached links. Engine state is
    // UNTOUCHED — MoveNodeCommand::redo commits via applyNodeMove on release.
    for (int linkIdx : linksAttachedToNode(idx))
        refreshSceneCoordsForLink(linkIdx);

    // Update outlet lines of subcatchments that drain to this node so the
    // dashed connector line follows the node during the drag preview.
    refreshCatchOutletLinesForNode(idx);

    // Repaint; m_needsRebuild intentionally left unset so the scene's
    // batched item keeps its existing z-value / bounding rect. The
    // batched renderer re-reads coords on every paint anyway, so the
    // preview appears at the new position on the next frame.
    emit repaintRequested();
    return true;
}

bool SWMMModelLayer::previewGageMove(int idx, double newX, double newY)
{
    if (idx < 0 || idx >= m_gages.size())
        return false;

    m_gages[idx].x = newX;
    m_gages[idx].y = newY;

    // Same scene-point rewrite as applyGageMove (CRS transform + the
    // scene-space Y flip). Engine state is UNTOUCHED — MoveGageCommand::redo
    // commits via applyGageMove on release.
    if (idx < m_gageScenePts.size()) {
        double sx = newX, sy = newY;
        if (m_transform)
            m_transform->Transform(1, &sx, &sy);
        m_gageScenePts[idx] = QPointF(sx, -sy);
    }

    // Repaint only — same rationale as previewNodeMove above.
    emit repaintRequested();
    return true;
}

double SWMMModelLayer::engineLinkLength(int linkIdx) const
{
    if (!m_engine || !isConduit(linkIdx))
        return -1.0;
    double len = 0.0;
    if (swmm_link_get_length(m_engine, linkIdx, &len) != 0)
        return -1.0;
    return len;
}

double SWMMModelLayer::polylineLengthInModelUnits(const QVector<QPointF> &vertices) const
{
    if (vertices.size() < 2)
        return 0.0;
    return openswmmvis::geometry::polylineLengthModelUnits(vertices, lengthFrame());
}

openswmmvis::geometry::LengthFrame SWMMModelLayer::lengthFrame() const
{
    openswmmvis::geometry::LengthFrame frame;
    auto *crs = srs();
    // Geographic: great-circle distance per segment, so lon/lat polylines don't get multiplied
    // by a meaningless degrees-to-meters factor.
    frame.geographic = crs && crs->isGeographic();
    frame.toMeters = (crs && crs->isProjected()) ? crs->linearUnitsToMetres() : 1.0;

    // SWMM stores conduit length in the FLOW_UNITS system's linear unit:
    // feet for US-customary (CFS/GPM/MGD), meters for SI (CMS/LPS/MLD).
    const QString fu = getOption(QByteArrayLiteral("FLOW_UNITS"), QStringLiteral("CFS")).toUpper();
    frame.si =
        (fu == QLatin1String("CMS") || fu == QLatin1String("LPS") || fu == QLatin1String("MLD"));
    return frame;
}

// ---------------------------------------------------------------------------
// OPTIONS pass-through (Slice U MVC entry points)
// ---------------------------------------------------------------------------

QString SWMMModelLayer::getOption(const QByteArray &key, const QString &fallback) const
{
    if (!m_engine || key.isEmpty())
        return fallback;
    char buf[512] = {};
    if (swmm_options_get(m_engine, key.constData(), buf, sizeof(buf)) != 0)
        return fallback;
    if (buf[0] == '\0')
        return fallback;
    return QString::fromUtf8(buf).trimmed();
}

bool SWMMModelLayer::setOption(const QByteArray &key, const QString &value)
{
    if (!m_engine || key.isEmpty())
        return false;
    const QByteArray valUtf8 = value.toUtf8();
    if (swmm_options_set(m_engine, key.constData(), valUtf8.constData()) != 0)
        return false;
    emit optionsChanged({QString::fromLatin1(key)});
    return true;
}

int SWMMModelLayer::setOptions(const QMap<QByteArray, QString> &values)
{
    if (!m_engine || values.isEmpty())
        return 0;
    QStringList written;
    written.reserve(values.size());
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        const QByteArray valUtf8 = it.value().toUtf8();
        if (swmm_options_set(m_engine, it.key().constData(), valUtf8.constData()) == 0)
            written << QString::fromLatin1(it.key());
    }
    if (!written.isEmpty())
        emit optionsChanged(written);
    return written.size();
}

bool SWMMModelLayer::isConduit(int linkIdx) const
{
    // SWMM_LINK_CONDUIT == 0 in openswmm_links.h
    if (linkIdx < 0 || linkIdx >= m_links.size())
        return false;
    return m_links[linkIdx].linkType == 0;
}

QVector<int> SWMMModelLayer::linksAttachedToNode(int nodeIdx) const
{
    QVector<int> result;
    if (!m_engine || nodeIdx < 0 || nodeIdx >= m_nodes.size())
        return result;
    for (int i = 0; i < m_links.size(); ++i) {
        int fromIdx = -1, toIdx = -1;
        swmm_link_get_from_node(m_engine, i, &fromIdx);
        swmm_link_get_to_node(m_engine, i, &toIdx);
        if (fromIdx == nodeIdx || toIdx == nodeIdx)
            result.append(i);
    }
    return result;
}

int SWMMModelLayer::linkEndForNode(int linkIdx, int nodeIdx) const
{
    if (!m_engine || linkIdx < 0 || linkIdx >= m_links.size())
        return -1;
    int fromIdx = -1, toIdx = -1;
    swmm_link_get_from_node(m_engine, linkIdx, &fromIdx);
    swmm_link_get_to_node(m_engine, linkIdx, &toIdx);
    if (fromIdx == nodeIdx)
        return 0;
    if (toIdx == nodeIdx)
        return 1;
    return -1;
}

int SWMMModelLayer::linkFromNodeIdx(int linkIdx) const
{
    if (!m_engine || linkIdx < 0 || linkIdx >= m_links.size())
        return -1;
    int idx = -1;
    swmm_link_get_from_node(m_engine, linkIdx, &idx);
    return idx;
}

int SWMMModelLayer::linkToNodeIdx(int linkIdx) const
{
    if (!m_engine || linkIdx < 0 || linkIdx >= m_links.size())
        return -1;
    int idx = -1;
    swmm_link_get_to_node(m_engine, linkIdx, &idx);
    return idx;
}

bool SWMMModelLayer::applyNodeMove(int idx, double newX, double newY)
{
    if (idx < 0 || idx >= m_nodes.size())
        return false;

    if (m_engine) {
        if (swmm_spatial_set_node_coord(m_engine, idx, newX, newY) != 0)
            return false;
    }

    m_nodes[idx].x = newX;
    m_nodes[idx].y = newY;
    refreshSceneCoordsForNode(idx);

    // Link endpoints are looked up dynamically from m_nodes[], so just
    // refresh scene coords and bbox for all attached links.
    const QVector<int> attached = linksAttachedToNode(idx);
    for (int linkIdx : attached) {
        // Recompute bbox from the full polyline (uses updated node position).
        if (linkIdx < m_linkBboxes.size()) {
            const QVector<QPointF> full = cachedLinkPolyline(linkIdx);
            if (!full.isEmpty()) {
                double x0 = full.first().x(), x1 = x0;
                double y0 = full.first().y(), y1 = y0;
                for (const QPointF &p : full) {
                    if (p.x() < x0)
                        x0 = p.x();
                    else if (p.x() > x1)
                        x1 = p.x();
                    if (p.y() < y0)
                        y0 = p.y();
                    else if (p.y() > y1)
                        y1 = p.y();
                }
                m_linkBboxes[linkIdx] = MapExtent(x0, y0, x1, y1);
            }
        }
        refreshSceneCoordsForLink(linkIdx);
    }

    // Keep outlet lines pointing at the committed node position.
    refreshCatchOutletLinesForNode(idx);

    m_kdDirty = true;
    m_needsRebuild = true;
    recomputeExtentFromCaches(); // keep cached model extent in sync (mesh/zoom gates read it)
    emit repaintRequested();
    // The node coordinate is [COORDINATES] data, so the model no longer
    // matches the .inp even though only a repaint is needed.
    emit modelEdited();
    return true;
}

namespace
{
// Convert a single stored offset value between conventions, matching the
// legacy GetOffsetElevation / GetOffsetDepth (Uupdate.pas):
//   Depth  -> Elevation:  elev  = depth + invert  (depth 0 yields the invert).
//   Elevation -> Depth:   depth = max(0, elev - invert)  (clamp inverts below).
// The engine always stores offsets as DEPTHS above the node invert, whatever
// LINK_OFFSETS says (PostParseResolver normalizes elevations at open; the
// .inp writer re-adds the invert on save). So the numbers the engine holds
// are the same physical geometry in either mode, and legacy's two answers to
// "Should all link offsets be converted?" map onto the depth store as:
//   Yes  — same physics, new representation → nothing to do here; the option
//          flip alone changes what the file and the editors show.
//   No   — keep the displayed NUMBERS, so their meaning changes → reinterpret
//          the current depth as the other convention's value:
//            → ELEVATION: the depth d is now an elevation, depth' = max(0, d − invert)
//            → DEPTH:     the elevation (d + invert) is now a depth, depth' = d + invert
// Legacy rules (Uupdate.pas GetOffsetDepth/GetOffsetElevation) clamp at 0.
/**
 * @param[in] depth Current stored offset depth in project linear units.
 * @param[in] invert Connected-node invert elevation in same units.
 * @param[in] toElevation True reinterprets depth number as an absolute elevation; false treats
 *   former elevation number as new depth.
 * @return toElevation: max(0, depth-invert); otherwise depth+invert without lower clamp. This
 *   changes physical offset while preserving displayed number, not a generic unit conversion.
 */
double reinterpretedDepth(double depth, double invert, bool toElevation)
{
    if (toElevation) {
        const double d = depth - invert;
        return d > 0.0 ? d : 0.0;
    }
    return depth + invert;
}
} // namespace

void SWMMModelLayer::convertLinkOffsets(bool toElevation, bool convertValues)
{
    if (!m_engine)
        return;

    // "Yes": the depth store is already right; only the presentation changes.
    // The editors derive display values from the mode, so still refresh.
    const int n = convertValues ? 0 : swmm_link_count(m_engine);
    for (int i = 0; i < n; ++i) {
        int type = 0;
        if (swmm_link_get_type(m_engine, i, &type) != SWMM_OK)
            continue;
        if (type == SWMM_LINK_PUMP) // pumps carry no offset — legacy skips them
            continue;

        int fromIdx = -1;
        double fromInvert = 0.0;
        swmm_link_get_from_node(m_engine, i, &fromIdx);
        if (fromIdx >= 0)
            swmm_node_get_invert_elev(m_engine, fromIdx, &fromInvert);

        if (type == SWMM_LINK_WEIR || type == SWMM_LINK_OUTLET) {
            // Crest lives in the weir/outlet side table, not offset_up.
            double crest = 0.0;
            if (swmm_link_get_crest_height(m_engine, i, &crest) == SWMM_OK)
                swmm_link_set_crest_height(m_engine, i,
                                           reinterpretedDepth(crest, fromInvert, toElevation));
            continue;
        }

        double up = 0.0;
        if (swmm_link_get_offset_up(m_engine, i, &up) == SWMM_OK)
            swmm_link_set_offset_up(m_engine, i, reinterpretedDepth(up, fromInvert, toElevation));

        if (type == SWMM_LINK_CONDUIT) {
            int toIdx = -1;
            double toInvert = 0.0;
            swmm_link_get_to_node(m_engine, i, &toIdx);
            if (toIdx >= 0)
                swmm_node_get_invert_elev(m_engine, toIdx, &toInvert);

            double dn = 0.0;
            if (swmm_link_get_offset_dn(m_engine, i, &dn) == SWMM_OK)
                swmm_link_set_offset_dn(m_engine, i, reinterpretedDepth(dn, toInvert, toElevation));
        }
    }

    // Plan O4-R: theming reads offsets in the new mode (identifyForDisplay) and Keep changed the
    // stored depths, so a graduated renderer classified on an offset classifies again and every
    // kind's feature colors are rebuilt.
    for (int c = 0; c < NumCategories; ++c)
        if (auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(
                kindRenderer(static_cast<Category>(c)));
            g && (g->classifyAttribute() == QLatin1String("inletOffset") ||
                  g->classifyAttribute() == QLatin1String("outletOffset")))
            g->clearBreaks();
    invalidateDerivedStyleCaches();
    emit geometryChanged();
}

SWMMModelLayer::LinkOffsetKeepPreview SWMMModelLayer::previewLinkOffsetKeep(bool toElevation) const
{
    LinkOffsetKeepPreview preview;
    if (!m_engine)
        return preview;
    // Mirrors convertLinkOffsets(toElevation, false): only a move to ELEVATION can clamp.
    const auto count = [&](int link, double depth, int node) {
        ++preview.values;
        double invert = 0.0;
        if (node >= 0)
            swmm_node_get_invert_elev(m_engine, node, &invert);
        if (toElevation && depth - invert < 0.0) {
            if (preview.clampedLinks.isEmpty() ||
                preview.clampedLinks.last() != QString::fromUtf8(swmm_link_id(m_engine, link)))
                preview.clampedLinks << QString::fromUtf8(swmm_link_id(m_engine, link));
            ++preview.clamped;
        }
    };
    const int n = swmm_link_count(m_engine);
    for (int i = 0; i < n; ++i) {
        int type = 0;
        if (swmm_link_get_type(m_engine, i, &type) != SWMM_OK || type == SWMM_LINK_PUMP)
            continue;
        int from = -1, to = -1;
        swmm_link_get_from_node(m_engine, i, &from);
        double v = 0.0;
        if (type == SWMM_LINK_WEIR || type == SWMM_LINK_OUTLET) {
            if (swmm_link_get_crest_height(m_engine, i, &v) == SWMM_OK)
                count(i, v, from);
            continue;
        }
        if (swmm_link_get_offset_up(m_engine, i, &v) == SWMM_OK)
            count(i, v, from);
        if (type == SWMM_LINK_CONDUIT) {
            swmm_link_get_to_node(m_engine, i, &to);
            if (swmm_link_get_offset_dn(m_engine, i, &v) == SWMM_OK)
                count(i, v, to);
        }
    }
    return preview;
}

bool SWMMModelLayer::changeFlowUnits(int flowUnits, bool convert, bool dryRun,
                                     UnitsChangeReport *report)
{
    UnitsChangeReport local;
    UnitsChangeReport &r = report ? *report : local;
    r = UnitsChangeReport{};
    if (!m_engine) {
        r.status = SWMM_ERR_BADHANDLE;
        return false;
    }
    SWMM_UnitsChangeSummary summary{};
    r.status = swmm_model_change_flow_units(
        m_engine, flowUnits, convert ? SWMM_UNITS_CONVERT_VALUES : SWMM_UNITS_KEEP_VALUES,
        dryRun ? 1 : 0, &summary);
    r.blocked = summary.blocked != 0;
    r.valuesChanged = summary.values_changed;
    r.sectionsChanged = summary.sections_changed;
    r.rulesChanged = summary.rules_changed;
    r.reviewItems = summary.review_items;
    r.reloaded = summary.reloaded != 0;
    const int rows = swmm_model_units_change_detail_count(m_engine);
    QByteArray subject(512, '\0'), before(1 << 16, '\0'), after(1 << 16, '\0');
    for (int i = 0; i < rows; ++i) {
        UnitsChangeReport::Row row;
        int rc = SWMM_ERR_BUFSIZE;
        while (rc == SWMM_ERR_BUFSIZE) {
            rc = swmm_model_units_change_detail(
                m_engine, i, &row.kind, &row.count, subject.data(), int(subject.size()),
                before.data(), int(before.size()), after.data(), int(after.size()));
            if (rc == SWMM_ERR_BUFSIZE) { // a long rule: grow and read the row again
                subject.resize(subject.size() * 4);
                before.resize(before.size() * 4);
                after.resize(after.size() * 4);
            }
        }
        if (rc != SWMM_OK)
            continue;
        row.subject = QString::fromUtf8(subject.constData());
        row.before = QString::fromUtf8(before.constData());
        row.after = QString::fromUtf8(after.constData());
        r.rows << row;
    }
    if (r.status != SWMM_OK || dryRun)
        return r.status == SWMM_OK;

    // Every stored number may have changed (and Keep reopened the model on this handle):
    // reload the registries and the caches the way an engine replacement does.
    resetDataObjectRegistries();
    rebuildFromEngine();
    emit optionsChanged({QStringLiteral("FLOW_UNITS")});
    return true;
}

void SWMMModelLayer::resetDataObjectRegistries()
{
    for (void **handle :
         {&m_tsRegistryEngineHandle, &m_patternRegistryEngineHandle, &m_curveRegistryEngineHandle,
          &m_controlRuleRegistryEngineHandle, &m_transectRegistryEngineHandle,
          &m_streetRegistryEngineHandle, &m_sectionGeometryRegistryEngineHandle,
          &m_pollutantRegistryEngineHandle, &m_landUseRegistryEngineHandle,
          &m_aquiferRegistryEngineHandle, &m_snowpackRegistryEngineHandle,
          &m_inletRegistryEngineHandle, &m_lidControlRegistryEngineHandle})
        *handle = nullptr;
    m_tablePartitionDirty = true;
    emit dataObjectsChanged();
}

bool SWMMModelLayer::applyLinkLength(int linkIdx, double length)
{
    if (!m_engine || !isConduit(linkIdx))
        return false;
    if (swmm_link_set_length(m_engine, linkIdx, length) != 0)
        return false;
    if (linkIdx >= 0 && linkIdx < m_links.size())
        emit attributeChanged(m_links[linkIdx].name);
    return true;
}

// Slice SC.1 — Cross-section / barrels / culvert-code writes. The
// cross-section mutation invalidates the link's full-flow capacity
// cache so any capacity-styled map symbology rerenders on the next
// paint tick — the `attributeChanged` signal is what kicks it.
//
// Regulator section edits use the shared checked record writer; legacy conduit
// section/barrel/culvert facades retain their established paths.
bool SWMMModelLayer::pushLinkStructureEdits(const QString &name,
                                              const QMap<QString, QVariant> &fields, QString *error)
{
    const int link = m_engine ? swmm_link_index(m_engine, name.toUtf8().constData()) : -1;
    int type = -1;
    if (link < 0 || swmm_link_get_type(m_engine, link, &type) != SWMM_OK ||
        (type != SWMM_LINK_ORIFICE && type != SWMM_LINK_WEIR && type != SWMM_LINK_OUTLET))
        return false;
    SWMMAttributeTableModel source;
    source.setSource(this, type == SWMM_LINK_ORIFICE ? CatOrifices :
                           type == SWMM_LINK_WEIR ? CatWeirs : CatOutlets);
    QMap<QString, QVariant> edits;
    for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
        bool found = false;
        for (const auto &spec : source.columnSpecs())
            if (spec.setter == it.key()) { edits[spec.key] = it.value(); found = true; break; }
        if (!found) return false;
    }
    return source.applyScalarEdits({name}, edits,
                                  m_editCanvas ? m_editCanvas->undoStack() : nullptr, error);
}

bool SWMMModelLayer::applyLinkXsect(int linkIdx, int shape, double g1, double g2, double g3,
                                    double g4)
{
    if (!m_engine || linkIdx < 0 || linkIdx >= m_links.size())
        return false;
    int type = -1;
    if (swmm_link_get_type(m_engine, linkIdx, &type) != SWMM_OK) return false;
    if (type == SWMM_LINK_ORIFICE || type == SWMM_LINK_WEIR)
        return pushLinkStructureEdits(m_links[linkIdx].name,
            {{"link_xsect_shape", shape}, {"link_xsect_geom1", g1}, {"link_xsect_geom2", g2},
             {"link_xsect_geom3", g3}, {"link_xsect_geom4", g4}});
    if (swmm_link_set_xsect(m_engine, linkIdx, shape, g1, g2, g3, g4) != 0)
        return false;
    emit attributeChanged(m_links[linkIdx].name);
    return true;
}

bool SWMMModelLayer::applyLinkBarrels(int linkIdx, int barrels)
{
    if (!m_engine || linkIdx < 0 || linkIdx >= m_links.size() || barrels < 1)
        return false;
    if (swmm_link_set_barrels(m_engine, linkIdx, barrels) != 0)
        return false;
    emit attributeChanged(m_links[linkIdx].name);
    return true;
}

bool SWMMModelLayer::applyLinkCulvertCode(int linkIdx, int code)
{
    if (!m_engine || linkIdx < 0 || linkIdx >= m_links.size())
        return false;
    if (swmm_link_set_culvert_code(m_engine, linkIdx, code) != 0)
        return false;
    emit attributeChanged(m_links[linkIdx].name);
    return true;
}

// Type conversion — wraps swmm_node_convert / swmm_link_convert and keeps
// the cached SoA type in sync. The SoA nodeType/linkType is otherwise only
// written at loadModel/applyNodeAdd, so without the explicit update here the
// category buckets, map symbol, and Object Browser placement would go stale
// after a conversion (reloadGeometry() does not re-read types from the
// engine). Positions are unchanged by a type-only edit, so kd-trees, scene
// coords, and the index-keyed selection/hidden flag arrays all stay valid.
namespace
{
/**
 * @param[in] res Engine conversion result whose arrays remain valid for duration of copy.
 * @param[out] outCleared Optional list cleared and filled with UTF-8 cleared-field names.
 * @param[out] outWarnings Optional list cleared and filled with UTF-8 topology warnings.
 * @note Copies strings before caller frees engine result; does not free ownership or emit.
 */
void marshalConversionResult(const SWMM_ConversionResult &res, QStringList *outCleared,
                             QStringList *outWarnings)
{
    if (outCleared) {
        outCleared->clear();
        for (int i = 0; i < res.n_cleared; ++i)
            outCleared->append(QString::fromUtf8(res.cleared_fields[i]));
    }
    if (outWarnings) {
        outWarnings->clear();
        for (int i = 0; i < res.n_warnings; ++i)
            outWarnings->append(QString::fromUtf8(res.warnings[i]));
    }
}
} // namespace

QList<TypeConversionOutcome> SWMMModelLayer::convertTypes(const TypeConversionRequest &request,
                                                          bool apply)
{
    QList<TypeConversionOutcome> outcomes;
    QList<int> positions, indices;
    QSet<SWMMObjectRef> seen;
    const bool nodes = request.family == SWMMObjectRef::Node;
    for (const auto &ref : request.objects) {
        if (seen.contains(ref))
            continue;
        seen.insert(ref);
        TypeConversionOutcome item;
        item.object = ref;
        if (ref.objectType != request.family || (!nodes && request.family != SWMMObjectRef::Link)) {
            item.reason = nodes ? tr("Only nodes can be converted to this type.")
                                : tr("Only links can be converted to this type.");
        } else {
            const int idx = nodes ? nodeIndex(ref.name) : linkIndex(ref.name);
            const QByteArray id = ref.name.toUtf8();
            const int live = nodes ? swmm_node_index(m_engine, id.constData())
                                   : swmm_link_index(m_engine, id.constData());
            if (idx < 0 || live < 0) {
                item.reason = tr("Object no longer exists.");
            } else if (idx != live) {
                item.reason = tr("The model changed and this object could not be matched.");
            } else {
                positions.append(outcomes.size());
                indices.append(idx);
            }
        }
        outcomes.append(item);
    }
    if (indices.isEmpty())
        return outcomes;

    int design = -1, capture = -1;
    if (nodes && request.target == SWMM_CONVERT_INLET && m_engine) {
        design = request.topologyOnly && !apply
                     ? -2
                     : swmm_inlet_index(m_engine, request.design.toUtf8().constData());
        capture = swmm_node_index(m_engine, request.capture.toUtf8().constData());
    }
    QList<SWMM_TypeChange> rows(indices.size());
    const int rc =
        swmm_convert_types(m_engine, nodes, request.target, indices.constData(), indices.size(),
                           design, capture, request.placement, apply, rows.data());
    // No signals or event loops occur between engine validation and cache synchronization.
    std::optional<BulkEdit> bulk;
    if (apply && rc == SWMM_OK)
        bulk.emplace(this);
    for (qsizetype i = 0; i < rows.size(); ++i) {
        auto &item = outcomes[positions[i]];
        auto &row = rows[i];
        item.source = row.source_type;
        const int status = rc == SWMM_OK ? row.status : rc;
        if (status != SWMM_OK) {
            if (row.dependency_node >= 0 && !nodes && status == 609) {
                item.reason =
                    tr("Junction %1 requires two conduits (rule 609).")
                        .arg(QString::fromUtf8(swmm_node_id(m_engine, row.dependency_node)));
            } else if (!nodes && status == 635) {
                item.reason = tr("This conduit hosts an inlet usage. Remove the assignment first.");
            } else if (nodes && status == 619 && request.target == SWMM_CONVERT_INLET) {
                item.reason = tr("An inlet junction requires dynamic-wave routing (rule 619).");
            } else if (status == 627) {
                item.reason = tr(
                    "An inlet capture node must remain a separate, nonvirtual receiver (rule 627).");
            } else if (status >= 609 && status <= 635) {
                item.reason = virtualJunctionRuleText(status);
            } else {
                item.reason = QString::fromUtf8(swmm_error_message(status));
            }
        } else if (item.source == request.target) {
            item.state = TypeConversionOutcome::AlreadyTarget;
        } else if (!apply) {
            item.state = TypeConversionOutcome::Eligible;
        } else {
            item.state = TypeConversionOutcome::Converted;
            marshalConversionResult(row.details, &item.cleared, &item.warnings);
            const int idx = indices[i];
            if (nodes) {
                auto &node = m_nodes[idx];
                node.nodeType = request.target >= SWMM_CONVERT_VIRTUAL ? int(SWMM_NODE_JUNCTION)
                                                                       : request.target;
                node.isVirtual = request.target >= SWMM_CONVERT_VIRTUAL;
                node.isInlet = request.target == SWMM_CONVERT_INLET;
            } else {
                m_links[idx].linkType = request.target;
            }
            m_bulkTypeChanges.insert(item.object);
            m_inletConnectorsDirty = true;
        }
        swmm_conversion_result_free(&row.details);
    }
    return outcomes;
}

bool SWMMModelLayer::applyNodeConvert(const QString &name, int newNodeType, QStringList *outCleared,
                                      QStringList *outWarnings, QString *outError)
{
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int soaIdx = nodeIndex(name);
    const int idx = swmm_node_index(m_engine, name.toUtf8().constData());
    if (soaIdx < 0 || idx < 0) {
        if (outError)
            *outError = tr("Node \"%1\" not found.").arg(name);
        return false;
    }

    SWMM_ConversionResult res{};
    const int rc = swmm_node_convert(m_engine, idx, newNodeType, &res);
    if (rc != SWMM_OK) {
        if (outError)
            *outError = tr("Engine rejected conversion (error %1).").arg(rc);
        swmm_conversion_result_free(&res);
        return false;
    }
    marshalConversionResult(res, outCleared, outWarnings);
    swmm_conversion_result_free(&res);

    m_nodes[soaIdx].nodeType = newNodeType;
    m_nodes[soaIdx].isVirtual = 0; // engine clears the flag on any conversion
    m_nodes[soaIdx].isInlet = 0;   // …and the inlet flag with it
    // The engine keeps a footprint across conversions; it shows while the node is a storage unit.
    m_nodes[soaIdx].footprint = nodeGeomFromEngine(m_engine, idx).footprint;
    refreshSceneCoordsForNode(soaIdx);
    m_inletConnectorsDirty = true;
    rebuildCategoryIndex();

    m_needsRebuild = true; // scene items are bucketed by type
    emit repaintRequested();
    emit geometryChanged();
    emit attributeChanged(name);
    return true;
}

bool SWMMModelLayer::applyLinkConvert(const QString &name, int newLinkType, QStringList *outCleared,
                                      QStringList *outWarnings, QString *outError)
{
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int soaIdx = linkIndex(name);
    const int idx = swmm_link_index(m_engine, name.toUtf8().constData());
    if (soaIdx < 0 || idx < 0) {
        if (outError)
            *outError = tr("Link \"%1\" not found.").arg(name);
        return false;
    }

    SWMM_ConversionResult res{};
    const int rc = swmm_link_convert(m_engine, idx, newLinkType, &res);
    if (rc != SWMM_OK) {
        if (outError)
            *outError = tr("Engine rejected conversion (error %1).").arg(rc);
        swmm_conversion_result_free(&res);
        return false;
    }
    marshalConversionResult(res, outCleared, outWarnings);
    swmm_conversion_result_free(&res);

    m_links[soaIdx].linkType = newLinkType;
    rebuildCategoryIndex();

    m_needsRebuild = true; // scene items are bucketed by type
    emit repaintRequested();
    emit geometryChanged();
    emit attributeChanged(name);
    return true;
}

namespace
{
class LinkEndpointEditCommand final : public QUndoCommand
{
public:
    LinkEndpointEditCommand(SWMMModelLayer *layer, int link, bool upstream, int before, int after)
        : m_layer(layer), m_link(QString::fromUtf8(swmm_link_id(layer->engine(), link))),
          m_upstream(upstream), m_before(QString::fromUtf8(swmm_node_id(layer->engine(), before))),
          m_after(QString::fromUtf8(swmm_node_id(layer->engine(), after)))
    {
        setText(upstream ? QObject::tr("Change upstream node")
                         : QObject::tr("Change downstream node"));
    }
    void redo() override { apply(m_after, false); }
    void undo() override { apply(m_before, true); }

private:
    void apply(const QString &node, bool undoing)
    {
        if (!m_layer)
            return;
        const auto engine = m_layer->engine();
        const int link = swmm_link_index(engine, m_link.toUtf8().constData());
        // D4: in ELEVATION mode the moved end keeps its elevation; the first apply records the
        // depths so an undo puts them back exactly.
        if (!undoing && !m_linkEnds)
            m_linkEnds = linkoffsetdisplay::linkEndDepthsOf(engine, link);
        if (!m_layer->applyLinkEndpoint(link, m_upstream,
                                        swmm_node_index(engine, node.toUtf8().constData())))
            setObsolete(true);
        else if (undoing && m_linkEnds)
            linkoffsetdisplay::restoreLinkEndDepths(engine, *m_linkEnds);
    }
    QPointer<SWMMModelLayer> m_layer;
    QString m_link;
    bool m_upstream;
    QString m_before, m_after;
    std::optional<std::vector<linkoffsetdisplay::LinkEndDepth>> m_linkEnds; ///< D4 undo record
};
} // namespace

bool SWMMModelLayer::pushLinkEndpointEdit(int linkIdx, bool upstream, int nodeIdx)
{
    if (!linkendpoint::allowed(m_engine, linkIdx, upstream, nodeIdx))
        return false;
    int before = -1;
    const int rc = upstream ? swmm_link_get_from_node(m_engine, linkIdx, &before)
                            : swmm_link_get_to_node(m_engine, linkIdx, &before);
    if (rc != SWMM_OK)
        return false;
    if (before == nodeIdx)
        return true;
    if (m_editCanvas && m_editCanvas->undoStack()) {
        m_editCanvas->undoStack()->push(
            new LinkEndpointEditCommand(this, linkIdx, upstream, before, nodeIdx));
        return true;
    }
    return applyLinkEndpoint(linkIdx, upstream, nodeIdx);
}

bool SWMMModelLayer::applyLinkEndpoint(int linkIdx, bool upstream, int nodeIdx)
{
    if (linkIdx < 0 || linkIdx >= m_links.size() || nodeIdx < 0 || nodeIdx >= m_nodes.size() ||
        !linkendpoint::allowed(m_engine, linkIdx, upstream, nodeIdx))
        return false;
    auto &link = m_links[linkIdx];
    int from = -1, to = -1;
    if (swmm_link_get_from_node(m_engine, linkIdx, &from) != SWMM_OK ||
        swmm_link_get_to_node(m_engine, linkIdx, &to) != SWMM_OK)
        return false;
    if (nodeIdx == (upstream ? from : to))
        return true;
    if (upstream)
        from = nodeIdx;
    else
        to = nodeIdx;
    linkoffsetdisplay::ClampLog clamps;
    if (linkoffsetdisplay::writeLinkNodes(m_engine, linkIdx, from, to) != SWMM_OK)
        return false;
    reportClampedLinkEnds(clamps.links);
    link.fromNodeIdx = from;
    link.toNodeIdx = to;
    const auto full = cachedLinkPolyline(linkIdx);
    if (!full.isEmpty() && linkIdx < m_linkBboxes.size()) {
        double x0 = full.first().x(), x1 = x0;
        double y0 = full.first().y(), y1 = y0;
        for (const auto &point : full) {
            x0 = std::min(x0, point.x());
            x1 = std::max(x1, point.x());
            y0 = std::min(y0, point.y());
            y1 = std::max(y1, point.y());
        }
        m_linkBboxes[linkIdx] = MapExtent(x0, y0, x1, y1);
    }
    refreshSceneCoordsForLink(linkIdx);
    m_linkGrid.rebuild(m_linkSceneBBoxes);
    ++m_geomRevision;
    m_needsRebuild = true;
    emit geometryChanged();
    emit repaintRequested();
    emit attributeChanged(link.name);
    emit modelEdited();
    return true;
}

// Direction flip — the upstream node becomes the downstream node and vice
// versa, with the physical link left exactly where it was. Everything that is
// attached to a *specific end* has to travel with that end, which is why the
// conduit branch below swaps the offset and loss-coefficient pairs rather than
// leaving them on their slots; the engine performs the same swap internally
// when it reverses an adverse-slope conduit at parse time (PostParseResolver).
// The parse-time-derived fields it also fixes there (links.direction, conduit
// slope) are not exposed by any C API and are recomputed from node1/node2 on
// the next open, so there is nothing to do about them here.
bool SWMMModelLayer::applyLinkFlip(int linkIdx)
{
    if (!m_engine || linkIdx < 0 || linkIdx >= m_links.size())
        return false;

    int fromIdx = -1;
    int toIdx = -1;
    if (swmm_link_get_from_node(m_engine, linkIdx, &fromIdx) != SWMM_OK)
        return false;
    if (swmm_link_get_to_node(m_engine, linkIdx, &toIdx) != SWMM_OK)
        return false;
    if (swmm_link_set_nodes(m_engine, linkIdx, toIdx, fromIdx) != SWMM_OK)
        return false;

    // Conduits are the only links with a value at each end: orifices, weirs
    // and outlets carry a single crest offset in offset_up and never use
    // offset_dn (see convertLinkOffsets), so swapping would move the real
    // value into a dead slot.
    linkoffsetdisplay::ClampLog clamps;
    if (isConduit(linkIdx)) {
        double up = 0.0, dn = 0.0;
        if (swmm_link_get_offset_up(m_engine, linkIdx, &up) == SWMM_OK &&
            swmm_link_get_offset_dn(m_engine, linkIdx, &dn) == SWMM_OK) {
            swmm_link_set_offset_up(m_engine, linkIdx, dn);
            swmm_link_set_offset_dn(m_engine, linkIdx, up);
        }

        double inlet = 0.0, outlet = 0.0, avg = 0.0;
        if (swmm_link_get_loss_coeff(m_engine, linkIdx, &inlet, &outlet, &avg) == SWMM_OK)
            swmm_link_set_loss_coeff(m_engine, linkIdx, outlet, inlet, avg);
    } else if (linkoffsetdisplay::elevationMode(m_engine)) {
        // D4: in ELEVATION mode the crest keeps its elevation, now measured from the new
        // from-node (clamped at 0, as EPA SWMM does at run time). DEPTH mode keeps the depth.
        double fromInvert = 0.0, toInvert = 0.0;
        if (swmm_node_get_invert_elev(m_engine, fromIdx, &fromInvert) == SWMM_OK &&
            swmm_node_get_invert_elev(m_engine, toIdx, &toInvert) == SWMM_OK)
            linkoffsetdisplay::shiftEndDepth(m_engine, linkIdx, true, fromInvert - toInvert);
    }
    reportClampedLinkEnds(clamps.links);

    std::swap(m_links[linkIdx].fromNodeIdx, m_links[linkIdx].toNodeIdx);

    // Interior vertices are stored upstream → downstream, so they have to be
    // reversed or the drawn polyline zig-zags between the swapped endpoints.
    // applyLinkInteriorVertices carries the whole geometry-edit contract:
    // engine write, cached vertices, bbox, scene coords, m_needsRebuild,
    // repaintRequested() and modelEdited().
    QVector<QPointF> interior = m_links[linkIdx].vertices;
    std::reverse(interior.begin(), interior.end());
    applyLinkInteriorVertices(linkIdx, interior);

    // The From/To cells and the swapped offsets are attribute data; the
    // geometry path above does not announce them.
    emit attributeChanged(m_links[linkIdx].name);
    return true;
}

// ---------------------------------------------------------------------------
// Virtual junctions — split / fuse / flag
// (engine-side semantics; see workplans/VIRTUAL_JUNCTION_GUI_PLAN_2026-08-01.md)
// ---------------------------------------------------------------------------

void SWMMModelLayer::reportClampedLinkEnds(const std::vector<std::string> &links)
{
    if (links.empty())
        return;
    QStringList names;
    names.reserve(int(links.size()));
    for (const std::string &link : links)
        names << QString::fromStdString(link);
    emit linkEndsClamped(names);
}

QString SWMMModelLayer::linkEndsClampedText(const QStringList &links)
{
    QStringList unique = links;
    unique.removeDuplicates();
    const QStringList first = unique.mid(0, 5);
    return tr("%n link offset(s) fell below the node invert and were set to 0: %1%2.", nullptr,
              int(links.size()))
        .arg(first.join(QStringLiteral(", ")),
             unique.size() > first.size() ? QStringLiteral(", …") : QString());
}

QString SWMMModelLayer::virtualJunctionRuleText(int code)
{
    switch (code) {
    case 609:
        return tr("A virtual junction must connect exactly two conduits "
                  "(no pumps, orifices, weirs or outlets).");
    case 611:
        return tr("The two conduits must have identical cross sections "
                  "(shape, dimensions and barrels).");
    case 613:
        return tr("Both conduit offsets at the node must be zero "
                  "(invert continuity).");
    case 615:
        return tr("The conduit inverts do not agree at the node.");
    case 617:
        return tr("A virtual junction cannot be coupled to a 2D "
                  "surface mesh (it has no opening).");
    case 619:
        return tr("Virtual junctions require dynamic-wave (DYNWAVE) "
                  "flow routing.");
    case 621:
        return tr("Too many items on the [VIRTUAL_JUNCTIONS] line.");
    // Inlet-junction rules (INLET_EDITOR_AND_INLET_JUNCTION_GUI_PLAN §3.3).
    case 623:
        return tr("An inlet junction sits between two STREET conduits "
                  "(RECT_OPEN or TRAPEZOIDAL for a drop inlet).");
    case 625:
        return tr("The inlet design named on this row does not exist.");
    case 627:
        return tr("The capture node must be an existing node other "
                  "than the inlet itself, and not a virtual or inlet "
                  "junction.");
    case 629:
        return tr("An inlet cannot be placed on both conduits of an "
                  "inlet-junction pair.");
    case 631:
        return tr("Too many items on the [INLET_USAGE] line.");
    case 633:
        return tr("This inlet junction has no inlet design assigned.");
    case 635:
        return tr("The inlet design is not compatible with the host's "
                  "cross section (gutter inlets need STREET; drop "
                  "inlets need RECT_OPEN or TRAPEZOIDAL).");
    default:
        return tr("Engine error %1.").arg(code);
    }
}

bool SWMMModelLayer::applySetVirtual(const QString &name, bool makeVirtual, QString *outError)
{
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int idx = swmm_node_index(m_engine, name.toUtf8().constData());
    if (idx < 0 || idx >= m_nodes.size()) {
        if (outError)
            *outError = tr("Node \"%1\" not found.").arg(name);
        return false;
    }

    const int rc = swmm_node_set_virtual(m_engine, idx, makeVirtual ? 1 : 0);
    if (rc != SWMM_OK) {
        if (outError)
            *outError = virtualJunctionRuleText(rc);
        return false;
    }

    m_nodes[idx].isVirtual = makeVirtual ? 1 : 0;
    // Demoting to a plain junction also drops the inlet role (an inlet
    // junction is a virtual junction; the engine clears both).
    if (!makeVirtual) {
        m_nodes[idx].isInlet = 0;
        m_inletConnectorsDirty = true;
    }
    m_needsRebuild = true; // marker symbol keys off the flag
    emit repaintRequested();
    emit attributeChanged(name);
    return true;
}

// Cache sync shared by every conduit-split entry point (plain virtual split
// and swmm_conduit_split_inlet). The engine appends the inserted node and the
// new downstream conduit at the tail of their arrays and partitions the
// original conduit's interior vertices, so all three caches move together.
void SWMMModelLayer::syncSplitCaches(int li, int newNode, int newLink, const QString &newNodeName,
                                     const QString &newLinkName, const QString &origLinkName,
                                     int isVirtual, int isInlet)
{
    // Interior-vertex reader (engine GET returns the FULL polyline
    // [from-node, interior..., to-node]; the cache stores interior only).
    auto readInterior = [this](int engLink) {
        QVector<QPointF> interior;
        int vc = 0;
        swmm_spatial_get_link_vertex_count(m_engine, engLink, &vc);
        if (vc > 2) {
            QVector<double> vx(vc), vy(vc);
            swmm_spatial_get_link_vertices(m_engine, engLink, vx.data(), vy.data(), vc);
            interior.reserve(vc - 2);
            for (int i = 1; i + 1 < vc; ++i)
                interior.append(QPointF(vx[i], vy[i]));
        }
        return interior;
    };

    // --- New node cache entry (engine appended at the tail) ---
    NodeGeom ng;
    ng.name = newNodeName;
    ng.nodeType = 0; // JUNCTION type code
    ng.objectType = 0;
    ng.isVirtual = isVirtual;
    ng.isInlet = isInlet;
    double nx = 0.0, ny = 0.0;
    swmm_spatial_get_node_coord(m_engine, newNode, &nx, &ny);
    ng.x = nx;
    ng.y = ny;
    m_nodes.append(ng);
    forgetStaleObjectState(newNodeName, kKindNode);
    refreshSceneCoordsForNode(m_nodes.size() - 1);
    if (m_nodeSelectedFlag.size() < size_t(m_nodes.size()))
        m_nodeSelectedFlag.resize(m_nodes.size(), 0);
    if (m_nodeHiddenFlag.size() < size_t(m_nodes.size()))
        m_nodeHiddenFlag.resize(m_nodes.size(), 0);

    // --- New downstream conduit cache entry ---
    LinkGeom lg;
    lg.name = newLinkName;
    lg.linkType = 0; // CONDUIT
    int lfrom = -1, lto = -1;
    swmm_link_get_from_node(m_engine, newLink, &lfrom);
    swmm_link_get_to_node(m_engine, newLink, &lto);
    lg.fromNodeIdx = lfrom;
    lg.toNodeIdx = lto;
    lg.vertices = readInterior(newLink);
    m_links.append(lg);
    // `<base>_B` is exactly the name an earlier, since-fused split had — and
    // the name its hidden / selected state was left under (see
    // forgetStaleObjectState). Must precede rebuildCategoryIndex() below,
    // which recounts hidden objects per category.
    forgetStaleObjectState(newLinkName, kKindLink);
    appendLinkSceneEntry();

    // --- Original conduit: downstream end moved to the new node, interior
    //     vertices partitioned by the engine ---
    m_links[li].toNodeIdx = newNode;
    m_links[li].vertices = readInterior(li);
    refreshSceneCoordsForLink(li);

    rebuildCategoryIndex();
    m_kdDirty = true;
    m_needsRebuild = true;
    m_inletConnectorsDirty = true;
    recomputeExtentFromCaches();
    if (m_batchedItem)
        m_batchedItem->refreshBoundingRect();
    emit repaintRequested();
    emit geometryChanged();
    emit attributeChanged(origLinkName);
}

bool SWMMModelLayer::applyInsertVirtualJunction(const QString &linkName, double t,
                                                const QString &newNodeName,
                                                const QString &newLinkName, int *outNodeIdx,
                                                int *outLinkIdx, QString *outError)
{
    if (outNodeIdx)
        *outNodeIdx = -1;
    if (outLinkIdx)
        *outLinkIdx = -1;
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int li = swmm_link_index(m_engine, linkName.toUtf8().constData());
    if (li < 0 || li >= m_links.size()) {
        if (outError)
            *outError = tr("Conduit \"%1\" not found.").arg(linkName);
        return false;
    }

    int newNode = -1, newLink = -1;
    const int rc = swmm_conduit_split(m_engine, li, t, newNodeName.toUtf8().constData(),
                                      newLinkName.toUtf8().constData(),
                                      /*make_virtual=*/1, &newNode, &newLink);
    if (newNode < 0 || newLink < 0) {
        if (outError)
            *outError = (rc == SWMM_ERR_BADPARAM)
                            ? tr("Split rejected: invalid position or duplicate name.")
                            : virtualJunctionRuleText(rc);
        return false;
    }

    syncSplitCaches(li, newNode, newLink, newNodeName, newLinkName, linkName,
                    /*isVirtual=*/(rc == SWMM_OK) ? 1 : 0, /*isInlet=*/0);

    if (outNodeIdx)
        *outNodeIdx = newNode;
    if (outLinkIdx)
        *outLinkIdx = newLink;

    if (rc != SWMM_OK) {
        // The split stood but the virtual flag was refused (should not happen
        // from the gated map tool). Surface the rule so the caller can react;
        // the inserted node remains a regular junction.
        if (outError)
            *outError = virtualJunctionRuleText(rc);
        return false;
    }
    return true;
}

bool SWMMModelLayer::applyFuseVirtualJunction(const QString &nodeName, QString *outError)
{
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int ni = swmm_node_index(m_engine, nodeName.toUtf8().constData());
    if (ni < 0 || ni >= m_nodes.size()) {
        if (outError)
            *outError = tr("Node \"%1\" not found.").arg(nodeName);
        return false;
    }
    if (!m_nodes[ni].isVirtual) {
        if (outError)
            *outError = tr("\"%1\" is not a virtual junction.").arg(nodeName);
        return false;
    }

    // Identify the downstream conduit BEFORE the engine deletes it.
    int dn = -1;
    for (int i = 0; i < m_links.size(); ++i) {
        if (m_links[i].fromNodeIdx == ni) {
            dn = i;
            break;
        }
    }

    int surviving = -1;
    const int rc = swmm_virtual_junction_fuse(m_engine, ni, &surviving);
    if (rc != SWMM_OK) {
        if (outError)
            *outError = (rc == SWMM_ERR_BADPARAM)
                            ? tr("\"%1\" is not a virtual junction.").arg(nodeName)
                            : virtualJunctionRuleText(rc);
        return false;
    }

    syncFuseCaches(ni, dn, surviving);
    return true;
}

bool SWMMModelLayer::applyInsertJunctionSplit(const QString &linkName, double t,
                                              const QString &newNodeName,
                                              const QString &newLinkName, int *outNodeIdx,
                                              int *outLinkIdx, QString *outError)
{
    if (outNodeIdx)
        *outNodeIdx = -1;
    if (outLinkIdx)
        *outLinkIdx = -1;
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int li = swmm_link_index(m_engine, linkName.toUtf8().constData());
    if (li < 0 || li >= m_links.size()) {
        if (outError)
            *outError = tr("Conduit \"%1\" not found.").arg(linkName);
        return false;
    }

    int newNode = -1, newLink = -1;
    // make_virtual = 0: a plain junction. No VJ rule validation runs, so the
    // only failure mode here is the split's own rejection.
    const int rc = swmm_conduit_split(m_engine, li, t, newNodeName.toUtf8().constData(),
                                      newLinkName.toUtf8().constData(),
                                      /*make_virtual=*/0, &newNode, &newLink);
    if (rc != SWMM_OK || newNode < 0 || newLink < 0) {
        if (outError)
            *outError = (rc == SWMM_ERR_BADPARAM)
                            ? tr("Split rejected: invalid position, duplicate name, or the "
                                 "link is not a conduit.")
                            : virtualJunctionRuleText(rc);
        return false;
    }

    syncSplitCaches(li, newNode, newLink, newNodeName, newLinkName, linkName,
                    /*isVirtual=*/0, /*isInlet=*/0);

    if (outNodeIdx)
        *outNodeIdx = newNode;
    if (outLinkIdx)
        *outLinkIdx = newLink;
    return true;
}

bool SWMMModelLayer::applyFuseJunctionSplit(const QString &nodeName, QString *outError)
{
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int ni = swmm_node_index(m_engine, nodeName.toUtf8().constData());
    if (ni < 0 || ni >= m_nodes.size()) {
        if (outError)
            *outError = tr("Node \"%1\" not found.").arg(nodeName);
        return false;
    }

    // Borrow the virtual-junction inverse: flag, fuse, and roll the flag back
    // if the fuse is refused (a third link attached since the split, say) so a
    // failed undo cannot leave a spurious virtual junction behind.
    const bool wasVirtual = m_nodes[ni].isVirtual != 0;
    if (!wasVirtual && !applySetVirtual(nodeName, true, outError))
        return false;

    if (!applyFuseVirtualJunction(nodeName, outError)) {
        if (!wasVirtual)
            applySetVirtual(nodeName, false);
        return false;
    }
    return true;
}

// Cache sync shared by both fuse entry points (plain virtual fuse and
// swmm_inlet_junction_fuse). Mirrors the engine's deletions: node first
// (which fixes up link from/to indices), then the retired downstream conduit,
// then the surviving conduit's new downstream end + merged vertices.
void SWMMModelLayer::syncFuseCaches(int ni, int dn, int surviving)
{
    m_nodes.removeAt(ni);
    compactNodeSceneEntry(ni);
    if (dn >= 0) {
        m_links.removeAt(dn);
        compactLinkSceneEntry(dn);
    }

    // Surviving conduit: new downstream end + merged interior vertices.
    if (surviving >= 0 && surviving < m_links.size()) {
        int lfrom = -1, lto = -1;
        swmm_link_get_from_node(m_engine, surviving, &lfrom);
        swmm_link_get_to_node(m_engine, surviving, &lto);
        m_links[surviving].fromNodeIdx = lfrom;
        m_links[surviving].toNodeIdx = lto;
        QVector<QPointF> interior;
        int vc = 0;
        swmm_spatial_get_link_vertex_count(m_engine, surviving, &vc);
        if (vc > 2) {
            QVector<double> vx(vc), vy(vc);
            swmm_spatial_get_link_vertices(m_engine, surviving, vx.data(), vy.data(), vc);
            interior.reserve(vc - 2);
            for (int i = 1; i + 1 < vc; ++i)
                interior.append(QPointF(vx[i], vy[i]));
        }
        m_links[surviving].vertices = interior;
        refreshSceneCoordsForLink(surviving);
    }

    rebuildCategoryIndex();
    m_kdDirty = true;
    m_needsRebuild = true;
    m_inletConnectorsDirty = true;
    recomputeExtentFromCaches();
    if (m_batchedItem)
        m_batchedItem->refreshBoundingRect();
    emit repaintRequested();
    emit geometryChanged();
}

// ---------------------------------------------------------------------------
// Inlet junctions and inlet usage
// (workplans/INLET_EDITOR_AND_INLET_JUNCTION_GUI_PLAN_2026-09-05.md §2.4/§3)
// ---------------------------------------------------------------------------

bool SWMMModelLayer::engineSupportsInletJunctions() const
{
    if (m_inletJunctionSupport >= 0)
        return m_inletJunctionSupport == 1;
    if (!m_engine)
        return false; // do not cache a verdict without an engine

    // There is no capability manifest yet (MULTI_ENGINE V2), so the probe is
    // the pattern used for the FV / transport option groups: ask the engine
    // and cache the answer. swmm_inlet_usage_count returns -1 on any engine
    // that does not implement the surface; the node flag is the second half
    // of the same feature and only answerable when a node exists.
    bool ok = (swmm_inlet_usage_count(m_engine) >= 0);
    if (ok && swmm_node_count(m_engine) > 0) {
        int isInlet = 0;
        ok = (swmm_node_is_inlet(m_engine, 0, &isInlet) == SWMM_OK);
    }
    m_inletJunctionSupport = ok ? 1 : 0;
    return ok;
}

bool SWMMModelLayer::inletUsageFor(int hostKind, int hostIdx, SWMM_InletUsage *out) const
{
    if (!m_engine || !out || hostIdx < 0)
        return false;
    const int row = (hostKind == SWMM_INLET_HOST_NODE)
                        ? swmm_inlet_usage_find_node(m_engine, hostIdx)
                        : swmm_inlet_usage_find_link(m_engine, hostIdx);
    if (row < 0)
        return false;
    return swmm_inlet_usage_get(m_engine, row, out) == SWMM_OK;
}

bool SWMMModelLayer::applySetInletUsage(const SWMM_InletUsage &usage, QString *outError)
{
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    int row = -1;
    const int rc = swmm_inlet_usage_set(m_engine, &usage, &row);
    if (rc != SWMM_OK) {
        if (outError)
            *outError = virtualJunctionRuleText(rc);
        return false;
    }

    // Name the host so every mediated view (property tree, attribute table,
    // object browser) re-reads exactly the row that changed.
    QString hostName;
    if (usage.host_kind == SWMM_INLET_HOST_NODE) {
        if (const char *id = swmm_node_id(m_engine, usage.host_idx))
            hostName = QString::fromUtf8(id);
    } else if (const char *id = swmm_link_id(m_engine, usage.host_idx)) {
        hostName = QString::fromUtf8(id);
    }

    m_inletConnectorsDirty = true;
    markEdited();
    emit repaintRequested();
    if (!hostName.isEmpty())
        emit attributeChanged(hostName);
    return true;
}

bool SWMMModelLayer::applyRemoveInletUsage(int hostKind, int hostIdx, QString *outError)
{
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int row = (hostKind == SWMM_INLET_HOST_NODE)
                        ? swmm_inlet_usage_find_node(m_engine, hostIdx)
                        : swmm_inlet_usage_find_link(m_engine, hostIdx);
    if (row < 0)
        return true; // nothing to remove — already in the target state

    QString hostName;
    if (hostKind == SWMM_INLET_HOST_NODE) {
        if (const char *id = swmm_node_id(m_engine, hostIdx))
            hostName = QString::fromUtf8(id);
    } else if (const char *id = swmm_link_id(m_engine, hostIdx)) {
        hostName = QString::fromUtf8(id);
    }

    const int rc = swmm_inlet_usage_remove(m_engine, row);
    if (rc != SWMM_OK) {
        if (outError)
            *outError = virtualJunctionRuleText(rc);
        return false;
    }

    m_inletConnectorsDirty = true;
    markEdited();
    emit repaintRequested();
    if (!hostName.isEmpty())
        emit attributeChanged(hostName);
    return true;
}

bool SWMMModelLayer::applySetInlet(const QString &name, bool makeInlet, QString *outError)
{
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int idx = swmm_node_index(m_engine, name.toUtf8().constData());
    if (idx < 0 || idx >= m_nodes.size()) {
        if (outError)
            *outError = tr("Node \"%1\" not found.").arg(name);
        return false;
    }

    const int rc = swmm_node_set_inlet(m_engine, idx, makeInlet ? 1 : 0);
    if (rc != SWMM_OK) {
        if (outError)
            *outError = virtualJunctionRuleText(rc);
        return false;
    }

    // Promotion also sets is_virtual engine-side; demotion clears only the
    // inlet role and drops the usage row (see swmm_node_set_inlet).
    m_nodes[idx].isInlet = makeInlet ? 1 : 0;
    if (makeInlet)
        m_nodes[idx].isVirtual = 1;

    m_inletConnectorsDirty = true;
    m_needsRebuild = true; // marker symbol keys off the flag
    markEdited();
    emit repaintRequested();
    emit attributeChanged(name);
    return true;
}

bool SWMMModelLayer::applyInsertInletJunction(const QString &linkName, double t,
                                              const QString &newNodeName,
                                              const QString &newLinkName, const QString &inletId,
                                              const QString &captureNode, int *outNodeIdx,
                                              int *outLinkIdx, QString *outError)
{
    if (outNodeIdx)
        *outNodeIdx = -1;
    if (outLinkIdx)
        *outLinkIdx = -1;
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int li = swmm_link_index(m_engine, linkName.toUtf8().constData());
    if (li < 0 || li >= m_links.size()) {
        if (outError)
            *outError = tr("Conduit \"%1\" not found.").arg(linkName);
        return false;
    }

    // swmm_conduit_split_inlet is atomic: on any failure after the split the
    // engine fuses back, so a non-OK return leaves the caches untouched.
    int newNode = -1, newLink = -1;
    const int rc = swmm_conduit_split_inlet(
        m_engine, li, t, newNodeName.toUtf8().constData(), newLinkName.toUtf8().constData(),
        inletId.toUtf8().constData(), captureNode.toUtf8().constData(), &newNode, &newLink);
    if (rc != SWMM_OK || newNode < 0 || newLink < 0) {
        if (outError)
            *outError = (rc == SWMM_ERR_BADPARAM)
                            ? tr("Split rejected: invalid position or duplicate name.")
                            : virtualJunctionRuleText(rc);
        return false;
    }

    syncSplitCaches(li, newNode, newLink, newNodeName, newLinkName, linkName,
                    /*isVirtual=*/1, /*isInlet=*/1);

    if (outNodeIdx)
        *outNodeIdx = newNode;
    if (outLinkIdx)
        *outLinkIdx = newLink;
    markEdited();
    return true;
}

bool SWMMModelLayer::applyFuseInletJunction(const QString &nodeName, QString *outError)
{
    if (!m_engine) {
        if (outError)
            *outError = tr("No engine loaded.");
        return false;
    }
    const int ni = swmm_node_index(m_engine, nodeName.toUtf8().constData());
    if (ni < 0 || ni >= m_nodes.size()) {
        if (outError)
            *outError = tr("Node \"%1\" not found.").arg(nodeName);
        return false;
    }
    if (!m_nodes[ni].isInlet) {
        if (outError)
            *outError = tr("\"%1\" is not an inlet junction.").arg(nodeName);
        return false;
    }

    // Identify the downstream conduit BEFORE the engine deletes it.
    int dn = -1;
    for (int i = 0; i < m_links.size(); ++i) {
        if (m_links[i].fromNodeIdx == ni) {
            dn = i;
            break;
        }
    }

    int surviving = -1;
    const int rc = swmm_inlet_junction_fuse(m_engine, ni, &surviving);
    if (rc != SWMM_OK) {
        if (outError)
            *outError = (rc == SWMM_ERR_BADPARAM)
                            ? tr("\"%1\" is not an inlet junction.").arg(nodeName)
                            : virtualJunctionRuleText(rc);
        return false;
    }

    syncFuseCaches(ni, dn, surviving);
    markEdited();
    return true;
}

// Out-of-line so QPointer<MapCanvas>'s static_cast to/from QObject* is
// instantiated where MapCanvas is complete (the header forward-declares it —
// same reason as include/ui/panels/legenddock.h).
void SWMMModelLayer::setEditCanvas(MapCanvas *canvas)
{
    m_editCanvas = canvas;
}
MapCanvas *SWMMModelLayer::editCanvas() const
{
    return m_editCanvas;
}

void SWMMModelLayer::setUnitSystem(UnitSystem *units)
{
    m_units = units;
}

bool SWMMModelLayer::pushInletUsageEdit(const SWMM_InletUsage &usage)
{
    return applyInletUsageBatch(this, {usage}, false,
                                m_editCanvas ? m_editCanvas->undoStack() : nullptr);
}

bool SWMMModelLayer::nodeCoupling2D(const QString &node, nodecoupling2d::State *out) const
{
    return nodecoupling2d::read(m_engine, node, out);
}

bool SWMMModelLayer::applyNodeCoupling2D(const nodecoupling2d::State &state, QString *error)
{
    return nodestructure::applyCoupling(this, {state}, nullptr, tr("Edit 2D Coupling"), error);
}

bool SWMMModelLayer::pushNodeCoupling2DEdits(const QVector<nodecoupling2d::State> &states,
                                             const QString &text, QString *error)
{
    return nodestructure::applyCoupling(
        this, states, m_editCanvas ? m_editCanvas->undoStack() : nullptr, text, error);
}

bool SWMMModelLayer::pushStorageLidEdits(const QStringList &nodes,
                                         const QMap<QString, QVariant> &fields, QString *error)
{
    return nodestructure::applyFields(this, nodes, fields,
                                      m_editCanvas ? m_editCanvas->undoStack() : nullptr, error);
}

bool SWMMModelLayer::pushInletUsageRemoval(int hostKind, int hostIdx)
{
    SWMM_InletUsage usage{};
    usage.host_kind = hostKind;
    usage.host_idx = hostIdx;
    return applyInletUsageBatch(this, {usage}, true,
                                m_editCanvas ? m_editCanvas->undoStack() : nullptr);
}

const QVector<SWMMModelLayer::InletConnector> &SWMMModelLayer::inletConnectors() const
{
    if (m_inletConnectorsDirty)
        rebuildInletConnectors();
    return m_inletConnectors;
}

void SWMMModelLayer::rebuildInletConnectors() const
{
    m_inletConnectors.clear();
    m_inletConnectorsDirty = false;
    if (!m_engine)
        return;

    const int n = swmm_inlet_usage_count(m_engine);
    if (n <= 0)
        return; // none, or an engine without the API
    m_inletConnectors.reserve(n);

    for (int i = 0; i < n; ++i) {
        SWMM_InletUsage u{};
        if (swmm_inlet_usage_get(m_engine, i, &u) != SWMM_OK)
            continue;
        if (u.capture_node_idx < 0 || u.capture_node_idx >= m_nodes.size())
            continue;

        if (u.capture_node_idx >= m_nodeScenePts.size())
            continue;

        // Host end: the conduit's polyline midpoint for a link usage (legacy
        // TMap.DrawInletSymbol), the node position for an inlet junction.
        // Both taken from the SCENE caches — the same arrays the paint loops
        // read — so the overlay needs no transform of its own and follows a
        // CRS change automatically.
        QPointF host;
        if (u.host_kind == SWMM_INLET_HOST_NODE) {
            if (u.host_idx < 0 || u.host_idx >= m_nodeScenePts.size())
                continue;
            host = m_nodeScenePts[u.host_idx];
        } else {
            if (u.host_idx < 0 || size_t(u.host_idx) >= m_linkVertexCount.size())
                continue;
            const uint32_t vc = m_linkVertexCount[u.host_idx];
            const uint32_t off = m_linkVertexOffset[u.host_idx];
            if (vc < 2 || size_t((off + vc) * 2) > m_linkSceneFlat.size())
                continue;
            auto at = [&](uint32_t v) {
                return QPointF(m_linkSceneFlat[size_t(off + v) * 2 + 0],
                               m_linkSceneFlat[size_t(off + v) * 2 + 1]);
            };
            double total = 0.0;
            for (uint32_t s = 0; s + 1 < vc; ++s) {
                const QPointF a = at(s), b = at(s + 1);
                total += std::hypot(b.x() - a.x(), b.y() - a.y());
            }
            host = at(vc - 1);
            if (total <= 0.0) {
                host = at(0);
            } else {
                double walked = 0.0;
                for (uint32_t s = 0; s + 1 < vc; ++s) {
                    const QPointF a = at(s), b = at(s + 1);
                    const double len = std::hypot(b.x() - a.x(), b.y() - a.y());
                    if (walked + len >= total * 0.5) {
                        const double f = (len > 0.0) ? (total * 0.5 - walked) / len : 0.0;
                        host = a + (b - a) * f;
                        break;
                    }
                    walked += len;
                }
            }
        }

        m_inletConnectors.append({host, m_nodeScenePts[u.capture_node_idx]});
    }
}

bool SWMMModelLayer::applyNodeAdd(const QString &name, int nodeType, double x, double y,
                                  int *outIdx)
{
    if (outIdx)
        *outIdx = -1;
    if (name.isEmpty())
        return false;
    if (!m_engine)
        return false;

    const QByteArray idUtf8 = name.toUtf8();
    int rc = swmm_node_add(m_engine, idUtf8.constData(), nodeType);
    if (rc != 0)
        return false;

    const int idx = swmm_node_index(m_engine, idUtf8.constData());
    if (idx < 0)
        return false;

    if (swmm_spatial_set_node_coord(m_engine, idx, x, y) != 0) {
        // Roll back the engine-side add so callers don't observe a
        // half-added node. The cache is still clean at this point.
        swmm_node_pop_last(m_engine, idUtf8.constData());
        return false;
    }

    NodeGeom g;
    g.name = name;
    g.nodeType = nodeType;
    g.objectType = 0;
    g.x = x;
    g.y = y;
    m_nodes.append(g);
    const int newSoaIdx = m_nodes.size() - 1;
    forgetStaleObjectState(name, kKindNode); // `J<n>` reuses a deleted node's name

    if (outIdx)
        *outIdx = idx;

    // Undoing a bulk delete replays this once per restored object, so the
    // add path needs the same escape as the delete path — otherwise undo
    // costs more than the delete it reverses.
    if (bulkEditActive()) {
        m_bulkDirty = true;
        return true;
    }

    // m_nodes changed → category index buckets + name→(cat,row) map go
    // stale. Rebuild before emitting repaintRequested so the Object
    // Browser model sees a coherent snapshot on the next data() cycle.
    rebuildCategoryIndex();

    // Populate the scene-coord entry for the new node so SWMMLayerItem::paint()
    // finds it at nps[newSoaIdx] on the very next frame. Without this call,
    // m_nodeScenePts is shorter than m_nodes and the paint loop skips the
    // new node (line: `if (i >= nps.size()) continue`).
    refreshSceneCoordsForNode(newSoaIdx);

    // Grow the selection / hidden flag arrays to match the new m_nodes size
    // so the bounds-checked reads in paint() apply the right state to the new
    // node from the outset.
    if (m_nodeSelectedFlag.size() < size_t(m_nodes.size()))
        m_nodeSelectedFlag.resize(m_nodes.size(), 0);
    if (m_nodeHiddenFlag.size() < size_t(m_nodes.size()))
        m_nodeHiddenFlag.resize(m_nodes.size(), 0);

    m_kdDirty = true;
    m_needsRebuild = true;
    recomputeExtentFromCaches(); // keep cached model extent in sync (mesh/zoom gates read it)
    // Realign the batched item's cached bounds + the scene's BSP index to the
    // new geometry NOW (see the m_batchedItem contract in the header). Without
    // this, a node added beyond the prior extent is culled from paint() by the
    // stale exposedRect until a view change reindexes the scene.
    if (m_batchedItem)
        m_batchedItem->refreshBoundingRect();
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

bool SWMMModelLayer::rollbackTailNodeAdd(const QString &name)
{
    if (m_nodes.isEmpty() || m_nodes.last().name != name)
        return false;
    if (!m_engine)
        return false;

    const QByteArray idUtf8 = name.toUtf8();
    if (swmm_node_pop_last(m_engine, idUtf8.constData()) != 0)
        return false;

    m_nodes.removeLast();
    // Same bulk contract as applyNodeDelete / rollbackTailGageAdd: endBulkEdit rebuilds the
    // cache once, so undoing a batch of adds (an import) does not rebuild the category index
    // once per removed node.
    if (bulkEditActive()) {
        m_bulkDirty = true;
        return true;
    }
    rebuildCategoryIndex();

    // Trim the scene-coord and flag arrays to match the reduced m_nodes size.
    const int n = m_nodes.size();
    if (m_nodeScenePts.size() > n)
        m_nodeScenePts.resize(n);
    if (int(m_nodeSelectedFlag.size()) > n)
        m_nodeSelectedFlag.resize(n);
    if (int(m_nodeHiddenFlag.size()) > n)
        m_nodeHiddenFlag.resize(n);

    m_kdDirty = true;
    m_needsRebuild = true;
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

// ---------------------------------------------------------------------------
// Link add / rollback
// ---------------------------------------------------------------------------

bool SWMMModelLayer::applyLinkAdd(const QString &name, int linkType, const QString &fromNodeName,
                                  const QString &toNodeName,
                                  const QVector<QPointF> &interiorVertices, int *outIdx)
{
    if (outIdx)
        *outIdx = -1;
    if (name.isEmpty() || !m_engine)
        return false;

    const QByteArray idUtf8 = name.toUtf8();
    const QByteArray fromUtf8 = fromNodeName.toUtf8();
    const QByteArray toUtf8 = toNodeName.toUtf8();

    if (swmm_link_add(m_engine, idUtf8.constData(), linkType) != 0)
        return false;

    const int idx = swmm_link_index(m_engine, idUtf8.constData());
    if (idx < 0) {
        swmm_link_pop_last(m_engine, idUtf8.constData());
        return false;
    }

    const int n1 = swmm_node_index(m_engine, fromUtf8.constData());
    const int n2 = swmm_node_index(m_engine, toUtf8.constData());
    if (n1 < 0 || n2 < 0) {
        swmm_link_pop_last(m_engine, idUtf8.constData());
        return false;
    }
    swmm_link_set_nodes(m_engine, idx, n1, n2);

    // Collapse coincident bend points (e.g. duplicate clicks while drawing)
    // before persisting / caching so no zero-length segment is stored.
    const QVector<QPointF> interior = EditGeometry::cleanPolyline(interiorVertices);

    // Store interior vertices in engine.
    if (!interior.isEmpty()) {
        QVector<double> vx(interior.size()), vy(interior.size());
        for (int i = 0; i < interior.size(); ++i) {
            vx[i] = interior[i].x();
            vy[i] = interior[i].y();
        }
        swmm_spatial_set_link_vertices(m_engine, idx, vx.constData(), vy.constData(),
                                       interior.size());
    }

    // Build cache entry — interior vertices only; node endpoints are looked
    // up dynamically from m_nodes[] via fromNodeIdx / toNodeIdx.
    LinkGeom g;
    g.name = name;
    g.linkType = linkType;
    g.fromNodeIdx = n1;
    g.toNodeIdx = n2;
    g.vertices = interior; // interior only, no node endpoints
    m_links.append(g);
    forgetStaleObjectState(name, kKindLink); // `C<n>` reuses a deleted link's name
    if (outIdx)
        *outIdx = idx;

    // See applyNodeAdd: appendLinkSceneEntry() rebuilds the whole link
    // spatial grid, so a bulk undo that restores N cascade links would pay
    // N full grid rebuilds without this.
    if (bulkEditActive()) {
        m_bulkDirty = true;
        return true;
    }

    // Incrementally extend the parallel scene-coord arrays for the new
    // tail link only — surviving links keep their already-transformed
    // coordinates untouched.
    appendLinkSceneEntry();
    m_needsRebuild = true;
    recomputeExtentFromCaches(); // keep cached model extent in sync (mesh/zoom gates read it)
    if (m_batchedItem)
        m_batchedItem->refreshBoundingRect(); // realign bounds/BSP now
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

bool SWMMModelLayer::rollbackTailLinkAdd(const QString &name)
{
    if (m_links.isEmpty() || m_links.last().name != name)
        return false;
    if (!m_engine)
        return false;

    const QByteArray idUtf8 = name.toUtf8();
    if (swmm_link_pop_last(m_engine, idUtf8.constData()) != 0)
        return false;

    const int removedIdx = m_links.size() - 1;
    m_links.removeLast();
    // See rollbackTailNodeAdd: inside a BulkEdit the compaction (a full link-grid rebuild) and
    // the category index wait for endBulkEdit.
    if (bulkEditActive()) {
        m_bulkDirty = true;
        return true;
    }
    compactLinkSceneEntry(removedIdx);
    rebuildCategoryIndex(); // O(N) hash, no OGR transforms.
    m_needsRebuild = true;
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

// ---------------------------------------------------------------------------
// Gage add / rollback
// ---------------------------------------------------------------------------

bool SWMMModelLayer::applyGageMove(int idx, double newX, double newY)
{
    if (idx < 0 || idx >= m_gages.size())
        return false;

    if (m_engine) {
        if (swmm_spatial_set_gage_coord(m_engine, idx, newX, newY) != 0)
            return false;
    }

    m_gages[idx].x = newX;
    m_gages[idx].y = newY;

    // Refresh this gage's cached scene point the same way
    // appendGageSceneEntry does for a fresh tail entry (CRS transform +
    // the scene-space Y flip), so the canvas tracks the edit without a
    // full rebuildSceneCoords().
    if (idx < m_gageScenePts.size()) {
        double sx = newX, sy = newY;
        if (m_transform)
            m_transform->Transform(1, &sx, &sy);
        m_gageScenePts[idx] = QPointF(sx, -sy);
    }

    m_kdDirty = true;
    m_needsRebuild = true;
    ++m_geomRevision;
    recomputeExtentFromCaches(); // keep cached model extent in sync
    emit repaintRequested();
    // [SYMBOLS] is authored data, so the model no longer matches the .inp
    // even though only a repaint is needed.
    emit modelEdited();
    return true;
}

bool SWMMModelLayer::applyGageAdd(const QString &name, double x, double y, int *outIdx)
{
    if (outIdx)
        *outIdx = -1;
    if (name.isEmpty() || !m_engine)
        return false;

    const QByteArray idUtf8 = name.toUtf8();
    if (swmm_gage_add(m_engine, idUtf8.constData()) != 0)
        return false;

    const int idx = swmm_gage_index(m_engine, idUtf8.constData());
    if (idx < 0) {
        swmm_gage_delete(m_engine, m_gages.size(), nullptr);
        return false;
    }

    if (swmm_spatial_set_gage_coord(m_engine, idx, x, y) != 0) {
        swmm_gage_delete(m_engine, idx, nullptr);
        return false;
    }

    NodeGeom g;
    g.name = name;
    g.objectType = 4; // RainGage object type constant in SWMMModelLayer
    g.nodeType = 0;
    g.x = x;
    g.y = y;
    m_gages.append(g);
    if (outIdx)
        *outIdx = idx;

    if (bulkEditActive()) {
        m_bulkDirty = true;
        return true;
    }

    appendGageSceneEntry();
    m_needsRebuild = true;
    recomputeExtentFromCaches(); // keep cached model extent in sync (mesh/zoom gates read it)
    if (m_batchedItem)
        m_batchedItem->refreshBoundingRect(); // realign bounds/BSP now
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

bool SWMMModelLayer::rollbackTailGageAdd(const QString &name)
{
    if (m_gages.isEmpty() || m_gages.last().name != name)
        return false;
    if (!m_engine)
        return false;

    const int idx = m_gages.size() - 1;
    if (swmm_gage_delete(m_engine, idx, nullptr) != 0)
        return false;

    m_gages.removeLast();
    // Same bulk contract as applyGageDelete: endBulkEdit rebuilds the cache.
    if (bulkEditActive()) {
        m_bulkDirty = true;
        return true;
    }

    compactGageSceneEntry(idx);
    rebuildCategoryIndex();
    m_needsRebuild = true;
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

// ---------------------------------------------------------------------------
// Subcatchment add / rollback
// ---------------------------------------------------------------------------

bool SWMMModelLayer::applySubcatchAdd(const QString &name, const QVector<QPointF> &polygon,
                                      int *outIdx)
{
    if (outIdx)
        *outIdx = -1;
    if (name.isEmpty() || !m_engine)
        return false;

    const QByteArray idUtf8 = name.toUtf8();
    if (swmm_subcatch_add(m_engine, idUtf8.constData()) != 0)
        return false;

    const int idx = swmm_subcatch_index(m_engine, idUtf8.constData());
    if (idx < 0) {
        swmm_subcatch_delete(m_engine, m_catchments.size(), nullptr);
        return false;
    }

    // Collapse coincident vertices and drop a redundant closing point (e.g.
    // a final click back on the start vertex) before persisting / caching.
    const QVector<QPointF> ring = cleanSubcatchmentVertices(polygon);

    if (!ring.isEmpty()) {
        QVector<double> vx(ring.size()), vy(ring.size());
        for (int i = 0; i < ring.size(); ++i) {
            vx[i] = ring[i].x();
            vy[i] = ring[i].y();
        }
        swmm_spatial_set_subcatch_polygon(m_engine, idx, vx.constData(), vy.constData(),
                                          ring.size());
        double cx = 0, cy = 0;
        for (const QPointF &p : ring) {
            cx += p.x();
            cy += p.y();
        }
        cx /= ring.size();
        cy /= ring.size();
        swmm_spatial_set_subcatch_coord(m_engine, idx, cx, cy);
    }

    CatchGeom g;
    g.name = name;
    g.vertices = ring;
    m_catchments.append(g);
    if (outIdx)
        *outIdx = idx;

    if (bulkEditActive()) {
        m_bulkDirty = true;
        return true;
    }

    appendCatchSceneEntry();
    m_needsRebuild = true;
    recomputeExtentFromCaches(); // keep cached model extent in sync (mesh/zoom gates read it)
    if (m_batchedItem)
        m_batchedItem->refreshBoundingRect(); // realign bounds/BSP now
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

bool SWMMModelLayer::rollbackTailSubcatchAdd(const QString &name)
{
    if (m_catchments.isEmpty() || m_catchments.last().name != name)
        return false;
    if (!m_engine)
        return false;

    const int idx = m_catchments.size() - 1;
    if (swmm_subcatch_delete(m_engine, idx, nullptr) != 0)
        return false;

    m_catchments.removeLast();
    if (bulkEditActive()) { // endBulkEdit rebuilds the caches once
        m_bulkDirty = true;
        return true;
    }
    compactCatchSceneEntry(idx);
    rebuildCategoryIndex();
    m_needsRebuild = true;
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

// ---------------------------------------------------------------------------
// Rename
// ---------------------------------------------------------------------------

bool SWMMModelLayer::applyRename(const QString &oldName, const QString &newName, quint8 kindHint)
{
    if (oldName.isEmpty() || newName.isEmpty() || oldName == newName)
        return false;
    if (!m_engine)
        return false;
    // Feedback C10 — a name with whitespace / ';' / brackets cannot survive
    // an .inp round trip; the UI sites report why, this is the backstop.
    if (!openswmmvis::isValidSwmmIdentifier(newName))
        return false;

    const QByteArray oldUtf8 = oldName.toUtf8();
    const QByteArray newUtf8 = newName.toUtf8();
    const char *oldId = oldUtf8.constData();
    const char *newId = newUtf8.constData();

    // Resolve which kind to rename. A hint naming exactly one kind (the
    // normal case — every UI call site knows the kind it's renaming)
    // looks up ONLY that kind, so a same-named object of a different
    // kind can never be renamed by mistake. kKindAll (no hint) falls
    // back to the pre-existing best-effort scan: node, then link, then
    // gage, then catchment — first match wins.
    const bool hinted = kindHint == kKindNode || kindHint == kKindLink || kindHint == kKindGage ||
                        kindHint == kKindCatch;

    const int nodeIdx = (!hinted || kindHint == kKindNode) ? swmm_node_index(m_engine, oldId) : -1;
    const int linkIdx =
        (hinted ? kindHint == kKindLink : nodeIdx < 0) ? swmm_link_index(m_engine, oldId) : -1;
    const int gageIdx = (hinted ? kindHint == kKindGage : (nodeIdx < 0 && linkIdx < 0))
                            ? swmm_gage_index(m_engine, oldId)
                            : -1;
    const int catchIdx =
        (hinted ? kindHint == kKindCatch : (nodeIdx < 0 && linkIdx < 0 && gageIdx < 0))
            ? swmm_subcatch_index(m_engine, oldId)
            : -1;

    int rc = SWMM_ERR_BADPARAM;
    quint8 renamedKind = 0;
    if (nodeIdx >= 0) {
        rc = swmm_node_rename(m_engine, nodeIdx, newId);
        renamedKind = kKindNode;
    } else if (linkIdx >= 0) {
        rc = swmm_link_rename(m_engine, linkIdx, newId);
        renamedKind = kKindLink;
    } else if (gageIdx >= 0) {
        rc = swmm_gage_rename(m_engine, gageIdx, newId);
        renamedKind = kKindGage;
    } else if (catchIdx >= 0) {
        rc = swmm_subcatch_rename(m_engine, catchIdx, newId);
        renamedKind = kKindCatch;
    }

    if (rc != SWMM_OK)
        return false;

    // Update GUI geometry caches.
    if (renamedKind == kKindNode) {
        if (nodeIdx < m_nodes.size())
            m_nodes[nodeIdx].name = newName;
    } else if (renamedKind == kKindLink) {
        if (linkIdx < m_links.size())
            m_links[linkIdx].name = newName;
    } else if (renamedKind == kKindGage) {
        if (gageIdx < m_gages.size())
            m_gages[gageIdx].name = newName;
    } else if (renamedKind == kKindCatch) {
        if (catchIdx < m_catchments.size())
            m_catchments[catchIdx].name = newName;
    }

    // Update selection stores — but ONLY for the kind bit that was
    // actually renamed (renamedKind, exactly one bit). A same-named
    // selection entry for a DIFFERENT kind was not touched by the engine
    // call above and must keep pointing at oldName. An entry selecting
    // more than one kind under this name (e.g. a legacy kKindAll
    // selection) splits: the renamed bit moves to newName, the rest
    // stays under oldName.
    for (int i = 0, n = m_selectedElements.size(); i < n; ++i) {
        SelectedElement &e = m_selectedElements[i];
        if (e.name != oldName || !(e.kinds & renamedKind))
            continue;
        const quint8 remaining = e.kinds & ~renamedKind;
        if (remaining == 0) {
            e.name = newName;
        } else {
            e.kinds = remaining;
            m_selectedElements.append(SelectedElement{newName, renamedKind});
        }
    }
    // Rebuild the name-list / kind-mask mirrors from the canonical typed
    // vector rather than hand-patching them in lockstep — cheap (selection
    // sets are small) and rules out the mirrors drifting from the vector.
    m_selectedNames.clear();
    m_selectedKindMask.clear();
    for (const SelectedElement &e : m_selectedElements) {
        quint8 &mask = m_selectedKindMask[e.name];
        if (mask == 0)
            m_selectedNames.append(e.name);
        mask |= e.kinds;
    }

    // Geometry is unchanged — only name-keyed indices need patching.
    // O(1) hash swap rather than full buildGeometryCache (which would
    // re-OGR-transform every node/link/catchment vertex in the model).
    renameInIndices(oldName, newName, renamedKind);
    m_needsRebuild = true;
    emit repaintRequested();
    emit geometryChanged();
    emit objectRenamed(oldName, newName, renamedKind);
    return true;
}

// ---------------------------------------------------------------------------
// Bulk edit (see the BulkEdit guard in the header)
// ---------------------------------------------------------------------------

void SWMMModelLayer::beginBulkEdit()
{
    if (m_bulkDepth++ > 0)
        return; // nested; outermost owns the state
    m_bulkDirty = false;
    m_bulkAttrsEdited = m_bulkHydroEdited = false;
    // Two mechanisms on purpose. The early-returns in applyXxxAdd/Delete
    // skip the WORK; blockSignals guarantees no signal escapes even from a
    // mutator that was never edited — applySetVirtual in particular, which
    // DeleteObjectCommand::restoreNode() calls on the undo path.
    blockSignals(true);
}

void SWMMModelLayer::endBulkEdit()
{
    if (m_bulkDepth == 0)
        return; // unbalanced close; nothing open
    if (--m_bulkDepth > 0)
        return; // inner scope; outer still owns it

    blockSignals(false);
    const auto changedTypes = std::exchange(m_bulkTypeChanges, {});
    if (!m_bulkDirty && changedTypes.isEmpty())
        return;
    if (!changedTypes.isEmpty())
        m_bulkAttrsEdited = true;
    if (!m_bulkDirty) {
        // Type conversions preserve SoA indices. Retain the user's ordering of
        // surviving rows, and append arrivals in their normal category order.
        const auto previousOrders = std::exchange(m_objectOrderOverrides, {});
        rebuildCategoryIndex();
        for (auto it = previousOrders.cbegin(); it != previousOrders.cend(); ++it) {
            const auto category = it.key();
            const auto members = defaultObjectOrder(category);
            QSet<int> pending(members.cbegin(), members.cend());
            QVector<int> order;
            order.reserve(members.size());
            for (int id : it.value())
                if (pending.remove(id))
                    order.append(id);
            for (int id : members)
                if (pending.contains(id))
                    order.append(id);
            m_objectOrderOverrides.insert(category, order);
            for (int row = 0; row < order.size(); ++row) {
                auto loc = m_objectLocation.find(objectNameAt(category, row));
                if (loc != m_objectLocation.end() && loc->first == category)
                    loc->second = row;
            }
        }
        m_needsRebuild = true;
        emit typesChanged(changedTypes);
        emit geometryChanged();
        emit repaintRequested();
        emit modelEdited();
        return;
    }
    m_bulkDirty = false;

    // Perf-plan Phase 0: the one-shot batch close is where a bulk delete
    // pays its O(model) costs — split them so profiles can rank the fixes.
    QElapsedTimer bulkCloseTimer;
    bulkCloseTimer.start();

    // MUST precede buildGeometryCache(): rebuildSceneCoords() resolves every
    // link polyline through fromNodeIdx/toNodeIdx, and the incremental
    // renumber that normally maintains them was skipped for the whole batch.
    syncLinkEndpointIndicesFromEngine();
    const qint64 syncMs = bulkCloseTimer.elapsed();

    buildGeometryCache();
    const qint64 geomMs = bulkCloseTimer.elapsed() - syncMs;

    m_needsRebuild = true;
    if (m_batchedItem)
        m_batchedItem->refreshBoundingRect();
    if (!changedTypes.isEmpty())
        emit typesChanged(changedTypes);
    emit repaintRequested();
    emit geometryChanged();
    // Attribute / hydrograph edits made inside the scope announce here, once.
    if (std::exchange(m_bulkHydroEdited, false))
        emit hydrographChanged(QString());
    if (std::exchange(m_bulkAttrsEdited, false))
        emit modelEdited();
    qCInfo(lcBulkDelLayer) << "endBulkEdit: endpoint_sync" << syncMs << "ms, geometry_cache"
                           << geomMs << "ms, total" << bulkCloseTimer.elapsed() << "ms";
}

void SWMMModelLayer::syncLinkEndpointIndicesFromEngine()
{
    if (!m_engine)
        return;
    for (int i = 0; i < m_links.size(); ++i) {
        int n1 = -1, n2 = -1;
        swmm_link_get_from_node(m_engine, i, &n1);
        swmm_link_get_to_node(m_engine, i, &n2);
        m_links[i].fromNodeIdx = n1;
        m_links[i].toNodeIdx = n2;
    }
}

// ---------------------------------------------------------------------------
// Delete operations (engine cascade + cache rebuild)
// ---------------------------------------------------------------------------

bool SWMMModelLayer::applyNodeDelete(const QString &name, QStringList *cascadeLinkNames,
                                     SWMM_DeleteRecord *record)
{
    if (!m_engine)
        return false;
    const QByteArray utf8 = name.toUtf8();
    const int nodeIdx = swmm_node_index(m_engine, utf8.constData());
    if (nodeIdx < 0)
        return false;

    // Ask the engine which links this deletion cascades instead of scanning
    // every link with two getters each. The old scan cost 2*L engine calls
    // per deleted node — 562k on an all-pipes model, for a node that
    // typically touches two or three links.
    //
    // The engine erases cascade links in DESCENDING index order and records
    // each index BEFORE erasing it, so every obj_idx here is a PRE-delete
    // index. Because the SoA removal below is immediate (the bulk guard
    // defers only derived work), those indices address m_links directly with
    // no translation.
    SWMM_ImpactReport report{};
    if (swmm_node_delete_recorded(m_engine, nodeIdx, &report, record) != 0) {
        swmm_impact_report_free(&report);
        return false;
    }

    QVector<int> cascadeLinkSoaIndices;
    cascadeLinkSoaIndices.reserve(report.n_entries);
    for (int i = 0; i < report.n_entries; ++i) {
        const SWMM_ImpactEntry &e = report.entries[i];
        if (e.obj_type != SWMM_REF_LINK || !e.cascaded)
            continue;
        if (e.obj_idx < 0 || e.obj_idx >= m_links.size())
            continue;
        if (cascadeLinkNames)
            *cascadeLinkNames << m_links[e.obj_idx].name;
        cascadeLinkSoaIndices << e.obj_idx;
    }
    swmm_impact_report_free(&report);

    // Remove cascade links from cache (reverse order preserves validity)
    // and compact the parallel scene-coord arrays along with them. In a
    // bulk edit the SoA removal still happens now — only the parallel-array
    // compaction is deferred, because compactLinkSceneEntry() rebuilds the
    // whole link spatial grid per link.
    const bool bulk = bulkEditActive();
    std::sort(cascadeLinkSoaIndices.rbegin(), cascadeLinkSoaIndices.rend());
    for (int li : cascadeLinkSoaIndices) {
        m_links.removeAt(li);
        if (!bulk)
            compactLinkSceneEntry(li);
    }

    // Remove the node itself.
    m_nodes.removeAt(nodeIdx);
    if (bulk) {
        m_bulkDirty = true;
        return true;
    }

    compactNodeSceneEntry(nodeIdx);
    rebuildCategoryIndex(); // O(N) hash, no OGR transforms.
    recomputeExtentFromCaches();
    m_needsRebuild = true;
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

bool SWMMModelLayer::applyLinkDelete(const QString &name, SWMM_DeleteRecord *record)
{
    if (!m_engine)
        return false;
    const QByteArray utf8 = name.toUtf8();
    const int linkIdx = swmm_link_index(m_engine, utf8.constData());
    if (linkIdx < 0)
        return false;

    if (swmm_link_delete_recorded(m_engine, linkIdx, nullptr, record) != 0)
        return false;

    m_links.removeAt(linkIdx);
    if (bulkEditActive()) {
        m_bulkDirty = true;
        return true;
    }

    compactLinkSceneEntry(linkIdx);
    rebuildCategoryIndex();
    m_needsRebuild = true;
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

bool SWMMModelLayer::applyGageDelete(const QString &name, SWMM_DeleteRecord *record)
{
    if (!m_engine)
        return false;
    const QByteArray utf8 = name.toUtf8();
    const int idx = swmm_gage_index(m_engine, utf8.constData());
    if (idx < 0)
        return false;

    if (swmm_gage_delete_recorded(m_engine, idx, nullptr, record) != 0)
        return false;

    m_gages.removeAt(idx);
    if (bulkEditActive()) {
        m_bulkDirty = true;
        return true;
    }

    compactGageSceneEntry(idx);
    rebuildCategoryIndex();
    m_needsRebuild = true;
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

SWMMModelLayer::CatchGeom SWMMModelLayer::catchGeomFromEngine(SWMM_Engine engine, int i)
{
    CatchGeom g;
    g.name = QString::fromUtf8(swmm_subcatch_id(engine, i));

    int polyCount = 0;
    swmm_spatial_get_subcatch_polygon_count(engine, i, &polyCount);
    if (polyCount > 0) {
        QVector<double> px(polyCount), py(polyCount);
        swmm_spatial_get_subcatch_polygon(engine, i, px.data(), py.data(), polyCount);
        QVector<QPointF> ring(polyCount);
        for (int v = 0; v < polyCount; ++v)
            ring[v] = QPointF(px[v], py[v]);
        // Collapse coincident vertices and drop a redundant closing point.
        g.vertices = cleanSubcatchmentVertices(ring);
    }
    return g;
}

QVector<QPointF> SWMMModelLayer::storageFootprint(int soaIdx) const
{
    if (soaIdx < 0 || soaIdx >= m_nodes.size())
        return {};
    return m_nodes[soaIdx].footprint;
}

SWMMModelLayer::NodeGeom SWMMModelLayer::nodeGeomFromEngine(SWMM_Engine engine, int i)
{
    NodeGeom g;
    g.name = QString::fromUtf8(swmm_node_id(engine, i));
    swmm_node_get_type(engine, i, &g.nodeType);
    g.objectType = 0;
    swmm_node_is_virtual(engine, i, &g.isVirtual);
    // Inlet junctions are virtual junctions with a usage row; the flag
    // is a separate engine query (older engines leave it 0).
    swmm_node_is_inlet(engine, i, &g.isInlet);
    double x = 0, y = 0;
    swmm_spatial_get_node_coord(engine, i, &x, &y);
    g.x = x;
    g.y = y;
    // A storage unit's footprint; EPA SWMM 5.2.4 draws none below three vertices.
    int footprintCount = 0;
    if (g.nodeType == SWMM_NODE_STORAGE &&
        swmm_spatial_get_storage_polygon_count(engine, i, &footprintCount) == SWMM_OK &&
        footprintCount >= 3) {
        QVector<double> fx(footprintCount), fy(footprintCount);
        if (swmm_spatial_get_storage_polygon(engine, i, fx.data(), fy.data(), footprintCount) ==
            SWMM_OK) {
            g.footprint.resize(footprintCount);
            for (int v = 0; v < footprintCount; ++v)
                g.footprint[v] = QPointF(fx[v], fy[v]);
        }
    }
    return g;
}

SWMMModelLayer::LinkGeom SWMMModelLayer::linkGeomFromEngine(SWMM_Engine engine, int i) const
{
    LinkGeom g;
    g.name = QString::fromUtf8(swmm_link_id(engine, i));
    swmm_link_get_type(engine, i, &g.linkType);

    int fromIdx = -1, toIdx = -1;
    swmm_link_get_from_node(engine, i, &fromIdx);
    swmm_link_get_to_node(engine, i, &toIdx);
    g.fromNodeIdx = fromIdx;
    g.toNodeIdx = toIdx;

    // GET returns the full polyline: [from-node, interior..., to-node].
    // SET accepts only interior points.  Strip the two endpoint slots so
    // m_links[].vertices holds interior bend points only; cachedLinkPolyline
    // re-prepends / re-appends the node positions dynamically.
    int vertCount = 0;
    swmm_spatial_get_link_vertex_count(engine, i, &vertCount);
    if (vertCount > 0) {
        QVector<double> vx(vertCount), vy(vertCount);
        swmm_spatial_get_link_vertices(engine, i, vx.data(), vy.data(), vertCount);

        // Clean the FULL polyline [from-node, interior..., to-node] so a
        // bend point coincident with a node endpoint (or a neighbor) is
        // collapsed too, then strip the endpoints back off. m_links[]
        // stays interior-only; cachedLinkPolyline re-adds node positions.
        QVector<QPointF> full(vertCount);
        for (int v = 0; v < vertCount; ++v)
            full[v] = QPointF(vx[v], vy[v]); // [0]=from-node, [last]=to-node
        full = EditGeometry::cleanPolyline(full);
        if (full.size() > 2) {
            QVector<QPointF> interior = full.mid(1, full.size() - 2);
            // GIS-imported models often digitize a link opposite to its
            // from/to-node assignment, leaving [VERTICES] running to→from;
            // the assembled [from, interior, to] polyline then doubles back
            // and renders as self-crossing loops. Orient the interior to the
            // link's from→to direction (no-op for correctly-ordered data).
            const bool fromOk = (fromIdx >= 0 && fromIdx < m_nodes.size());
            const bool toOk = (toIdx >= 0 && toIdx < m_nodes.size());
            if (fromOk && toOk)
                interior = EditGeometry::orientInteriorToEndpoints(
                    interior, QPointF(m_nodes[fromIdx].x, m_nodes[fromIdx].y),
                    QPointF(m_nodes[toIdx].x, m_nodes[toIdx].y));
            g.vertices = interior;
        }
    }
    return g;
}

bool SWMMModelLayer::applyDeleteRestore(SWMM_DeleteRecord record)
{
    if (!m_engine || !record)
        return false;
    if (swmm_delete_record_restore(m_engine, record) != 0)
        return false;

    // The engine put every object back at its index and kept the survivors in
    // order, so walk engine and cache together: keep each survivor's entry and
    // read only the restored objects. The bulk close rebuilds what derives from them.
    BulkEdit guard(this);
    const auto merge = [this](auto &cache, int count, auto idFn, auto readFn) {
        if (cache.size() == count)
            return;
        std::remove_reference_t<decltype(cache)> merged;
        merged.reserve(count);
        int r = 0;
        for (int i = 0; i < count; ++i) {
            const QString id = QString::fromUtf8(idFn(m_engine, i));
            if (r < cache.size() && cache[r].name == id)
                merged.append(std::move(cache[r++]));
            else
                merged.append(readFn(i));
        }
        cache = std::move(merged);
    };
    merge(m_gages, swmm_gage_count(m_engine), swmm_gage_id, [this](int i) {
        NodeGeom g;
        g.name = QString::fromUtf8(swmm_gage_id(m_engine, i));
        g.objectType = 4; // RainGage, as applyGageAdd
        g.nodeType = 0;
        g.x = g.y = 0.0;
        swmm_spatial_get_gage_coord(m_engine, i, &g.x, &g.y);
        return g;
    });
    // Nodes before links: a restored link's cache entry reads its end nodes from m_nodes.
    merge(m_nodes, swmm_node_count(m_engine), swmm_node_id,
          [this](int i) { return nodeGeomFromEngine(m_engine, i); });
    merge(m_links, swmm_link_count(m_engine), swmm_link_id,
          [this](int i) { return linkGeomFromEngine(m_engine, i); });
    merge(m_catchments, swmm_subcatch_count(m_engine), swmm_subcatch_id,
          [this](int i) { return catchGeomFromEngine(m_engine, i); });
    m_bulkDirty = true;
    return true;
}

bool SWMMModelLayer::applyDeleteMany(const QStringList &nodeNames, const QStringList &linkNames,
                                     const QStringList &subcatchNames, const QStringList &gageNames,
                                     QStringList *cascadeLinkNames, SWMM_DeleteRecord *gageRecord,
                                     SWMM_DeleteRecord *linkRecord, SWMM_DeleteRecord *nodeRecord,
                                     SWMM_DeleteRecord *subcatchRecord)
{
    // Perf-plan Phase A2: one swmm_*_delete_many engine call per kind (one
    // name-index rebuild per batch instead of one per delete — the measured
    // dominant cost), then ONE order-preserving sweep per SoA vector instead
    // of K O(N) removeAt calls.  The engine compacts without reordering, so
    // its survivors are an exact subsequence of the pre-batch SoA: a
    // two-pointer name walk identifies precisely the dropped rows — cascade
    // deletions included — with no index bookkeeping across the batch.
    if (!m_engine)
        return false;

    // Nestable: inside a BulkEditCommand this joins the outer scope; called
    // bare it supplies the single rebuild+repaint itself.
    BulkEdit guard(this);

    const auto resolve = [this](const QStringList &names, auto indexFn) {
        QVector<int> idxs;
        idxs.reserve(names.size());
        for (const QString &n : names) {
            const int i = indexFn(m_engine, n.toUtf8().constData());
            if (i >= 0)
                idxs.append(i);
        }
        return idxs;
    };
    // Drop SoA rows whose name is gone from the engine.  `idFn(i)` is the
    // engine's post-batch name at index i; survivors keep relative order.
    const auto sweep = [](auto &vec, int engineCount, auto idFn, QStringList *dropped) {
        int w = 0, ei = 0;
        for (int r = 0; r < vec.size(); ++r) {
            const char *id = (ei < engineCount) ? idFn(ei) : nullptr;
            if (id && vec[r].name == QString::fromUtf8(id)) {
                if (w != r)
                    vec[w] = std::move(vec[r]);
                ++w;
                ++ei;
            } else if (dropped) {
                *dropped << vec[r].name;
            }
        }
        vec.resize(w);
    };

    bool any = false;

    // Nodes first — their cascade removes links, so the link list below is
    // resolved AFTER this batch (a cascade-deleted selected link resolves to
    // -1 and is skipped, matching the per-object path's skipLinks rule).
    if (!nodeNames.isEmpty()) {
        const QVector<int> idxs = resolve(nodeNames, swmm_node_index);
        if (!idxs.isEmpty() &&
            swmm_node_delete_many_recorded(m_engine, idxs.constData(), idxs.size(), nullptr,
                                           nodeRecord) == 0) {
            sweep(
                m_nodes, swmm_node_count(m_engine),
                [this](int i) { return swmm_node_id(m_engine, i); }, nullptr);
            sweep(
                m_links, swmm_link_count(m_engine),
                [this](int i) { return swmm_link_id(m_engine, i); }, cascadeLinkNames);
            any = true;
        }
    }
    if (!linkNames.isEmpty()) {
        const QVector<int> idxs = resolve(linkNames, swmm_link_index);
        if (!idxs.isEmpty() &&
            swmm_link_delete_many_recorded(m_engine, idxs.constData(), idxs.size(), nullptr,
                                           linkRecord) == 0) {
            sweep(
                m_links, swmm_link_count(m_engine),
                [this](int i) { return swmm_link_id(m_engine, i); }, nullptr);
            any = true;
        }
    }
    if (!subcatchNames.isEmpty()) {
        const QVector<int> idxs = resolve(subcatchNames, swmm_subcatch_index);
        if (!idxs.isEmpty() &&
            swmm_subcatch_delete_many_recorded(m_engine, idxs.constData(), idxs.size(), nullptr,
                                               subcatchRecord) == 0) {
            sweep(
                m_catchments, swmm_subcatch_count(m_engine),
                [this](int i) { return swmm_subcatch_id(m_engine, i); }, nullptr);
            any = true;
        }
    }
    if (!gageNames.isEmpty()) {
        const QVector<int> idxs = resolve(gageNames, swmm_gage_index);
        if (!idxs.isEmpty() &&
            swmm_gage_delete_many_recorded(m_engine, idxs.constData(), idxs.size(), nullptr,
                                           gageRecord) == 0) {
            sweep(
                m_gages, swmm_gage_count(m_engine),
                [this](int i) { return swmm_gage_id(m_engine, i); }, nullptr);
            any = true;
        }
    }

    if (any)
        m_bulkDirty = true;
    return any;
}

bool SWMMModelLayer::applySubcatchDelete(const QString &name, SWMM_DeleteRecord *record)
{
    if (!m_engine)
        return false;
    const QByteArray utf8 = name.toUtf8();
    const int idx = swmm_subcatch_index(m_engine, utf8.constData());
    if (idx < 0)
        return false;

    if (swmm_subcatch_delete_recorded(m_engine, idx, nullptr, record) != 0)
        return false;

    m_catchments.removeAt(idx);
    if (bulkEditActive()) {
        m_bulkDirty = true;
        return true;
    }

    compactCatchSceneEntry(idx);
    rebuildCategoryIndex();
    m_needsRebuild = true;
    emit repaintRequested();
    emit geometryChanged();
    return true;
}

// ---------------------------------------------------------------------------
// Slice BS Phase 6.9.2 — hydrograph + RDII decay MVC helpers
//
// Every mutation to [HYDROGRAPHS] / [RDII_DECAY] data lives here. The single
// hydrographChanged(uhName) signal is the synchronization seam: the four
// hydrograph models in hydrographmodels.cpp listen for it and refresh their
// views, and SWMMHydrographPropertyAdapter forwards it as its own
// changed() so the QPropertyModel-backed property panel re-reads.
// ---------------------------------------------------------------------------

bool SWMMModelLayer::applyHydrographAddGroup(const QString &name, const QString &gageName,
                                             int initialResponse)
{
    if (!m_engine || name.isEmpty())
        return false;
    if (initialResponse < 0 || initialResponse > 2)
        return false;

    const QByteArray uh = name.toUtf8();
    // Seed an ALL-month parameter row at the requested response with
    // R/T/K = (0, 0, 1) — K must be >= 1 per the engine contract
    // (openswmm_inflows.h:223). The user fills in the real values via the
    // editor's RTK table.
    if (swmm_hydrograph_set_rtk(m_engine, uh.constData(),
                                /*month=*/-1, initialResponse,
                                /*r=*/0.0, /*t=*/0.0, /*k=*/1.0) != SWMM_OK)
        return false;
    if (!gageName.isEmpty()) {
        const QByteArray gage = gageName.toUtf8();
        if (swmm_hydrograph_set_gage(m_engine, uh.constData(), gage.constData()) != SWMM_OK)
            return false;
    }
    emit hydrographChanged(name);
    return true;
}

bool SWMMModelLayer::applyHydrographRemoveGroup(const QString &name)
{
    if (!m_engine || name.isEmpty())
        return false;
    const QByteArray uh = name.toUtf8();
    if (swmm_hydrograph_remove_group(m_engine, uh.constData()) != SWMM_OK)
        return false;
    // Empty name signals "everything potentially changed" — the engine
    // also dropped any [RDII] node assignments referencing this group,
    // and listeners may need a full rebuild rather than a per-name diff.
    emit hydrographChanged(QString());
    return true;
}

bool SWMMModelLayer::applyHydrographRenameGroup(const QString &oldName, const QString &newName)
{
    if (!m_engine || oldName.isEmpty() || newName.isEmpty() || oldName == newName)
        return false;
    const QByteArray oldUtf8 = oldName.toUtf8();
    const int gn = swmm_hydrograph_group_count(m_engine);
    int idx = -1;
    char buf[64];
    for (int i = 0; i < gn; ++i) {
        if (swmm_hydrograph_group_id(m_engine, i, buf, sizeof(buf)) != SWMM_OK)
            continue;
        if (std::strcmp(buf, oldUtf8.constData()) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0)
        return false;

    const QByteArray newUtf8 = newName.toUtf8();
    if (swmm_hydrograph_group_rename(m_engine, idx, newUtf8.constData()) != SWMM_OK)
        return false;

    // Empty name → model layer rebuilds everything (old name is gone).
    emit hydrographChanged(QString());
    return true;
}

bool SWMMModelLayer::applySubcatchSetGage(int idx, const QString &gageName)
{
    if (!m_engine || idx < 0 || idx >= m_catchments.size())
        return false;
    if (gageName.isEmpty())
        return false; // SWMM requires a gage; clearing is not expressible

    const int g = swmm_gage_index(m_engine, gageName.toUtf8().constData());
    if (g < 0)
        return false;
    if (swmm_subcatch_set_gage(m_engine, idx, g) != SWMM_OK)
        return false;

    // In a bulk scope endBulkEdit announces once (geometryChanged + modelEdited);
    // per-row attributeChanged/modelEdited would be blocked anyway.
    if (bulkEditActive()) {
        m_bulkDirty = m_bulkAttrsEdited = true;
        return true;
    }
    emit attributeChanged(m_catchments[idx].name);
    emit modelEdited();
    return true;
}

void SWMMModelLayer::markHydrographsEdited()
{
    if (bulkEditActive()) {
        m_bulkDirty = m_bulkAttrsEdited = m_bulkHydroEdited = true;
        return;
    }
    emit hydrographChanged(QString());
    emit modelEdited();
}

bool SWMMModelLayer::applyHydrographSetGage(const QString &name, const QString &gageName)
{
    if (!m_engine || name.isEmpty())
        return false;
    const QByteArray uh = name.toUtf8();
    const QByteArray gage = gageName.toUtf8();
    const char *gagePtr = gageName.isEmpty() ? nullptr : gage.constData();
    if (swmm_hydrograph_set_gage(m_engine, uh.constData(), gagePtr) != SWMM_OK)
        return false;
    emit hydrographChanged(name);
    return true;
}

bool SWMMModelLayer::applyHydrographSetRtk(const QString &name, int month, int response, double r,
                                           double t, double k)
{
    if (!m_engine || name.isEmpty())
        return false;
    const QByteArray uh = name.toUtf8();
    if (swmm_hydrograph_set_rtk(m_engine, uh.constData(), month, response, r, t, k) != SWMM_OK)
        return false;
    emit hydrographChanged(name);
    return true;
}

bool SWMMModelLayer::applyHydrographSetIa(const QString &name, int month, int response, double dmax,
                                          double drecov, double dinit)
{
    if (!m_engine || name.isEmpty())
        return false;
    const QByteArray uh = name.toUtf8();
    if (swmm_hydrograph_set_ia(m_engine, uh.constData(), month, response, dmax, drecov, dinit) !=
        SWMM_OK)
        return false;
    emit hydrographChanged(name);
    return true;
}

bool SWMMModelLayer::applyHydrographRemoveEntry(const QString &name, int month, int response)
{
    if (!m_engine || name.isEmpty())
        return false;
    const QByteArray uh = name.toUtf8();
    if (swmm_hydrograph_remove_entry(m_engine, uh.constData(), month, response) != SWMM_OK)
        return false;
    emit hydrographChanged(name);
    return true;
}

bool SWMMModelLayer::applyHydrographClearMonths(const QString &name)
{
    if (!m_engine || name.isEmpty())
        return false;
    const QByteArray uh = name.toUtf8();
    if (swmm_hydrograph_clear_group_months(m_engine, uh.constData()) != SWMM_OK)
        return false;
    emit hydrographChanged(name);
    return true;
}

bool SWMMModelLayer::applyRdiiDecaySet(const QString &name, int response, double k_dep, double k_0,
                                       double k_T, double T_ref, double theta_rec, double T_freeze,
                                       bool snowOn, double snow_T, double snow_ddf)
{
    if (!m_engine || name.isEmpty())
        return false;
    const QByteArray uh = name.toUtf8();
    if (swmm_rdii_decay_set(m_engine, uh.constData(), response, k_dep, k_0, k_T, T_ref, theta_rec,
                            T_freeze, snowOn ? 1 : 0, snow_T, snow_ddf) != SWMM_OK)
        return false;
    emit hydrographChanged(name);
    return true;
}

bool SWMMModelLayer::applyRdiiDecayRemove(const QString &name, int response)
{
    if (!m_engine || name.isEmpty())
        return false;
    const QByteArray uh = name.toUtf8();
    if (swmm_rdii_decay_remove(m_engine, uh.constData(), response) != SWMM_OK)
        return false;
    emit hydrographChanged(name);
    return true;
}

// Lazy accessors — one shared model instance per kind, constructed on first
// use and parented to the layer so destruction is automatic.
HydrographGroupListModel *SWMMModelLayer::hydrographGroupListModel()
{
    if (!m_uhGroupListModel)
        m_uhGroupListModel = new HydrographGroupListModel(this);
    return m_uhGroupListModel;
}

HydrographRtkTableModel *SWMMModelLayer::hydrographRtkModel()
{
    if (!m_uhRtkModel)
        m_uhRtkModel = new HydrographRtkTableModel(this);
    return m_uhRtkModel;
}

HydrographIaTableModel *SWMMModelLayer::hydrographIaModel()
{
    if (!m_uhIaModel)
        m_uhIaModel = new HydrographIaTableModel(this);
    return m_uhIaModel;
}

HydrographDecayTableModel *SWMMModelLayer::hydrographDecayModel()
{
    if (!m_uhDecayModel)
        m_uhDecayModel = new HydrographDecayTableModel(this);
    return m_uhDecayModel;
}

QObject *SWMMModelLayer::ensureTimeseriesRegistry()
{
    using openswmmvis::timeseries::TimeseriesRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<TimeseriesRegistry *>(m_tsRegistry);
    if (!reg || m_tsRegistryEngineHandle != eng) {
        // Observation-copy bindings live on the series, not in the engine:
        // carry them over a rebuild, and pick up any the .oswp restored first.
        QJsonArray bindings = std::exchange(m_pendingObservationBindings, {});
        if (reg)
            for (const auto &binding : reg->observationBindings())
                bindings.append(binding);
        if (m_tsRegistry)
            m_tsRegistry->deleteLater();
        reg = new TimeseriesRegistry(this);
        m_tsRegistry = reg;
        m_tsRegistryEngineHandle = eng;
        connect(this, &SWMMModelLayer::engineAboutToClose, reg, &TimeseriesRegistry::detachEngine);
        reg->loadFromEngine(eng);
        for (const QString &name : reg->restoreObservationBindings(bindings))
            qCWarning(lcLoadModel).noquote()
                << "Time series" << name
                << "is no longer in the model; its link to observations was dropped.";
        // Anchor for relative-path DISPLAY in the timeseries editor. Refreshed
        // below on every call too, so it follows a Save As.
        // Connect AFTER the initial seed so the bulk providerAdded burst
        // doesn't storm the Object Browser. Mutations fire at dialog
        // submit, which may precede the deferred saveToEngine flush —
        // dataObjectCount/NameAt are registry-preferred for this reason.
        auto onMutated = [this] {
            m_tablePartitionDirty = true;
            emit dataObjectsChanged();
            emit modelEdited();
        };
        connect(reg, &TimeseriesRegistry::providerAdded, this, onMutated);
        connect(reg, &TimeseriesRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &TimeseriesRegistry::providerRenamed, this, onMutated);

        // The registry signals above cover the provider SET only. Point and
        // metadata edits inside a provider are equally .inp data, so subscribe
        // to each provider's content signals for dirty tracking — both the
        // ones seeded by loadFromEngine and any added later.
        using openswmmvis::timeseries::TimeseriesProvider;
        auto watch = [this](TimeseriesProvider *p) {
            if (!p)
                return;
            connect(p, &TimeseriesProvider::pointsChanged, this, &SWMMModelLayer::markEdited);
            connect(p, &TimeseriesProvider::pointsInserted, this, &SWMMModelLayer::markEdited);
            connect(p, &TimeseriesProvider::pointsRemoved, this, &SWMMModelLayer::markEdited);
            connect(p, &TimeseriesProvider::metadataChanged, this, &SWMMModelLayer::markEdited);
            connect(p, &TimeseriesProvider::sourceModeChanged, this, &SWMMModelLayer::markEdited);
            connect(p, &TimeseriesProvider::timeModeChanged, this, &SWMMModelLayer::markEdited);
        };
        for (auto *p : reg->providers())
            watch(p);
        connect(reg, &TimeseriesRegistry::providerAdded, this, watch);

        // Keep the registry's cached simulation start live while an editor
        // is open: START_DATE / START_TIME edits land through setOption(),
        // which emits optionsChanged. (The tail of this function re-seeds on
        // every call as well, covering paths that bypass setOption.)
        connect(this, &SWMMModelLayer::optionsChanged, reg, [this, reg] {
            reg->setSimulationStart(SimulationOptionsDialog::parseEngineDateTime(
                getOption(QByteArrayLiteral("START_DATE"), QString()),
                getOption(QByteArrayLiteral("START_TIME"), QStringLiteral("00:00:00"))));
        });

        // Dirty tracking follows edits. Publishing pending samples does not
        // independently mark the project edited.
    }
    // Outside the construction branch so the anchor follows a Save As, which
    // moves modelFilePath() without rebuilding the registry.
    reg->setProjectAnchor(QFileInfo(modelFilePath()).absolutePath());
    // Ditto for the simulation start (anchor for Relative-mode series and the
    // seed time for a new series' first point).
    reg->setSimulationStart(SimulationOptionsDialog::parseEngineDateTime(
        getOption(QByteArrayLiteral("START_DATE"), QString()),
        getOption(QByteArrayLiteral("START_TIME"), QStringLiteral("00:00:00"))));
    // The project's units label each series by what uses it (the editor's header and axis).
    reg->setQuantityLabeler(
        [units = QPointer<UnitSystem>(m_units ? m_units.data() : UnitSystem::instance())](int q) {
            return units ? units->seriesUnitLabel(q) : QString();
        });
    return reg;
}

QJsonArray SWMMModelLayer::timeseriesObservationBindings() const
{
    using openswmmvis::timeseries::TimeseriesRegistry;
    if (auto *reg = liveRegistry<TimeseriesRegistry>(m_tsRegistry, m_tsRegistryEngineHandle, m_engine))
        return reg->observationBindings();
    return m_pendingObservationBindings;
}

QStringList SWMMModelLayer::restoreTimeseriesObservationBindings(const QJsonArray &bindings)
{
    using openswmmvis::timeseries::TimeseriesRegistry;
    if (auto *reg = liveRegistry<TimeseriesRegistry>(m_tsRegistry, m_tsRegistryEngineHandle, m_engine))
        return reg->restoreObservationBindings(bindings);
    m_pendingObservationBindings = bindings; // applied when the registry is created
    return {};
}

QObject *SWMMModelLayer::ensurePatternRegistry()
{
    using openswmmvis::pattern::PatternRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<PatternRegistry *>(m_patternRegistry);
    if (!reg || m_patternRegistryEngineHandle != eng) {
        if (m_patternRegistry)
            m_patternRegistry->deleteLater();
        reg = new PatternRegistry(this);
        m_patternRegistry = reg;
        m_patternRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        // Attach AFTER loadFromEngine so the initial seed doesn't try to
        // re-add patterns the engine already has.
        reg->attachEngine(eng);
        auto onMutated = [this] {
            emit dataObjectsChanged();
            emit modelEdited();
        };
        connect(reg, &PatternRegistry::providerAdded, this, onMutated);
        connect(reg, &PatternRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &PatternRegistry::providerRenamed, this, onMutated);

        // Factor edits inside a pattern are .inp data but never reach the
        // registry — subscribe per provider for dirty tracking.
        using openswmmvis::pattern::PatternProvider;
        auto watch = [this](PatternProvider *p) {
            if (!p)
                return;
            connect(p, &PatternProvider::factorChanged, this, &SWMMModelLayer::markEdited);
            connect(p, &PatternProvider::factorsChanged, this, &SWMMModelLayer::markEdited);
            connect(p, &PatternProvider::typeChanged, this, &SWMMModelLayer::markEdited);
        };
        for (auto *p : reg->providers())
            watch(p);
        connect(reg, &PatternRegistry::providerAdded, this, watch);

        // Deliberately NOT wired to the registry's saveToEngine flush: the
        // signals above already fire at edit time, so dirty tracking is
        // complete. saveToEngine() is a deferred flush that the editor dialog
        // runs unconditionally on close — including Cancel — so marking the
        // project edited from it would dirty an untouched project and force a
        // needless full .inp rewrite on the next run.
    }
    return reg;
}

QObject *SWMMModelLayer::ensureCurveRegistry()
{
    using openswmmvis::curve::CurveRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<CurveRegistry *>(m_curveRegistry);
    if (!reg || m_curveRegistryEngineHandle != eng) {
        if (m_curveRegistry)
            m_curveRegistry->deleteLater();
        reg = new CurveRegistry(this);
        m_curveRegistry = reg;
        m_curveRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        auto onMutated = [this] {
            m_tablePartitionDirty = true;
            emit dataObjectsChanged();
            emit modelEdited();
        };
        connect(reg, &CurveRegistry::providerAdded, this, onMutated);
        connect(reg, &CurveRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &CurveRegistry::providerRenamed, this, onMutated);

        // Point and curve-type edits inside a provider never reach the
        // registry — subscribe per provider for dirty tracking.
        using openswmmvis::curve::CurveProvider;
        auto watch = [this](CurveProvider *p) {
            if (!p)
                return;
            connect(p, &CurveProvider::pointsChanged, this, &SWMMModelLayer::markEdited);
            connect(p, &CurveProvider::pointsInserted, this, &SWMMModelLayer::markEdited);
            connect(p, &CurveProvider::pointsRemoved, this, &SWMMModelLayer::markEdited);
            connect(p, &CurveProvider::typeChanged, this, &SWMMModelLayer::markEdited);
        };
        for (auto *p : reg->providers())
            watch(p);
        connect(reg, &CurveRegistry::providerAdded, this, watch);
        // CUSTOM conduits built again from an edited shape curve.
        connect(reg, &CurveRegistry::customSectionsRebuilt, this, [this](const QStringList &links) {
            for (const QString &link : links)
                emit attributeChanged(link);
        });

        // Deliberately NOT wired to the registry's saveToEngine flush: the
        // signals above already fire at edit time, so dirty tracking is
        // complete. saveToEngine() is a deferred flush that the editor dialog
        // runs unconditionally on close — including Cancel — so marking the
        // project edited from it would dirty an untouched project and force a
        // needless full .inp rewrite on the next run.
    }
    return reg;
}

bool SWMMModelLayer::flushDataObjectRegistries(QString *error)
{
    SWMM_Engine eng = engine();
    if (!eng)
        return true;
    using openswmmvis::timeseries::TimeseriesRegistry;
    // Time series edits to a LIVE series (not an editor's draft) are published
    // on the next event-loop turn; publish any still queued.
    if (auto *series = liveRegistry<TimeseriesRegistry>(m_tsRegistry, m_tsRegistryEngineHandle, eng);
        series && !series->flushPendingEdits(error))
        return false;
    // Not the LID control, curve, pattern, transect, street, pollutant, aquifer
    // and inlet registries: their editors write the model at Apply, so the
    // registries hold nothing the engine lacks, and writing them here put a
    // stale copy over engine edits made around them (Properties panel
    // adapters). Apply/Revert plan §9, Phase 7.
    return true;
}

// ---------------------------------------------------------------------------
// Slice BR Phase 6.8.1 — control-rule MVC layer
// ---------------------------------------------------------------------------
//
// All four apply helpers share one primitive: snapshot every rule's text
// from the engine, apply the requested edit to the snapshot, clear the
// engine's rule list, then re-add the snapshot. The engine has no per-rule
// mutator (DA-ENG-11), so this is the only way to preserve rule order.
// The cost is O(N) text per edit; N is typically < 100 rules in real
// projects so this is fine.
//
// Naming. The "current name" comparison uses `swmm_control_get_id` which
// parses the `RULE <name>` header server-side. This matches what
// `SWMMControlRulePropertyAdapter::idx()` does and keeps the GUI and
// engine in agreement about rule identity.

namespace
{

// Helper: snapshot every rule's text into a vector of UTF-8 strings.
// Returns false on engine-side failure (any single _get_rule miss aborts).
/**
 * @param[in] eng Borrowed readable engine.
 * @param[out] out Cleared/partly appended ordered UTF-8 rule bodies through 8192-byte buffer.
 * @param[out] outIds Cleared/parallel parsed IDs through 256-byte buffer; malformed ID becomes
 *   empty.
 * @return True after all body reads, false negative count/any body read failure with partial
 *   snapshots retained.
 */
bool snapshotControlRules(SWMM_Engine eng, std::vector<std::string> &out,
                          std::vector<std::string> &outIds)
{
    out.clear();
    outIds.clear();
    const int n = swmm_control_count(eng);
    if (n < 0)
        return false;
    out.reserve(static_cast<std::size_t>(n));
    outIds.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        char body[8192] = {};
        if (swmm_control_get_rule(eng, i, body, sizeof(body)) != SWMM_OK)
            return false;
        char idBuf[256] = {};
        // ID lookup may fail for malformed rules — we store an empty
        // ID string in that case so the slot stays in the snapshot.
        if (swmm_control_get_id(eng, i, idBuf, sizeof(idBuf)) != SWMM_OK)
            idBuf[0] = '\0';
        out.emplace_back(body);
        outIds.emplace_back(idBuf);
    }
    return true;
}

// Helper: re-write the `RULE <oldName>` header on the first line of `body`
// to `RULE <newName>`. Tolerates lowercase / mixed-case keywords and
// leading whitespace, matching the engine's `parse_rule_name`. Returns
// false if the body does not begin with a parseable RULE token (caller
// preserves the body unchanged in that case).
/**
 * @param[in, out] body Mutable complete rule text; leading whitespace allowed.
 * @param[in] newName Identifier substituted verbatim, caller validates INP grammar.
 * @return True if first nonspace token is case-insensitive RULE plus whitespace; replaces following
 *   token (possibly empty), preserving other text. False unchanged if unrecognized.
 */
bool rewriteRuleHeader(QString &body, const QString &newName)
{
    // Find the start of the first non-whitespace line.
    int i = 0;
    while (i < body.size() && body.at(i).isSpace())
        ++i;
    if (i + 4 > body.size())
        return false;
    const QStringView head = QStringView(body).mid(i, 4);
    if (head.compare(QStringLiteral("RULE"), Qt::CaseInsensitive) != 0)
        return false;
    // Require whitespace after RULE.
    if (i + 4 >= body.size() || !body.at(i + 4).isSpace())
        return false;
    int j = i + 4;
    while (j < body.size() && body.at(j).isSpace())
        ++j;
    int k = j;
    while (k < body.size() && !body.at(k).isSpace())
        ++k;
    // Replace [j, k) with newName.
    body.replace(j, k - j, newName);
    return true;
}

// Helper: rewrite the engine's full rule list from a snapshot. The clear
// runs before any add, so a body the engine rejects part-way would otherwise
// take every rule after it along; on failure the pre-edit list in `original`
// is put back (best effort) and false is returned.
/**
 * @param[in] eng Borrowed editable engine.
 * @param[in] snap Requested ordered full UTF-8 rule list.
 * @param[in] original Original list for best-effort restoration.
 * @return True after clear and every add accepted. False clear/add failure; after add failure
 *   attempts clear/readd original, but ignores restoration add errors, so engine may remain
 *   partial.
 */
bool rewriteControlRules(SWMM_Engine eng, const std::vector<std::string> &snap,
                         const std::vector<std::string> &original)
{
    if (swmm_control_clear_rules(eng) != SWMM_OK)
        return false;
    for (const auto &text : snap) {
        if (swmm_control_add_rule(eng, text.c_str()) == SWMM_OK)
            continue;
        if (swmm_control_clear_rules(eng) == SWMM_OK)
            for (const auto &kept : original)
                swmm_control_add_rule(eng, kept.c_str());
        return false;
    }
    return true;
}

// Helper: locate the slot whose parsed `RULE <name>` header equals `name`
// (case-insensitive, matching the engine's keyword tokenizer). Returns
// -1 if not found. The caller passes the snapshot's ID list rather than
// re-walking the engine on every call.
/**
 * @param[in] ids Ordered parsed UTF-8 rule IDs; empty malformed slots retained.
 * @param[in] name Name matched case-insensitively via Unicode lowercase.
 * @return First matching slot or minus one, without engine reads.
 */
int findRuleSlot(const std::vector<std::string> &ids, const QString &name)
{
    const QString lower = name.toLower();
    for (int i = 0; i < static_cast<int>(ids.size()); ++i) {
        if (QString::fromUtf8(ids[static_cast<std::size_t>(i)].c_str()).toLower() == lower)
            return i;
    }
    return -1;
}

} // namespace

bool SWMMModelLayer::applyControlRuleAdd(const QString &name, const QString &body,
                                         QString *outError)
{
    if (!m_engine || name.isEmpty()) {
        if (outError)
            *outError = tr("Engine not open or rule name is empty.");
        return false;
    }
    // Registry uniqueness check (case-insensitive) — the engine permits
    // duplicates but we don't, since the editor's name strip is the
    // canonical identity surface.
    using openswmmvis::controls::ControlRuleRegistry;
    if (auto *reg = qobject_cast<ControlRuleRegistry *>(ensureControlRuleRegistry())) {
        if (reg->hasName(name)) {
            if (outError)
                *outError = tr("A control rule named \"%1\" already exists.").arg(name);
            return false;
        }
    }
    const QByteArray utf8 = body.toUtf8();
    if (swmm_control_add_rule(m_engine, utf8.constData()) != SWMM_OK) {
        if (outError)
            *outError = tr("Engine refused the rule body.");
        return false;
    }
    // Mirror to the registry without re-walking the engine.
    if (auto *reg = qobject_cast<ControlRuleRegistry *>(ensureControlRuleRegistry()))
        reg->create(name, body);
    emit controlRulesChanged(name);
    return true;
}

bool SWMMModelLayer::applyControlRuleReplace(const QString &name, const QString &newBody,
                                             QString *outError)
{
    if (!m_engine || name.isEmpty()) {
        if (outError)
            *outError = tr("Engine not open or rule name is empty.");
        return false;
    }
    // Rule identity IS the `RULE <name>` header: the engine derives the id
    // from it and the registry is keyed by it. A body without one, or with a
    // name the .inp format would truncate (spaces), must not reach the
    // engine — it would store under a different name than the registry
    // holds and every later edit would fail with "No rule named … found".
    QString headerProblem;
    const QString header = openswmmvis::controls::ruleHeaderName(newBody, &headerProblem);
    if (header.isEmpty()) {
        if (outError)
            *outError = headerProblem;
        return false;
    }
    const bool renames = header.compare(name, Qt::CaseInsensitive) != 0;
    using openswmmvis::controls::ControlRuleRegistry;
    auto *reg = qobject_cast<ControlRuleRegistry *>(ensureControlRuleRegistry());
    if (renames && reg && reg->hasName(header)) {
        if (outError)
            *outError = tr("A control rule named \"%1\" already exists.").arg(header);
        return false;
    }

    std::vector<std::string> snap;
    std::vector<std::string> ids;
    if (!snapshotControlRules(m_engine, snap, ids)) {
        if (outError)
            *outError = tr("Failed to snapshot existing rules.");
        return false;
    }
    const int slot = findRuleSlot(ids, name);
    if (slot < 0) {
        if (outError)
            *outError = tr("No rule named \"%1\" found.").arg(name);
        return false;
    }
    const std::vector<std::string> original = snap;
    snap[static_cast<std::size_t>(slot)] = newBody.toUtf8().toStdString();
    if (!rewriteControlRules(m_engine, snap, original)) {
        if (outError)
            *outError = tr("Engine refused the rewritten rule list.");
        return false;
    }
    // Mirror to the registry — including a retyped header, which is a rename.
    if (reg) {
        if (auto *p = reg->findByName(name)) {
            if (renames)
                reg->rename(p, header);
            p->setBody(newBody);
        }
    }
    emit controlRulesChanged(renames ? QString() : name);
    return true;
}

bool SWMMModelLayer::applyControlRuleRename(const QString &oldName, const QString &newName,
                                            QString *outError)
{
    if (!m_engine || oldName.isEmpty() || newName.isEmpty()) {
        if (outError)
            *outError = tr("Engine not open or rule name is empty.");
        return false;
    }
    // The new name becomes the `RULE <name>` header, so it is bound by the
    // same .inp identifier rules as the create card (no spaces, ';', '[', ']').
    if (const QString why = openswmmvis::swmmIdentifierProblem(newName); !why.isEmpty()) {
        if (outError)
            *outError = why;
        return false;
    }
    if (oldName.compare(newName, Qt::CaseInsensitive) == 0) {
        // Case-only rename — keep the registry's identity but no engine touch
        // is strictly necessary. Pass through for consistency.
        using openswmmvis::controls::ControlRuleRegistry;
        if (auto *reg = qobject_cast<ControlRuleRegistry *>(ensureControlRuleRegistry())) {
            if (auto *p = reg->findByName(oldName)) {
                if (!reg->rename(p, newName)) {
                    if (outError)
                        *outError = tr("Rename refused.");
                    return false;
                }
            }
        }
        emit controlRulesChanged(newName);
        return true;
    }
    // Uniqueness against the registry.
    using openswmmvis::controls::ControlRuleRegistry;
    auto *reg = qobject_cast<ControlRuleRegistry *>(ensureControlRuleRegistry());
    if (reg && reg->hasName(newName)) {
        if (outError)
            *outError = tr("A control rule named \"%1\" already exists.").arg(newName);
        return false;
    }

    std::vector<std::string> snap;
    std::vector<std::string> ids;
    if (!snapshotControlRules(m_engine, snap, ids)) {
        if (outError)
            *outError = tr("Failed to snapshot existing rules.");
        return false;
    }
    const int slot = findRuleSlot(ids, oldName);
    if (slot < 0) {
        if (outError)
            *outError = tr("No rule named \"%1\" found.").arg(oldName);
        return false;
    }
    const std::vector<std::string> original = snap;
    QString rewritten = QString::fromUtf8(snap[static_cast<std::size_t>(slot)].c_str());
    if (!rewriteRuleHeader(rewritten, newName)) {
        // Body has no parseable RULE header — engine would reject the
        // rename round-trip anyway. Synthesize a header so the body becomes
        // well-formed.
        rewritten = QStringLiteral("RULE %1\n").arg(newName) + rewritten;
    }
    snap[static_cast<std::size_t>(slot)] = rewritten.toUtf8().toStdString();
    if (!rewriteControlRules(m_engine, snap, original)) {
        if (outError)
            *outError = tr("Engine refused the rewritten rule list.");
        return false;
    }
    // Mirror to the registry.
    if (reg) {
        if (auto *p = reg->findByName(oldName)) {
            reg->rename(p, newName);
            p->setBody(rewritten);
        }
    }
    // Empty name → "rebuild everything" (old name is gone).
    emit controlRulesChanged(QString());
    return true;
}

bool SWMMModelLayer::applyControlRuleRemove(const QString &name, QString *outError)
{
    if (!m_engine || name.isEmpty()) {
        if (outError)
            *outError = tr("Engine not open or rule name is empty.");
        return false;
    }
    std::vector<std::string> snap;
    std::vector<std::string> ids;
    if (!snapshotControlRules(m_engine, snap, ids)) {
        if (outError)
            *outError = tr("Failed to snapshot existing rules.");
        return false;
    }
    const int slot = findRuleSlot(ids, name);
    if (slot < 0) {
        if (outError)
            *outError = tr("No rule named \"%1\" found.").arg(name);
        return false;
    }
    const std::vector<std::string> original = snap;
    snap.erase(snap.begin() + slot);
    if (!rewriteControlRules(m_engine, snap, original)) {
        if (outError)
            *outError = tr("Engine refused the rewritten rule list.");
        return false;
    }
    using openswmmvis::controls::ControlRuleRegistry;
    if (auto *reg = qobject_cast<ControlRuleRegistry *>(ensureControlRuleRegistry())) {
        if (auto *p = reg->findByName(name))
            reg->remove(p);
    }
    emit controlRulesChanged(QString());
    return true;
}

bool SWMMModelLayer::applyControlRuleInsert(int position, const QString &name, const QString &body,
                                            QString *outError)
{
    if (!m_engine || name.isEmpty()) {
        if (outError)
            *outError = tr("Engine not open or rule name is empty.");
        return false;
    }
    using openswmmvis::controls::ControlRuleRegistry;
    auto *reg = qobject_cast<ControlRuleRegistry *>(ensureControlRuleRegistry());
    if (reg && reg->hasName(name)) {
        if (outError)
            *outError = tr("A control rule named \"%1\" already exists.").arg(name);
        return false;
    }
    std::vector<std::string> snap;
    std::vector<std::string> ids;
    if (!snapshotControlRules(m_engine, snap, ids)) {
        if (outError)
            *outError = tr("Failed to snapshot existing rules.");
        return false;
    }
    const std::vector<std::string> original = snap;
    const auto slot = static_cast<std::size_t>(std::clamp(position, 0, int(snap.size())));
    snap.insert(snap.begin() + slot, body.toUtf8().toStdString());
    if (!rewriteControlRules(m_engine, snap, original)) {
        if (outError)
            *outError = tr("Engine refused the rewritten rule list.");
        return false;
    }
    if (reg)
        reg->create(name, body);
    emit controlRulesChanged(QString());
    return true;
}

QObject *SWMMModelLayer::ensureControlRuleRegistry()
{
    using openswmmvis::controls::ControlRuleRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<ControlRuleRegistry *>(m_controlRuleRegistry);
    if (!reg || m_controlRuleRegistryEngineHandle != eng) {
        if (m_controlRuleRegistry)
            m_controlRuleRegistry->deleteLater();
        reg = new ControlRuleRegistry(this);
        m_controlRuleRegistry = reg;
        m_controlRuleRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
    }
    return reg;
}

// ---------------------------------------------------------------------------
// Slice BQ Phase 6.7.4 — transect MVC layer
// ---------------------------------------------------------------------------

QObject *SWMMModelLayer::ensureTransectRegistry()
{
    using openswmmvis::transect::TransectRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<TransectRegistry *>(m_transectRegistry);
    if (!reg || m_transectRegistryEngineHandle != eng) {
        if (m_transectRegistry)
            m_transectRegistry->deleteLater();
        reg = new TransectRegistry(this);
        m_transectRegistry = reg;
        m_transectRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        auto onMutated = [this] { emit dataObjectsChanged(); };
        connect(reg, &TransectRegistry::providerAdded, this, onMutated);
        connect(reg, &TransectRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &TransectRegistry::providerRenamed, this, onMutated);
        // Parameter edits inside a provider reach neither the add/remove/rename
        // signals above nor any layer signal. Track them at EDIT time, not at
        // the registry's saveToEngine() flush: the comprehensive editors run
        // that flush unconditionally after exec() — including on Cancel — so a
        // flush-time signal would dirty an untouched project and force a full
        // .inp rewrite on the next run.
        connect(reg, &TransectRegistry::providerPointsChanged, this, &SWMMModelLayer::markEdited);
        connect(reg, &TransectRegistry::providerMetadataChanged, this, &SWMMModelLayer::markEdited);
    }
    return reg;
}

QObject *SWMMModelLayer::ensureStreetRegistry()
{
    using openswmmvis::street::StreetRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<StreetRegistry *>(m_streetRegistry);
    if (!reg || m_streetRegistryEngineHandle != eng) {
        if (m_streetRegistry)
            m_streetRegistry->deleteLater();
        reg = new StreetRegistry(this);
        m_streetRegistry = reg;
        m_streetRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        auto onMutated = [this] { emit dataObjectsChanged(); };
        connect(reg, &StreetRegistry::providerAdded, this, onMutated);
        connect(reg, &StreetRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &StreetRegistry::providerRenamed, this, onMutated);
        // Parameter edits inside a provider reach neither the add/remove/rename
        // signals above nor any layer signal. Track them at EDIT time, not at
        // the registry's saveToEngine() flush: the comprehensive editors run
        // that flush unconditionally after exec() — including on Cancel — so a
        // flush-time signal would dirty an untouched project and force a full
        // .inp rewrite on the next run.
        connect(reg, &StreetRegistry::providerParamsChanged, this, &SWMMModelLayer::markEdited);
        // Editors announce a street's parameters after the engine write, which builds again the
        // STREET conduits drawn from it (StreetRegistry::saveToEngine): announce them. The Data
        // tab holds this layer's signals then and announces them itself.
        connect(reg, &StreetRegistry::providerParamsChanged, this,
                [this, reg](openswmmvis::street::StreetProvider *p) {
                    for (const QString &link : reg->streetLinks(p->name()))
                        emit attributeChanged(link);
                });
    }
    return reg;
}

QObject *SWMMModelLayer::ensureSectionGeometryRegistry()
{
    using openswmmvis::sectiongeometry::SectionGeometryProvider;
    using openswmmvis::sectiongeometry::SectionGeometryRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<SectionGeometryRegistry *>(m_sectionGeometryRegistry);
    if (!reg || m_sectionGeometryRegistryEngineHandle != eng) {
        if (m_sectionGeometryRegistry)
            m_sectionGeometryRegistry->deleteLater();
        reg = new SectionGeometryRegistry(this);
        m_sectionGeometryRegistry = reg;
        m_sectionGeometryRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        auto onMutated = [this] {
            m_tablePartitionDirty = true; // the Curves rows read XPOLYGON curves from the engine
            emit dataObjectsChanged();
        };
        connect(reg, &SectionGeometryRegistry::providerAdded, this, onMutated);
        connect(reg, &SectionGeometryRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &SectionGeometryRegistry::providerRenamed, this, onMutated);
        connect(reg, &SectionGeometryRegistry::providerVerticesChanged, this,
                &SWMMModelLayer::markEdited);
        // A saved curve rebuilt the links drawn from it: their depth, width and drawing changed.
        connect(reg, &SectionGeometryRegistry::curveLinksRebuilt, this,
                [this](SectionGeometryProvider *, const QStringList &links) {
                    for (const QString &link : links)
                        emit attributeChanged(link);
                });
    }
    return reg;
}

QObject *SWMMModelLayer::ensurePollutantRegistry()
{
    using openswmmvis::pollutant::PollutantRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<PollutantRegistry *>(m_pollutantRegistry);
    if (!reg || m_pollutantRegistryEngineHandle != eng) {
        if (m_pollutantRegistry)
            m_pollutantRegistry->deleteLater();
        reg = new PollutantRegistry(this);
        m_pollutantRegistry = reg;
        m_pollutantRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        auto onMutated = [this] { emit dataObjectsChanged(); };
        connect(reg, &PollutantRegistry::providerAdded, this, onMutated);
        connect(reg, &PollutantRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &PollutantRegistry::providerRenamed, this, onMutated);
        // Parameter edits inside a provider reach neither the add/remove/rename
        // signals above nor any layer signal. Track them at EDIT time, not at
        // the registry's saveToEngine() flush: the comprehensive editors run
        // that flush unconditionally after exec() — including on Cancel — so a
        // flush-time signal would dirty an untouched project and force a full
        // .inp rewrite on the next run.
        connect(reg, &PollutantRegistry::providerParamsChanged, this, &SWMMModelLayer::markEdited);
    }
    return reg;
}

QObject *SWMMModelLayer::ensureLandUseRegistry()
{
    using openswmmvis::landuse::LandUseRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<LandUseRegistry *>(m_landUseRegistry);
    if (!reg || m_landUseRegistryEngineHandle != eng) {
        if (m_landUseRegistry)
            m_landUseRegistry->deleteLater();
        reg = new LandUseRegistry(this);
        m_landUseRegistry = reg;
        m_landUseRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        auto onMutated = [this] { emit dataObjectsChanged(); };
        connect(reg, &LandUseRegistry::providerAdded, this, onMutated);
        connect(reg, &LandUseRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &LandUseRegistry::providerRenamed, this, onMutated);
        // Parameter edits inside a provider reach neither the add/remove/rename
        // signals above nor any layer signal. Track them at EDIT time, not at
        // the registry's saveToEngine() flush: the comprehensive editors run
        // that flush unconditionally after exec() — including on Cancel — so a
        // flush-time signal would dirty an untouched project and force a full
        // .inp rewrite on the next run.
        connect(reg, &LandUseRegistry::providerParamsChanged, this, &SWMMModelLayer::markEdited);
    }
    return reg;
}

QObject *SWMMModelLayer::ensureAquiferRegistry()
{
    using openswmmvis::aquifer::AquiferRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<AquiferRegistry *>(m_aquiferRegistry);
    if (!reg || m_aquiferRegistryEngineHandle != eng) {
        if (m_aquiferRegistry)
            m_aquiferRegistry->deleteLater();
        reg = new AquiferRegistry(this);
        m_aquiferRegistry = reg;
        m_aquiferRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        auto onMutated = [this] { emit dataObjectsChanged(); };
        connect(reg, &AquiferRegistry::providerAdded, this, onMutated);
        connect(reg, &AquiferRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &AquiferRegistry::providerRenamed, this, onMutated);
        // Parameter edits inside a provider reach neither the add/remove/rename
        // signals above nor any layer signal. Track them at EDIT time, not at
        // the registry's saveToEngine() flush: the comprehensive editors run
        // that flush unconditionally after exec() — including on Cancel — so a
        // flush-time signal would dirty an untouched project and force a full
        // .inp rewrite on the next run.
        connect(reg, &AquiferRegistry::providerParamsChanged, this, &SWMMModelLayer::markEdited);
        // Evaporation patterns are referenced by name. The engine rewrites the
        // reference on a pattern rename and clears it on a delete; follow both
        // or the next save writes the stale name back.
        using openswmmvis::pattern::PatternProvider;
        using openswmmvis::pattern::PatternRegistry;
        if (auto *patterns = qobject_cast<PatternRegistry *>(ensurePatternRegistry())) {
            connect(patterns, &PatternRegistry::providerRenamed, reg,
                    [reg](PatternProvider *, const QString &prev, const QString &now) {
                        reg->followPatternReference(prev, now);
                    });
            connect(patterns, &PatternRegistry::providerAboutToBeRemoved, reg,
                    [reg](PatternProvider *p) {
                        if (p)
                            reg->followPatternReference(p->name(), QString());
                    });
        }
    }
    return reg;
}

QObject *SWMMModelLayer::ensureSnowpackRegistry()
{
    using openswmmvis::snowpack::SnowpackRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<SnowpackRegistry *>(m_snowpackRegistry);
    if (!reg || m_snowpackRegistryEngineHandle != eng) {
        if (m_snowpackRegistry)
            m_snowpackRegistry->deleteLater();
        reg = new SnowpackRegistry(this);
        m_snowpackRegistry = reg;
        m_snowpackRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        auto onMutated = [this] { emit dataObjectsChanged(); };
        connect(reg, &SnowpackRegistry::providerAdded, this, onMutated);
        connect(reg, &SnowpackRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &SnowpackRegistry::providerRenamed, this, onMutated);
        // Parameter edits inside a provider reach neither the add/remove/rename
        // signals above nor any layer signal. Track them at EDIT time, not at
        // the registry's saveToEngine() flush: the comprehensive editors run
        // that flush unconditionally after exec() — including on Cancel — so a
        // flush-time signal would dirty an untouched project and force a full
        // .inp rewrite on the next run.
        connect(reg, &SnowpackRegistry::providerParamsChanged, this, &SWMMModelLayer::markEdited);
    }
    return reg;
}

QObject *SWMMModelLayer::ensureInletRegistry()
{
    using openswmmvis::inlet::InletRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<InletRegistry *>(m_inletRegistry);
    if (!reg || m_inletRegistryEngineHandle != eng) {
        if (m_inletRegistry)
            m_inletRegistry->deleteLater();
        reg = new InletRegistry(this);
        m_inletRegistry = reg;
        m_inletRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        auto onMutated = [this] { emit dataObjectsChanged(); };
        connect(reg, &InletRegistry::providerAdded, this, onMutated);
        connect(reg, &InletRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &InletRegistry::providerRenamed, this, onMutated);
        // Parameter edits inside a provider reach neither the add/remove/rename
        // signals above nor any layer signal. Track them at EDIT time, not at
        // the registry's saveToEngine() flush: the comprehensive editors run
        // that flush unconditionally after exec() — including on Cancel — so a
        // flush-time signal would dirty an untouched project and force a full
        // .inp rewrite on the next run.
        connect(reg, &InletRegistry::providerParamsChanged, this, &SWMMModelLayer::markEdited);
        // Custom capture curves are referenced by name; the engine rewrites
        // the reference on a curve rename, so the cached name must follow.
        using openswmmvis::curve::CurveProvider;
        using openswmmvis::curve::CurveRegistry;
        if (auto *curves = qobject_cast<CurveRegistry *>(ensureCurveRegistry()))
            connect(curves, &CurveRegistry::providerRenamed, reg,
                    [reg](CurveProvider *, const QString &prev, const QString &now) {
                        reg->followCurveReference(prev, now);
                    });
    }
    return reg;
}

QObject *SWMMModelLayer::ensureLidControlRegistry()
{
    using openswmmvis::lid::LidControlRegistry;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    auto *reg = qobject_cast<LidControlRegistry *>(m_lidControlRegistry);
    if (!reg || m_lidControlRegistryEngineHandle != eng) {
        if (m_lidControlRegistry)
            m_lidControlRegistry->deleteLater();
        reg = new LidControlRegistry(this);
        m_lidControlRegistry = reg;
        m_lidControlRegistryEngineHandle = eng;
        reg->loadFromEngine(eng);
        auto onMutated = [this] { emit dataObjectsChanged(); };
        connect(reg, &LidControlRegistry::providerAdded, this, onMutated);
        connect(reg, &LidControlRegistry::providerAboutToBeRemoved, this, onMutated);
        connect(reg, &LidControlRegistry::providerRenamed, this, onMutated);
        // Parameter edits inside a provider reach neither the add/remove/rename
        // signals above nor any layer signal. Track them at EDIT time, not at
        // the registry's saveToEngine() flush: the comprehensive editors run
        // that flush unconditionally after exec() — including on Cancel — so a
        // flush-time signal would dirty an untouched project and force a full
        // .inp rewrite on the next run.
        connect(reg, &LidControlRegistry::providerParamsChanged, this, &SWMMModelLayer::markEdited);
    }
    return reg;
}

openswmmvis::ui::UserFlagsModel *SWMMModelLayer::ensureUserFlagsModel()
{
    using openswmmvis::ui::UserFlagsModel;
    SWMM_Engine eng = engine();
    if (!eng)
        return nullptr;

    if (!m_userFlagsModel || m_userFlagsModelEngineHandle != eng) {
        if (m_userFlagsModel)
            m_userFlagsModel->deleteLater();
        m_userFlagsModel = new UserFlagsModel(eng, this);
        m_userFlagsModelEngineHandle = eng;
        connect(m_userFlagsModel, &UserFlagsModel::defsChanged, this,
                [this] { emit modelEdited(); });
        connect(m_userFlagsModel, &UserFlagsModel::valueChanged, this,
                [this](const QString &, const QString &, const QString &) { emit modelEdited(); });
    }
    return m_userFlagsModel;
}

namespace
{
/**
 * @param[in] eng Borrowed engine handle passed through.
 * @param[in] name Transect identifier encoded UTF-8 for engine lookup.
 * @return Engine global transect index or negative lookup error; no GUI registry/index validation.
 */
int transectIdx(SWMM_Engine eng, const QString &name)
{
    return swmm_transect_index(eng, name.toUtf8().constData());
}
} // namespace

bool SWMMModelLayer::applyTransectAdd(const QString &name, QString *outError)
{
    if (!m_engine || name.isEmpty()) {
        if (outError)
            *outError = tr("Engine not open or name is empty.");
        return false;
    }
    using openswmmvis::transect::TransectRegistry;
    auto *reg = qobject_cast<TransectRegistry *>(ensureTransectRegistry());
    if (reg && reg->hasName(name)) {
        if (outError)
            *outError = tr("A transect named \"%1\" already exists.").arg(name);
        return false;
    }
    if (swmm_transect_add(m_engine, name.toUtf8().constData()) != SWMM_OK) {
        if (outError)
            *outError = tr("Engine refused transect \"%1\".").arg(name);
        return false;
    }
    if (reg)
        reg->create(name);
    emit transectChanged(name);
    return true;
}

bool SWMMModelLayer::applyTransectRename(const QString &oldName, const QString &newName,
                                         QString *outError)
{
    if (!m_engine || oldName.isEmpty() || newName.isEmpty()) {
        if (outError)
            *outError = tr("Engine not open or name is empty.");
        return false;
    }
    using openswmmvis::transect::TransectRegistry;
    auto *reg = qobject_cast<TransectRegistry *>(ensureTransectRegistry());
    if (reg && reg->hasName(newName) && oldName.compare(newName, Qt::CaseInsensitive) != 0) {
        if (outError)
            *outError = tr("A transect named \"%1\" already exists.").arg(newName);
        return false;
    }
    const int idx = transectIdx(m_engine, oldName);
    if (idx < 0) {
        if (outError)
            *outError = tr("No transect named \"%1\".").arg(oldName);
        return false;
    }
    if (swmm_transect_rename(m_engine, idx, newName.toUtf8().constData()) != SWMM_OK) {
        if (outError)
            *outError = tr("Engine refused rename.");
        return false;
    }
    if (reg) {
        if (auto *p = reg->findByName(oldName))
            reg->rename(p, newName);
    }
    emit transectChanged(QString());
    return true;
}

bool SWMMModelLayer::applyTransectRemove(const QString &name, QString *outError)
{
    if (!m_engine || name.isEmpty()) {
        if (outError)
            *outError = tr("Engine not open or name is empty.");
        return false;
    }
    const int idx = transectIdx(m_engine, name);
    if (idx < 0) {
        if (outError)
            *outError = tr("No transect named \"%1\".").arg(name);
        return false;
    }
    if (swmm_transect_remove(m_engine, idx) != SWMM_OK) {
        if (outError)
            *outError = tr("Engine refused remove.");
        return false;
    }
    using openswmmvis::transect::TransectRegistry;
    if (auto *reg = qobject_cast<TransectRegistry *>(ensureTransectRegistry())) {
        if (auto *p = reg->findByName(name))
            reg->remove(p);
    }
    emit transectChanged(QString());
    return true;
}

bool SWMMModelLayer::applyTransectSetComments(const QString &name, const QString &comments)
{
    if (!m_engine)
        return false;
    const int idx = transectIdx(m_engine, name);
    if (idx < 0)
        return false;
    swmm_transect_set_comments(m_engine, idx, comments.toUtf8().constData());
    using openswmmvis::transect::TransectRegistry;
    if (auto *reg = qobject_cast<TransectRegistry *>(ensureTransectRegistry()))
        if (auto *p = reg->findByName(name))
            p->setComments(comments);
    emit transectChanged(name);
    return true;
}

bool SWMMModelLayer::applyTransectSetRoughness(const QString &name, double nLeft, double nRight,
                                               double nChannel)
{
    if (!m_engine)
        return false;
    const int idx = transectIdx(m_engine, name);
    if (idx < 0)
        return false;
    if (swmm_transect_set_roughness(m_engine, idx, nLeft, nRight, nChannel) != SWMM_OK)
        return false;
    using openswmmvis::transect::TransectRegistry;
    if (auto *reg = qobject_cast<TransectRegistry *>(ensureTransectRegistry()))
        if (auto *p = reg->findByName(name))
            p->setRoughness(nLeft, nRight, nChannel);
    emit transectChanged(name);
    return true;
}

bool SWMMModelLayer::applyTransectSetBankStations(const QString &name, double xLeft, double xRight)
{
    if (!m_engine)
        return false;
    const int idx = transectIdx(m_engine, name);
    if (idx < 0)
        return false;
    if (swmm_transect_set_bank_stations(m_engine, idx, xLeft, xRight) != SWMM_OK)
        return false;
    using openswmmvis::transect::TransectRegistry;
    if (auto *reg = qobject_cast<TransectRegistry *>(ensureTransectRegistry()))
        if (auto *p = reg->findByName(name))
            p->setBankStations(xLeft, xRight);
    emit transectChanged(name);
    return true;
}

bool SWMMModelLayer::applyTransectSetEncroachmentStations(const QString &name, double xLeft,
                                                          double xRight)
{
    if (!m_engine)
        return false;
    const int idx = transectIdx(m_engine, name);
    if (idx < 0)
        return false;
    if (swmm_transect_set_encroachment_stations(m_engine, idx, xLeft, xRight) != SWMM_OK)
        return false;
    using openswmmvis::transect::TransectRegistry;
    if (auto *reg = qobject_cast<TransectRegistry *>(ensureTransectRegistry()))
        if (auto *p = reg->findByName(name))
            p->setEncroachmentStations(xLeft, xRight);
    emit transectChanged(name);
    return true;
}

bool SWMMModelLayer::applyTransectSetModifiers(const QString &name, double stationMul,
                                               double elevOffset, double meander)
{
    if (!m_engine)
        return false;
    const int idx = transectIdx(m_engine, name);
    if (idx < 0)
        return false;
    if (swmm_transect_set_modifiers(m_engine, idx, stationMul, elevOffset, meander) != SWMM_OK)
        return false;
    using openswmmvis::transect::TransectRegistry;
    if (auto *reg = qobject_cast<TransectRegistry *>(ensureTransectRegistry()))
        if (auto *p = reg->findByName(name))
            p->setModifiers(stationMul, elevOffset, meander);
    emit transectChanged(name);
    return true;
}

bool SWMMModelLayer::applyTransectSetStations(const QString &name,
                                              const QVector<QPair<double, double>> &stations)
{
    if (!m_engine)
        return false;
    const int idx = transectIdx(m_engine, name);
    if (idx < 0)
        return false;
    if (swmm_transect_clear_stations(m_engine, idx) != SWMM_OK)
        return false;
    for (const auto &st : stations) {
        if (swmm_transect_add_station(m_engine, idx, st.first, st.second) != SWMM_OK)
            return false;
    }
    using openswmmvis::transect::TransectRegistry;
    using openswmmvis::transect::TransectPoint;
    if (auto *reg = qobject_cast<TransectRegistry *>(ensureTransectRegistry())) {
        if (auto *p = reg->findByName(name)) {
            QVector<TransectPoint> pts;
            pts.reserve(stations.size());
            for (const auto &st : stations)
                pts.push_back({st.first, st.second});
            QString reason;
            p->setAllPoints(std::move(pts), &reason);
        }
    }
    emit transectChanged(name);
    return true;
}

bool SWMMModelLayer::applyLinkInteriorVertices(int linkIdx, const QVector<QPointF> &interiorIn)
{
    if (linkIdx < 0 || linkIdx >= m_links.size())
        return false;

    // Collapse coincident bend points before persisting / caching.
    const QVector<QPointF> interior = EditGeometry::cleanPolyline(interiorIn);

    if (m_engine) {
        // Engine stores interior-only vertices; its get API prepends the
        // from-node coord and appends the to-node coord. See the docblock
        // on swmm_spatial_set_link_vertices.
        QVector<double> vx(interior.size());
        QVector<double> vy(interior.size());
        for (int i = 0; i < interior.size(); ++i) {
            vx[i] = interior[i].x();
            vy[i] = interior[i].y();
        }
        if (swmm_spatial_set_link_vertices(m_engine, linkIdx, vx.constData(), vy.constData(),
                                           interior.size()) != 0)
            return false;
    }

    // Store interior-only vertices (no node endpoint wrapping).
    m_links[linkIdx].vertices = interior;

    // Refresh bbox from the full polyline (uses current node positions).
    if (linkIdx < m_linkBboxes.size()) {
        const QVector<QPointF> full = cachedLinkPolyline(linkIdx);
        if (!full.isEmpty()) {
            double x0 = full.first().x(), x1 = x0;
            double y0 = full.first().y(), y1 = y0;
            for (const QPointF &p : full) {
                if (p.x() < x0)
                    x0 = p.x();
                else if (p.x() > x1)
                    x1 = p.x();
                if (p.y() < y0)
                    y0 = p.y();
                else if (p.y() > y1)
                    y1 = p.y();
            }
            m_linkBboxes[linkIdx] = MapExtent(x0, y0, x1, y1);
        }
    }
    refreshSceneCoordsForLink(linkIdx);

    m_needsRebuild = true;
    emit repaintRequested();
    // Interior vertices are [VERTICES] data — dirty even though the element
    // set is unchanged.
    emit modelEdited();
    return true;
}

bool SWMMModelLayer::applySubcatchVertices(int idx, const QVector<QPointF> &verticesIn)
{
    if (idx < 0 || idx >= m_catchments.size() || verticesIn.isEmpty())
        return false;

    // Collapse coincident vertices and drop a redundant closing point.
    const QVector<QPointF> vertices = cleanSubcatchmentVertices(verticesIn);
    if (vertices.isEmpty())
        return false;

    if (m_engine) {
        QVector<double> vx(vertices.size()), vy(vertices.size());
        for (int i = 0; i < vertices.size(); ++i) {
            vx[i] = vertices[i].x();
            vy[i] = vertices[i].y();
        }
        if (swmm_spatial_set_subcatch_polygon(m_engine, idx, vx.constData(), vy.constData(),
                                              vertices.size()) != 0)
            return false;

        double cx = 0.0, cy = 0.0;
        for (const QPointF &p : vertices) {
            cx += p.x();
            cy += p.y();
        }
        cx /= vertices.size();
        cy /= vertices.size();
        swmm_spatial_set_subcatch_coord(m_engine, idx, cx, cy);
    }

    m_catchments[idx].vertices = vertices;

    // Refresh layer-CRS bbox (used by subcatchmentsInRect).
    if (idx < m_catchBboxes.size() && !vertices.isEmpty()) {
        double x0 = vertices.first().x(), x1 = x0;
        double y0 = vertices.first().y(), y1 = y0;
        for (const QPointF &p : vertices) {
            if (p.x() < x0)
                x0 = p.x();
            else if (p.x() > x1)
                x1 = p.x();
            if (p.y() < y0)
                y0 = p.y();
            else if (p.y() > y1)
                y1 = p.y();
        }
        m_catchBboxes[idx] = MapExtent(x0, y0, x1, y1);
    }

    // Rebuild the scene-space coordinate cache for this catchment so
    // SWMMLayerItem::paint() draws the polygon at the new position.
    refreshSceneCoordsForSubcatch(idx);

    m_needsRebuild = true;
    recomputeExtentFromCaches(); // keep cached model extent in sync (mesh/zoom gates read it)
    emit repaintRequested();
    // [Polygons] data — dirty even though the element set is unchanged.
    emit modelEdited();
    return true;
}

// ---------------------------------------------------------------------------
// Private helpers
// ---------------------------------------------------------------------------

void SWMMModelLayer::buildGeometryCache()
{
    // Phase-0 sub-phase profiling (opt-in via openswmm.load.model).
    QElapsedTimer geomTimer;
    geomTimer.start();

    // Also refresh the per-category index buckets used by the virtualized
    // Object Browser tree model. These are cheap (O(N) once, indexing into
    // already-cached SoA) and must stay coherent with m_nodes / m_links /
    // m_catchments / m_gages any time those are repopulated.
    rebuildCategoryIndex();
    const qint64 gCat = geomTimer.elapsed();

    // Per-feature bbox caches for linksInRect / subcatchmentsInRect.
    // Computed once here so the rubber-band tool can iterate the
    // arrays in O(N) with constant work, instead of the previous
    // O(N²) name→index linear scan + per-link vertex bbox compute on
    // every iteration.
    auto bboxOf = [](const QVector<QPointF> &pts) {
        if (pts.isEmpty())
            return MapExtent(
                std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN(),
                std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN());
        double x0 = pts.first().x(), x1 = x0;
        double y0 = pts.first().y(), y1 = y0;
        for (const QPointF &p : pts) {
            if (p.x() < x0)
                x0 = p.x();
            else if (p.x() > x1)
                x1 = p.x();
            if (p.y() < y0)
                y0 = p.y();
            else if (p.y() > y1)
                y1 = p.y();
        }
        return MapExtent(x0, y0, x1, y1);
    };
    m_linkBboxes.clear();
    m_linkBboxes.reserve(m_links.size());
    for (int i = 0; i < m_links.size(); ++i)
        m_linkBboxes.append(bboxOf(cachedLinkPolyline(i)));

    m_catchBboxes.clear();
    m_catchBboxes.reserve(m_catchments.size());
    for (const CatchGeom &c : m_catchments)
        m_catchBboxes.append(bboxOf(c.vertices));

    // Compute the layer's full geometric extent from EVERY drawn element so
    // Zoom-to-Extent fits the entire model on screen, not just the network
    // backbone. Previously this missed subcatchment polygons (which routinely
    // extend well outside the conduit network) and rain gages, causing the
    // canvas to crop them at the edges.
    //
    // NO early-out on an empty model. There used to be one here, and it
    // skipped the three cache rebuilds at the bottom of this function as
    // well as the extent — so deleting EVERY object (select-all + Delete)
    // left m_linkSceneFlat / m_linkVertexOffset / m_linkVertexCount holding
    // the previous model, breaking their documented `size == m_links.size()`
    // invariant. SWMMLayerQSGRenderer walks m_linkVertexCount rather than
    // m_links, so every deleted link kept drawing while the object browser
    // (fed by rebuildCategoryIndex() above) correctly showed them gone.
    // The sweep below is empty-safe: with no geometry the bounds stay
    // inverted and setExtent() is never reached, exactly as before.
    double xMin = std::numeric_limits<double>::max();
    double yMin = std::numeric_limits<double>::max();
    double xMax = std::numeric_limits<double>::lowest();
    double yMax = std::numeric_limits<double>::lowest();

    auto expand = [&](double x, double y) {
        xMin = std::min(xMin, x);
        yMin = std::min(yMin, y);
        xMax = std::max(xMax, x);
        yMax = std::max(yMax, y);
    };

    for (const NodeGeom &n : m_nodes)
        expand(n.x, n.y);

    for (const LinkGeom &l : m_links)
        for (const QPointF &v : l.vertices)
            expand(v.x(), v.y());

    // Subcatchment polygons can extend far beyond the network and were the
    // primary cause of the Zoom-to-Extent height truncation.
    for (const CatchGeom &c : m_catchments)
        for (const QPointF &v : c.vertices)
            expand(v.x(), v.y());

    // Rain gages too — they often sit outside the catchment area.
    for (const NodeGeom &g : m_gages)
        expand(g.x, g.y);

    if (xMin <= xMax && yMin <= yMax)
        setExtent(MapExtent(xMin, yMin, xMax, yMax));

    const qint64 gBbox = geomTimer.elapsed(); // bboxes + extent sweep
    rebuildKdTrees();
    const qint64 gKd = geomTimer.elapsed();
    rebuildSceneCoords();
    const qint64 gScene = geomTimer.elapsed();
    rebuildFlagArrays(); // After SoAs + m_nameToSoa are stable.
    const qint64 gFlags = geomTimer.elapsed();

    qCInfo(lcLoadModel).noquote() << QStringLiteral(
                                         "geometry_cache (ms): category_index=%1 bboxes+extent=%2 "
                                         "kdtrees=%3 scene_coords=%4 flag_arrays=%5 total=%6")
                                         .arg(gCat)
                                         .arg(gBbox - gCat)
                                         .arg(gKd - gBbox)
                                         .arg(gScene - gKd)
                                         .arg(gFlags - gScene)
                                         .arg(gFlags);
}

// ---------------------------------------------------------------------------
// Scene-coordinate cache + spatial index
// ---------------------------------------------------------------------------

void SWMMModelLayer::LinkSpatialGrid::rebuild(const QVector<QRectF> &bboxes)
{
    clear();
    if (bboxes.isEmpty())
        return;

    // Total extent = union of all valid bboxes; collect diagonals for the
    // cell-size heuristic. Skip only !isValid() (negative-extent) rects —
    // zero-extent rects (a degenerate point/line for, e.g., an
    // axis-aligned orifice between two nodes that share an x or y) are
    // legitimate links that still need to render. The median-diagonal
    // heuristic uses only non-zero diagonals so degenerates don't drag
    // the cell size to zero.
    bool seeded = false;
    QRectF fullExtent;
    QVector<double> diagonals;
    QVector<double> cxs, cys;
    diagonals.reserve(bboxes.size());
    cxs.reserve(bboxes.size());
    cys.reserve(bboxes.size());
    for (const QRectF &b : bboxes) {
        if (!b.isValid())
            continue;
        if (!seeded) {
            fullExtent = b;
            seeded = true;
        } else {
            fullExtent = fullExtent.united(b);
        }
        const double diag = std::hypot(b.width(), b.height());
        if (diag > 0.0)
            diagonals.append(diag);
        cxs.append(b.center().x());
        cys.append(b.center().y());
    }
    if (!seeded || diagonals.isEmpty())
        return;

    // Size the grid from a ROBUST extent, not the raw union. A handful of
    // corrupt coordinates is enough to destroy the index otherwise: West
    // Whiteland's 2024 model has 10 junctions sitting ~40,000,000 units off,
    // which stretches the union to 23.8M x 70.3M around a network that really
    // spans 27,000 x 22,000. Cell size then scales up to satisfy the 1024^2
    // cap, the whole network lands in ONE cell, and every query degenerates
    // to a linear scan -- the "takes forever" behavior on that file.
    //
    // Tukey fences on the bbox centers, with a deliberately generous
    // multiplier: for a well-formed model the fence is wider than the data,
    // so the extent is exactly the union and nothing changes. Percentile
    // clipping was rejected -- 10 bad rows out of 281,902 is 0.0035%, far
    // below any percentile coarse enough to be safe, so a 0.5% clip would
    // have thrown away 1,405 legitimate links.
    auto fence = [](QVector<double> &v, double &lo, double &hi) {
        const int n = v.size();
        const int q1i = n / 4, q3i = (3 * n) / 4;
        std::nth_element(v.begin(), v.begin() + q1i, v.end());
        const double q1 = v[q1i];
        std::nth_element(v.begin(), v.begin() + q3i, v.end());
        const double q3 = v[q3i];
        const double iqr = q3 - q1;
        if (!(iqr > 0.0)) {
            lo = -std::numeric_limits<double>::infinity();
            hi = std::numeric_limits<double>::infinity();
            return;
        }
        constexpr double kFence = 10.0;
        lo = q1 - kFence * iqr;
        hi = q3 + kFence * iqr;
    };
    double xlo, xhi, ylo, yhi;
    fence(cxs, xlo, xhi);
    fence(cys, ylo, yhi);

    bool robustSeeded = false;
    for (const QRectF &b : bboxes) {
        if (!b.isValid())
            continue;
        const QPointF c = b.center();
        if (c.x() < xlo || c.x() > xhi || c.y() < ylo || c.y() > yhi)
            continue;
        if (!robustSeeded) {
            extent = b;
            robustSeeded = true;
        } else {
            extent = extent.united(b);
        }
    }
    // Degenerate fence (everything excluded) — fall back to the raw union.
    if (!robustSeeded || extent.isEmpty())
        extent = fullExtent;

    // Cell size: 16x the median link-bbox diagonal. The grid stays small
    // (typically ~100x100) for SWMM-style networks where most links are
    // short, while still letting outliers (long trunks) span only a few
    // cells. Outliers are inserted into every cell they touch — no
    // clipping, no false negatives. Hard cap at 1024x1024 to keep the
    // worst-case grid memory footprint bounded for any model size.
    std::nth_element(diagonals.begin(), diagonals.begin() + diagonals.size() / 2, diagonals.end());
    const double median = diagonals[diagonals.size() / 2];
    double cellSize = std::max(median * 16.0, 1e-6);

    // Occupancy guard. median*16 is link-size aware, which is what keeps a
    // long trunk from spanning hundreds of cells, but it says nothing about
    // how many links land in a cell. On a dense network that leaves hundreds
    // of links per cell and a query barely narrows anything. Shrink toward an
    // average occupancy of kTargetPerCell, never below the median link size
    // (going finer just multiplies the per-link cell spans).
    constexpr double kTargetPerCell = 16.0;
    const double area = extent.width() * extent.height();
    if (area > 0.0 && !diagonals.isEmpty()) {
        const double target = std::sqrt(area * kTargetPerCell / double(diagonals.size()));
        if (target > 0.0 && target < cellSize)
            cellSize = std::max(target, median);
    }

    cellW = cellSize;
    cellH = cellSize;
    cols = std::max(1, int(std::ceil(extent.width() / cellW)));
    rows = std::max(1, int(std::ceil(extent.height() / cellH)));
    if (qint64(cols) * rows > qint64(1024) * 1024) {
        const double scale = std::sqrt(double(cols) * rows / (1024.0 * 1024.0));
        cellW *= scale;
        cellH *= scale;
        cols = std::max(1, int(std::ceil(extent.width() / cellW)));
        rows = std::max(1, int(std::ceil(extent.height() / cellH)));
    }
    cells.resize(cols * rows);

    for (int i = 0; i < bboxes.size(); ++i) {
        const QRectF &b = bboxes[i];
        if (!b.isValid())
            continue;
        const int cx0 =
            std::clamp(int(std::floor((b.left() - extent.left()) / cellW)), 0, cols - 1);
        const int cx1 =
            std::clamp(int(std::floor((b.right() - extent.left()) / cellW)), 0, cols - 1);
        const int cy0 = std::clamp(int(std::floor((b.top() - extent.top()) / cellH)), 0, rows - 1);
        const int cy1 =
            std::clamp(int(std::floor((b.bottom() - extent.top()) / cellH)), 0, rows - 1);
        for (int cy = cy0; cy <= cy1; ++cy)
            for (int cx = cx0; cx <= cx1; ++cx)
                cells[cy * cols + cx].append(i);
    }
}

QVector<int> SWMMModelLayer::LinkSpatialGrid::query(const QRectF &rect) const
{
    QVector<int> out;
    if (cells.isEmpty() || !rect.isValid() || rect.isEmpty())
        return out;

    // Clamp rather than intersect-and-bail. rebuild() sizes the grid from a
    // robust extent and clamps out-of-range links into the edge cells, so a
    // query outside that extent must still look at those cells — otherwise
    // the very links that were clamped there (the corrupt-coordinate ones)
    // become invisible and unhittable. Over-inclusion is safe: every caller
    // does its own precise test on what comes back.
    const QRectF q = rect;

    const int cx0 = std::clamp(int(std::floor((q.left() - extent.left()) / cellW)), 0, cols - 1);
    const int cx1 = std::clamp(int(std::floor((q.right() - extent.left()) / cellW)), 0, cols - 1);
    const int cy0 = std::clamp(int(std::floor((q.top() - extent.top()) / cellH)), 0, rows - 1);
    const int cy1 = std::clamp(int(std::floor((q.bottom() - extent.top()) / cellH)), 0, rows - 1);

    // De-dup: a long link spanning multiple cells appears in each, but
    // paint must hit it once. Keyed off the SoA index space, which is
    // bounded by the grid's largest stored entry.
    int maxIdx = -1;
    for (int cy = cy0; cy <= cy1; ++cy)
        for (int cx = cx0; cx <= cx1; ++cx)
            for (int idx : cells[cy * cols + cx])
                if (idx > maxIdx)
                    maxIdx = idx;
    if (maxIdx < 0)
        return out;

    QVector<bool> seen(maxIdx + 1, false);
    out.reserve(64);
    for (int cy = cy0; cy <= cy1; ++cy)
        for (int cx = cx0; cx <= cx1; ++cx)
            for (int idx : cells[cy * cols + cx])
                if (!seen[idx]) {
                    seen[idx] = true;
                    out.append(idx);
                }
    return out;
}

void SWMMModelLayer::rebuildFlagArrays()
{
    // Resize and zero in one shot. assign() handles both.
    m_nodeSelectedFlag.assign(m_nodes.size(), 0);
    m_linkSelectedFlag.assign(m_links.size(), 0);
    m_catchSelectedFlag.assign(m_catchments.size(), 0);
    m_gageSelectedFlag.assign(m_gages.size(), 0);
    m_nodeHiddenFlag.assign(m_nodes.size(), 0);
    m_linkHiddenFlag.assign(m_links.size(), 0);
    m_catchHiddenFlag.assign(m_catchments.size(), 0);
    m_gageHiddenFlag.assign(m_gages.size(), 0);

    if (m_selectedNames.isEmpty() && m_hiddenObjects.isEmpty())
        return;

    // SWMM object names are per-type namespaces — a node, link, subcatchment
    // and rain gage may legally share one name (and generated models often
    // pair every subcatchment with a same-named gage). Resolving through the
    // single-keyed m_nameToSoa flagged only the hash winner: gages shadowed
    // same-named subcatchments (inserted later) and nodes shadow same-named
    // links (explicit preference), so selecting a subcatchment highlighted
    // its gage glyph at the centroid instead of the polygon. Resolve against
    // EVERY kind instead; the zeroing assign()s above already make this
    // function O(N), and the per-element set lookup keeps that bound.
    // Both selection and hidden state are typed: a name's mask says WHICH
    // kinds the state applies to, so selecting or hiding rain gage "S1"
    // doesn't touch subcatchment "S1". Hidden membership without a mask
    // entry is legacy state — treat as all kinds hidden.
    const auto selBits = [this](const QString &n) -> quint8 {
        return m_selectedKindMask.value(n, 0);
    };
    const auto hiddenBits = [this](const QString &n) -> quint8 {
        const auto it = m_hiddenKindMask.constFind(n);
        if (it != m_hiddenKindMask.constEnd())
            return it.value();
        return m_hiddenObjects.contains(n) ? kKindAll : quint8(0);
    };

    for (int i = 0; i < m_nodes.size(); ++i) {
        const QString &n = m_nodes[i].name;
        if (selBits(n) & kKindNode)
            m_nodeSelectedFlag[i] = 1;
        if (hiddenBits(n) & kKindNode)
            m_nodeHiddenFlag[i] = 1;
    }
    for (int i = 0; i < m_links.size(); ++i) {
        const QString &n = m_links[i].name;
        if (selBits(n) & kKindLink)
            m_linkSelectedFlag[i] = 1;
        if (hiddenBits(n) & kKindLink)
            m_linkHiddenFlag[i] = 1;
    }
    for (int i = 0; i < m_catchments.size(); ++i) {
        const QString &n = m_catchments[i].name;
        if (selBits(n) & kKindCatch)
            m_catchSelectedFlag[i] = 1;
        if (hiddenBits(n) & kKindCatch)
            m_catchHiddenFlag[i] = 1;
    }
    for (int i = 0; i < m_gages.size(); ++i) {
        const QString &n = m_gages[i].name;
        if (selBits(n) & kKindGage)
            m_gageSelectedFlag[i] = 1;
        if (hiddenBits(n) & kKindGage)
            m_gageHiddenFlag[i] = 1;
    }
}

void SWMMModelLayer::forgetStaleObjectState(const QString &name, quint8 kindBit)
{
    // Hidden: typed mask bit; membership without a mask entry is legacy
    // "all kinds hidden" state (same convention as setObjectVisibleAt).
    auto it = m_hiddenKindMask.find(name);
    if (it == m_hiddenKindMask.end() && m_hiddenObjects.contains(name))
        it = m_hiddenKindMask.insert(name, kKindAll);
    if (it != m_hiddenKindMask.end()) {
        it.value() &= ~kindBit;
        // The sidecar restore marks every kind hidden for a name; a bit that
        // names no live object of its kind is the same dead state and would
        // otherwise be written back out on the next save, forever.
        quint8 live = 0;
        if (m_nodeByName.contains(name))
            live |= kKindNode;
        if (m_linkByName.contains(name))
            live |= kKindLink;
        if (m_catchByName.contains(name))
            live |= kKindCatch;
        if (m_gageByName.contains(name))
            live |= kKindGage;
        it.value() &= live;
        if (it.value() == 0) {
            m_hiddenKindMask.erase(it);
            m_hiddenObjects.remove(name);
        }
    }

    // Selected: strip the kind from any element carrying the name and
    // re-derive the mirrors setSelectedElements() maintains.
    if (m_selectedKindMask.value(name, 0) & kindBit) {
        QVector<SelectedElement> keep;
        keep.reserve(m_selectedElements.size());
        for (SelectedElement e : m_selectedElements) {
            if (e.name == name) {
                e.kinds &= ~kindBit;
                if (e.kinds == 0)
                    continue;
            }
            keep.append(e);
        }
        m_selectedElements = keep;
        m_selectedNames.clear();
        m_selectedKindMask.clear();
        for (const SelectedElement &e : m_selectedElements) {
            quint8 &m = m_selectedKindMask[e.name];
            if (m == 0)
                m_selectedNames.append(e.name);
            m |= e.kinds;
        }
    }
}

void SWMMModelLayer::rebuildSceneCoords()
{
    // Transform every SoA point through m_transform once and apply the
    // scene Y-flip up front, so SWMMLayerItem::paint can hand the cached
    // QPointF straight to QPainter without per-frame math. This is the
    // hot path on big-model paints (121k links × N vertices each).
    // Batched reprojection: gather into flat arrays, one OGR call per 64k
    // points (CRSReproject::transformPointsInPlace), scatter back with the
    // scene Y-flip. The old code called Transform(1, &x, &y) PER POINT — about
    // 1.5M individual PROJ calls on a 100k-node / 280k-link model, which was
    // the bulk of the geometry-cache stage. Failure semantics are preserved by
    // the helper (an unprojectable point keeps its input value).
    auto projectAll = [this](std::vector<double> &xs, std::vector<double> &ys) {
        CRSReproject::transformPointsInPlace(m_transform, xs.data(), ys.data(), int(xs.size()));
    };

    std::vector<double> bx, by; // reused scratch across all four passes

    m_nodeScenePts.resize(m_nodes.size());
    bx.resize(m_nodes.size());
    by.resize(m_nodes.size());
    for (int i = 0; i < m_nodes.size(); ++i) {
        bx[i] = m_nodes[i].x;
        by[i] = m_nodes[i].y;
    }
    projectAll(bx, by);
    for (int i = 0; i < m_nodes.size(); ++i)
        m_nodeScenePts[i] = QPointF(bx[i], -by[i]); // matches toScene() in swmmlayeritem.cpp

    // Storage footprints: one batched projection over every footprint vertex.
    bx.clear();
    by.clear();
    for (const NodeGeom &n : std::as_const(m_nodes))
        for (const QPointF &v : n.footprint) {
            bx.push_back(v.x());
            by.push_back(v.y());
        }
    projectAll(bx, by);
    for (size_t i = 0, rd = 0; i < size_t(m_nodes.size()); ++i) {
        const int nv = int(std::as_const(m_nodes)[qsizetype(i)].footprint.size());
        if (nv == 0 && std::as_const(m_nodes)[qsizetype(i)].footprintScene.isEmpty())
            continue;
        QVector<QPointF> &scene = m_nodes[qsizetype(i)].footprintScene;
        scene.resize(nv);
        for (int v = 0; v < nv; ++v, ++rd)
            scene[v] = QPointF(bx[rd], -by[rd]);
    }

    m_gageScenePts.resize(m_gages.size());
    bx.resize(m_gages.size());
    by.resize(m_gages.size());
    for (int i = 0; i < m_gages.size(); ++i) {
        bx[i] = m_gages[i].x;
        by[i] = m_gages[i].y;
    }
    projectAll(bx, by);
    for (int i = 0; i < m_gages.size(); ++i)
        m_gageScenePts[i] = QPointF(bx[i], -by[i]);

    // Pack every link's vertices into one big float buffer. Pre-pass to
    // compute total vertex count + offsets so a single resize covers
    // all links — no incremental reallocation as we go.
    // Use cachedLinkPolyline() so each link's full path (from-node →
    // interior... → to-node) is stored.
    m_linkVertexOffset.assign(m_links.size(), 0);
    m_linkVertexCount.assign(m_links.size(), 0);
    uint32_t totalVerts = 0;
    {
        // Offsets are pure arithmetic — the polyline is from-node + interior
        // bends + to-node — so the old counting pre-pass, which materialized a
        // fresh QVector<QPointF> per link via cachedLinkPolyline() just to read
        // its size(), is not needed. On a 280k-link model that alone was 280k
        // throwaway heap allocations before any projection happened.
        const int nNodes = m_nodes.size();
        for (int i = 0; i < m_links.size(); ++i) {
            const LinkGeom &lg = m_links[i];
            const bool fromOk = (lg.fromNodeIdx >= 0 && lg.fromNodeIdx < nNodes);
            const bool toOk = (lg.toNodeIdx >= 0 && lg.toNodeIdx < nNodes);
            const uint32_t n = uint32_t(lg.vertices.size()) + (fromOk ? 1u : 0u) + (toOk ? 1u : 0u);
            m_linkVertexOffset[i] = totalVerts;
            m_linkVertexCount[i] = n;
            totalVerts += n;
        }
    }
    m_linkSceneFlat.assign(size_t(totalVerts) * 2, 0.0);
    m_linkSceneBBoxes.resize(m_links.size());
    {
        // Gather every link vertex, project the whole set in batches, then
        // scatter into the flat buffer and derive bboxes. Replaces
        // refreshSceneCoordsForLink() per link, which transformed one point at
        // a time — the single largest source of PROJ calls in this function.
        const int nNodes = m_nodes.size();
        bx.resize(totalVerts);
        by.resize(totalVerts);
        size_t w = 0;
        for (int i = 0; i < m_links.size(); ++i) {
            const LinkGeom &lg = m_links[i];
            if (lg.fromNodeIdx >= 0 && lg.fromNodeIdx < nNodes) {
                bx[w] = m_nodes[lg.fromNodeIdx].x;
                by[w] = m_nodes[lg.fromNodeIdx].y;
                ++w;
            }
            for (const QPointF &v : lg.vertices) {
                bx[w] = v.x();
                by[w] = v.y();
                ++w;
            }
            if (lg.toNodeIdx >= 0 && lg.toNodeIdx < nNodes) {
                bx[w] = m_nodes[lg.toNodeIdx].x;
                by[w] = m_nodes[lg.toNodeIdx].y;
                ++w;
            }
        }

        projectAll(bx, by);

        for (int i = 0; i < m_links.size(); ++i) {
            const uint32_t off = m_linkVertexOffset[i];
            const uint32_t n = m_linkVertexCount[i];
            QRectF bbox;
            for (uint32_t v = 0; v < n; ++v) {
                const double sx = bx[off + v];
                const double sy = -by[off + v];
                m_linkSceneFlat[size_t(off + v) * 2 + 0] = sx;
                m_linkSceneFlat[size_t(off + v) * 2 + 1] = sy;
                const QPointF p(sx, sy);
                if (v == 0)
                    bbox = QRectF(p, QSizeF(0, 0));
                else {
                    if (p.x() < bbox.left())
                        bbox.setLeft(p.x());
                    if (p.x() > bbox.right())
                        bbox.setRight(p.x());
                    if (p.y() < bbox.top())
                        bbox.setTop(p.y());
                    if (p.y() > bbox.bottom())
                        bbox.setBottom(p.y());
                }
            }
            // Axis-aligned 2-point links (orifices/weirs whose from/to nodes
            // share an x or y) collapse to a zero-extent rect; QRectF::isEmpty()
            // then trips the spatial-grid skip and the link disappears from the
            // map. Same sub-pixel inflation refreshSceneCoordsForLink applies —
            // it must stay in BOTH paths.
            if (bbox.width() == 0.0)
                bbox.adjust(-1e-3, 0.0, 1e-3, 0.0);
            if (bbox.height() == 0.0)
                bbox.adjust(0.0, -1e-3, 0.0, 1e-3);
            m_linkSceneBBoxes[i] = bbox;
        }
    }

    m_catchScenePts.resize(m_catchments.size());
    m_catchSceneBBoxes.resize(m_catchments.size());
    {
        // One gather across EVERY catchment ring, one batched projection, then
        // one scatter — rather than a projection call per polygon vertex.
        size_t total = 0;
        for (const CatchGeom &c : m_catchments)
            total += size_t(c.vertices.size());
        bx.resize(total);
        by.resize(total);
        size_t w = 0;
        for (const CatchGeom &c : m_catchments)
            for (const QPointF &v : c.vertices) {
                bx[w] = v.x();
                by[w] = v.y();
                ++w;
            }

        projectAll(bx, by);

        size_t rd = 0;
        for (int i = 0; i < m_catchments.size(); ++i) {
            const int nv = m_catchments[i].vertices.size();
            QVector<QPointF> sp;
            sp.reserve(nv);
            QRectF bbox;
            for (int v = 0; v < nv; ++v, ++rd) {
                const QPointF p(bx[rd], -by[rd]);
                sp.append(p);
                if (v == 0)
                    bbox = QRectF(p, QSizeF(0, 0));
                else {
                    if (p.x() < bbox.left())
                        bbox.setLeft(p.x());
                    if (p.x() > bbox.right())
                        bbox.setRight(p.x());
                    if (p.y() < bbox.top())
                        bbox.setTop(p.y());
                    if (p.y() > bbox.bottom())
                        bbox.setBottom(p.y());
                }
            }
            m_catchScenePts[i] = std::move(sp);
            m_catchSceneBBoxes[i] = bbox;
        }
    }

    // Rebuild the link spatial grid from the freshly-computed bboxes.
    // Paint queries this directly — see SWMMLayerItem::paint().
    QElapsedTimer gt;
    gt.start();
    m_linkGrid.rebuild(m_linkSceneBBoxes);
    qCDebug(lcLoadModel).noquote()
        << "[LinkSpatialGrid::rebuild] links=" << m_links.size() << " cols=" << m_linkGrid.cols
        << " rows=" << m_linkGrid.rows << " elapsed_ms=" << gt.elapsed();

    rebuildCatchOutletLines();
}

void SWMMModelLayer::setRoofOutletEnds(const QHash<QString, QVector<QPointF>> &ends)
{
    if (ends == m_roofOutletEnds)
        return;
    m_roofOutletEnds = ends;
    if (m_catchScenePts.size() != m_catchments.size() || m_nodeScenePts.size() != m_nodes.size())
        return; // The scene is being rebuilt; that draws the new lines.
    rebuildCatchOutletLines();
    emit repaintRequested();
}

void SWMMModelLayer::rebuildCatchOutletLines()
{
    // Build subcatchment outlet lines: polygon centroid → outlet node or subcatchment.
    // Centroid is used as a practical pole-of-inaccessibility approximation; SWMM
    // subcatchment polygons are typically convex or gently irregular so the centroid
    // reliably sits well inside the polygon.
    m_catchOutletLines.clear();
    if (!m_engine || m_catchments.isEmpty())
        return;

    // Pre-compute scene-space centroids for all catchments.
    QVector<QPointF> centroids(m_catchments.size());
    for (int i = 0; i < m_catchments.size(); ++i) {
        const auto &pts = m_catchScenePts[i];
        if (pts.isEmpty())
            continue;
        QPointF c(0.0, 0.0);
        for (const QPointF &p : pts) {
            c.rx() += p.x();
            c.ry() += p.y();
        }
        centroids[i] = c / double(pts.size());
    }

    m_catchOutletLines.reserve(m_catchments.size());
    for (int i = 0; i < m_catchments.size(); ++i) {
        if (m_catchScenePts[i].isEmpty())
            continue;

        // Try outlet node first.
        int nodeIdx = -1;
        if (swmm_subcatch_get_outlet(m_engine, i, &nodeIdx) == 0 && nodeIdx >= 0 &&
            nodeIdx < m_nodes.size()) {
            m_catchOutletLines.append({QLineF(centroids[i], m_nodeScenePts[nodeIdx]), i});
            continue;
        }

        // Fall back to outlet subcatchment.
        int scIdx = -1;
        if (swmm_subcatch_get_outlet_subcatch(m_engine, i, &scIdx) == 0 && scIdx >= 0 &&
            scIdx < m_catchments.size() && scIdx != i && !m_catchScenePts[scIdx].isEmpty()) {
            m_catchOutletLines.append({QLineF(centroids[i], centroids[scIdx]), i});
            continue;
        }
        for (const QPointF &end : m_roofOutletEnds.value(m_catchments[i].name))
            m_catchOutletLines.append({QLineF(centroids[i], end), i});
    }
    ++m_geomRevision;
}

void SWMMModelLayer::refreshSceneCoordsForNode(int nodeIdx)
{
    if (nodeIdx < 0 || nodeIdx >= m_nodes.size())
        return;
    if (m_nodeScenePts.size() != m_nodes.size())
        m_nodeScenePts.resize(m_nodes.size());
    double x = m_nodes[nodeIdx].x, y = m_nodes[nodeIdx].y;
    if (m_transform)
        m_transform->Transform(1, &x, &y);
    m_nodeScenePts[nodeIdx] = QPointF(x, -y);

    // The footprint takes the same projection; it does not follow the node's moves.
    NodeGeom &node = m_nodes[nodeIdx];
    std::vector<double> fx, fy;
    for (const QPointF &v : node.footprint) {
        fx.push_back(v.x());
        fy.push_back(v.y());
    }
    CRSReproject::transformPointsInPlace(m_transform, fx.data(), fy.data(), int(fx.size()));
    node.footprintScene.resize(node.footprint.size());
    for (int v = 0; v < node.footprintScene.size(); ++v)
        node.footprintScene[v] = QPointF(fx[size_t(v)], -fy[size_t(v)]);
}

void SWMMModelLayer::refreshSceneCoordsForLink(int linkIdx)
{
    if (linkIdx < 0 || linkIdx >= m_links.size())
        return;
    if (m_linkSceneBBoxes.size() != m_links.size())
        m_linkSceneBBoxes.resize(m_links.size());

    const QVector<QPointF> verts = cachedLinkPolyline(linkIdx);
    const uint32_t n = uint32_t(verts.size());

    // If our flat layout is fresh enough to hold this link in place
    // (vertex count unchanged, parallel arrays sized correctly), do an
    // in-place rewrite of the link's slice. Otherwise fall back to a
    // full rebuild — vertex-count changes shift every downstream
    // offset, and editing a single link via this path during a drag
    // preview is rare enough that the full rebuild is acceptable.
    const bool layoutFresh =
        size_t(linkIdx) < m_linkVertexOffset.size() && size_t(linkIdx) < m_linkVertexCount.size() &&
        m_linkVertexCount[linkIdx] == n &&
        size_t((m_linkVertexOffset[linkIdx] + n) * 2) <= m_linkSceneFlat.size();
    if (!layoutFresh) {
        rebuildSceneCoords();
        return;
    }

    const uint32_t off = m_linkVertexOffset[linkIdx];
    QRectF bbox;
    for (uint32_t v = 0; v < n; ++v) {
        double x = verts[v].x(), y = verts[v].y();
        if (m_transform)
            m_transform->Transform(1, &x, &y);
        const double sx = x, sy = -y;
        m_linkSceneFlat[size_t(off + v) * 2 + 0] = sx;
        m_linkSceneFlat[size_t(off + v) * 2 + 1] = sy;
        const QPointF p(sx, sy);
        if (v == 0)
            bbox = QRectF(p, QSizeF(0, 0));
        else {
            if (p.x() < bbox.left())
                bbox.setLeft(p.x());
            if (p.x() > bbox.right())
                bbox.setRight(p.x());
            if (p.y() < bbox.top())
                bbox.setTop(p.y());
            if (p.y() > bbox.bottom())
                bbox.setBottom(p.y());
        }
    }
    // Axis-aligned 2-point links (common for orifices/weirs whose
    // from/to nodes share an x or y) collapse to a zero-extent rect.
    // QRectF::isEmpty() then trips the spatial-grid skip below and the
    // link disappears from the map. Inflate the rect by a sub-pixel
    // epsilon so it stays non-empty without affecting hit-testing.
    if (bbox.width() == 0.0)
        bbox.adjust(-1e-3, 0.0, 1e-3, 0.0);
    if (bbox.height() == 0.0)
        bbox.adjust(0.0, -1e-3, 0.0, 1e-3);
    m_linkSceneBBoxes[linkIdx] = bbox;
}

bool SWMMModelLayer::applySubcatchArea(int idx, double areaInModelUnits)
{
    if (!m_engine || idx < 0 || idx >= m_catchments.size())
        return false;
    if (swmm_subcatch_set_area(m_engine, idx, areaInModelUnits) != 0)
        return false;
    emit attributeChanged(m_catchments[idx].name);
    return true;
}

void SWMMModelLayer::refreshSceneCoordsForSubcatch(int catchIdx)
{
    if (catchIdx < 0 || catchIdx >= m_catchments.size())
        return;
    if (m_catchScenePts.size() != m_catchments.size())
        m_catchScenePts.resize(m_catchments.size());
    if (m_catchSceneBBoxes.size() != m_catchments.size())
        m_catchSceneBBoxes.resize(m_catchments.size());

    // Rebuild scene-space polygon points.
    const auto &verts = m_catchments[catchIdx].vertices;
    QVector<QPointF> sp;
    sp.reserve(verts.size());
    QRectF bbox;
    for (int v = 0; v < verts.size(); ++v) {
        double x = verts[v].x(), y = verts[v].y();
        if (m_transform)
            m_transform->Transform(1, &x, &y);
        const QPointF p(x, -y);
        sp.append(p);
        if (v == 0)
            bbox = QRectF(p, QSizeF(0, 0));
        else {
            if (p.x() < bbox.left())
                bbox.setLeft(p.x());
            if (p.x() > bbox.right())
                bbox.setRight(p.x());
            if (p.y() < bbox.top())
                bbox.setTop(p.y());
            if (p.y() > bbox.bottom())
                bbox.setBottom(p.y());
        }
    }
    m_catchScenePts[catchIdx] = sp; // keep a copy — centroid loop below reads it
    m_catchSceneBBoxes[catchIdx] = bbox;

    // Recompute the centroid (average of scene-space polygon vertices).
    QPointF centroid(0.0, 0.0);
    if (!sp.isEmpty()) {
        for (const QPointF &p : sp) {
            centroid.rx() += p.x();
            centroid.ry() += p.y();
        }
        centroid /= double(sp.size());
    }

    // Remove the old outlet line for this catchment and rebuild it from
    // the new centroid so the arrow to the downstream node/subcatchment
    // updates together with the polygon.
    m_catchOutletLines.erase(
        std::remove_if(m_catchOutletLines.begin(), m_catchOutletLines.end(),
                       [catchIdx](const OutletLine &ol) { return ol.catchIdx == catchIdx; }),
        m_catchOutletLines.end());

    if (m_engine && !sp.isEmpty()) {
        int nodeIdx = -1;
        if (swmm_subcatch_get_outlet(m_engine, catchIdx, &nodeIdx) == 0 && nodeIdx >= 0 &&
            nodeIdx < m_nodes.size() && nodeIdx < int(m_nodeScenePts.size())) {
            m_catchOutletLines.append({QLineF(centroid, m_nodeScenePts[nodeIdx]), catchIdx});
        } else {
            int scIdx = -1;
            if (swmm_subcatch_get_outlet_subcatch(m_engine, catchIdx, &scIdx) == 0 && scIdx >= 0 &&
                scIdx < m_catchments.size() && scIdx != catchIdx &&
                !m_catchScenePts[scIdx].isEmpty()) {
                QPointF sc(0.0, 0.0);
                for (const QPointF &p : m_catchScenePts[scIdx]) {
                    sc.rx() += p.x();
                    sc.ry() += p.y();
                }
                sc /= double(m_catchScenePts[scIdx].size());
                m_catchOutletLines.append({QLineF(centroid, sc), catchIdx});
            } else {
                for (const QPointF &end : m_roofOutletEnds.value(m_catchments[catchIdx].name))
                    m_catchOutletLines.append({QLineF(centroid, end), catchIdx});
            }
        }
    }

    ++m_geomRevision; // signals SWMMLayerItem to pick up the updated geometry
}

void SWMMModelLayer::refreshCatchOutletLinesForNode(int nodeIdx)
{
    // When a node moves, any subcatchment whose outlet is that node has its
    // outlet-line endpoint stuck at the old scene position. Walk the outlet
    // lines and patch the endpoint in-place — SWMMLayerItem reads this vector
    // directly on every paint so no geomRevision bump is needed.
    if (nodeIdx < 0 || nodeIdx >= int(m_nodeScenePts.size()))
        return;
    if (!m_engine)
        return;
    for (auto &ol : m_catchOutletLines) {
        int outNode = -1;
        if (swmm_subcatch_get_outlet(m_engine, ol.catchIdx, &outNode) == 0 && outNode == nodeIdx)
            ol.line.setP2(m_nodeScenePts[nodeIdx]);
    }
}

// ---------------------------------------------------------------------------
// Incremental scene/cache mutations
//
// The functions below replace the previous buildGeometryCache() call on
// every single add / rename / delete. On a 121K-link / 200K-vertex model
// that call did an O(N·V) OGR re-transform of every feature plus a
// kd-tree rebuild every time the user typed a new name or deleted a
// pipe — pure waste, since the surviving features' coordinates haven't
// changed. These helpers update only the affected parallel-array slot
// and rebuild the link spatial grid (still O(L) but with no OGR cost).
// ---------------------------------------------------------------------------

/**
 * @param[in] pts Planar native-map points, finite values expected.
 * @return Axis-aligned extent, allNaN for empty. No closure/finite validation or CRS conversion.
 */
static MapExtent _polylineBBox(const QVector<QPointF> &pts)
{
    if (pts.isEmpty())
        return MapExtent(
            std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN(),
            std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN());
    double x0 = pts.first().x(), x1 = x0;
    double y0 = pts.first().y(), y1 = y0;
    for (const QPointF &p : pts) {
        if (p.x() < x0)
            x0 = p.x();
        else if (p.x() > x1)
            x1 = p.x();
        if (p.y() < y0)
            y0 = p.y();
        else if (p.y() > y1)
            y1 = p.y();
    }
    return MapExtent(x0, y0, x1, y1);
}

void SWMMModelLayer::renameInIndices(const QString &oldName, const QString &newName,
                                     quint8 renamedKind)
{
    // Geometry is unchanged. Only name-keyed maps need a swap; SoA
    // indices stay valid for everything else (kd-tree, scene-coord
    // arrays, spatial grid, m_objectOrderOverrides).
    if (oldName.isEmpty() || newName.isEmpty() || oldName == newName)
        return;

    // m_objectLocation / m_nameToSoa are keyed by name alone (not kind),
    // so they cannot represent "oldName still resolves to a DIFFERENT,
    // un-renamed object of another kind" — a pre-existing limitation of
    // the name-collision namespace this method does not attempt to fix.
    // Renaming is the one caller that actually needs that distinction (a
    // typed rename must not clobber another kind's location entry), so
    // guard the swap: only move the entry if it still points at the kind
    // that was actually renamed.
    auto loc = m_objectLocation.constFind(oldName);
    if (loc != m_objectLocation.constEnd() &&
        kindBitForCategory(loc.value().first) == renamedKind) {
        QPair<Category, int> v = loc.value();
        m_objectLocation.remove(oldName);
        m_objectLocation.insert(newName, v);
    }
    auto soa = m_nameToSoa.constFind(oldName);
    if (soa != m_nameToSoa.constEnd()) {
        const SoaKind soaKind = soa.value().kind;
        const bool sameKind = (soaKind == SoaKind::Node && renamedKind == kKindNode) ||
                              (soaKind == SoaKind::Link && renamedKind == kKindLink) ||
                              (soaKind == SoaKind::Gage && renamedKind == kKindGage) ||
                              (soaKind == SoaKind::Catch && renamedKind == kKindCatch);
        if (sameKind) {
            SoaLocation v = soa.value();
            m_nameToSoa.remove(oldName);
            m_nameToSoa.insert(newName, v);
        }
    }
    // Per-kind maps: unlike m_nameToSoa these ARE kind-scoped, so the swap
    // needs no collision guard — move the entry in exactly the renamed
    // kind's map and leave the other kinds' entries for oldName alone.
    auto swapPerKind = [&](QHash<QString, int> &h) {
        const auto it = h.constFind(oldName);
        if (it == h.constEnd())
            return;
        const int idx = it.value();
        h.remove(oldName);
        if (!h.contains(newName))
            h.insert(newName, idx);
    };
    if (renamedKind == kKindNode)
        swapPerKind(m_nodeByName);
    else if (renamedKind == kKindLink)
        swapPerKind(m_linkByName);
    else if (renamedKind == kKindCatch)
        swapPerKind(m_catchByName);
    else if (renamedKind == kKindGage)
        swapPerKind(m_gageByName);

    // Hidden state — kind-scoped. Only the bit for the kind that was
    // actually renamed moves to newName; hidden state for any OTHER kind
    // still bearing oldName (a same-named object that was NOT renamed)
    // stays under oldName exactly as it was.
    quint8 oldMask = 0;
    const auto maskIt = m_hiddenKindMask.constFind(oldName);
    if (maskIt != m_hiddenKindMask.constEnd())
        oldMask = maskIt.value();
    else if (m_hiddenObjects.contains(oldName))
        // Defensive: membership without a mask entry (state predating the
        // mask, or an unmigrated path) means "all kinds hidden" — same
        // convention setObjectVisibleAt() uses.
        oldMask = kKindAll;

    const quint8 movedBits = oldMask & renamedKind;
    if (movedBits) {
        m_hiddenKindMask[newName] |= movedBits;
        m_hiddenObjects.insert(newName);

        const quint8 stayBits = oldMask & ~renamedKind;
        if (stayBits) {
            m_hiddenKindMask.insert(oldName, stayBits);
            // oldName stays in m_hiddenObjects — other kinds are still
            // hidden under it.
        } else {
            m_hiddenKindMask.remove(oldName);
            m_hiddenObjects.remove(oldName);
        }
    }
}

void SWMMModelLayer::recomputeExtentFromCaches()
{
    if (m_nodes.isEmpty() && m_links.isEmpty() && m_catchments.isEmpty() && m_gages.isEmpty())
        return;

    double xMin = std::numeric_limits<double>::max();
    double yMin = std::numeric_limits<double>::max();
    double xMax = std::numeric_limits<double>::lowest();
    double yMax = std::numeric_limits<double>::lowest();
    auto expand = [&](double x, double y) {
        xMin = std::min(xMin, x);
        yMin = std::min(yMin, y);
        xMax = std::max(xMax, x);
        yMax = std::max(yMax, y);
    };
    for (const NodeGeom &n : m_nodes)
        expand(n.x, n.y);
    for (const LinkGeom &l : m_links)
        for (const QPointF &v : l.vertices)
            expand(v.x(), v.y());
    for (const CatchGeom &c : m_catchments)
        for (const QPointF &v : c.vertices)
            expand(v.x(), v.y());
    for (const NodeGeom &g : m_gages)
        expand(g.x, g.y);
    if (xMin <= xMax && yMin <= yMax)
        setExtent(MapExtent(xMin, yMin, xMax, yMax));
}

void SWMMModelLayer::appendNodeSceneEntry()
{
    const int idx = m_nodes.size() - 1;
    if (idx < 0)
        return;
    m_nodeScenePts.resize(m_nodes.size());
    m_nodeSelectedFlag.push_back(0);
    m_nodeHiddenFlag.push_back(0);
    refreshSceneCoordsForNode(idx);

    // Add to category bucket + name maps.
    const int t =
        (m_nodes[idx].nodeType >= 0 && m_nodes[idx].nodeType < 4) ? m_nodes[idx].nodeType : 0;
    const Category cat = Category(int(CatJunctions) + t);
    m_nodesByType[t].append(idx);
    m_objectLocation.insert(m_nodes[idx].name, {cat, m_nodesByType[t].size() - 1});
    m_nameToSoa.insert(m_nodes[idx].name, {SoaKind::Node, idx});
    if (!m_nodeByName.contains(m_nodes[idx].name))
        m_nodeByName.insert(m_nodes[idx].name, idx);

    m_kdDirty = true;
    ++m_geomRevision;
}

void SWMMModelLayer::appendLinkSceneEntry()
{
    const int idx = m_links.size() - 1;
    if (idx < 0)
        return;

    const QVector<QPointF> full = cachedLinkPolyline(idx);
    const uint32_t n = uint32_t(full.size());

    // Extend the parallel arrays first so refreshSceneCoordsForLink's
    // layoutFresh check passes — otherwise it falls back to a full
    // rebuildSceneCoords, which is exactly what we're trying to avoid.
    const uint32_t off = uint32_t(m_linkSceneFlat.size() / 2);
    m_linkVertexOffset.push_back(off);
    m_linkVertexCount.push_back(n);
    m_linkSceneFlat.resize(m_linkSceneFlat.size() + size_t(n) * 2);
    m_linkSceneBBoxes.append(QRectF());
    m_linkBboxes.append(_polylineBBox(full));
    m_linkSelectedFlag.push_back(0);
    m_linkHiddenFlag.push_back(0);

    refreshSceneCoordsForLink(idx);

    // Category bucket + name maps.
    const int t =
        (m_links[idx].linkType >= 0 && m_links[idx].linkType < 5) ? m_links[idx].linkType : 0;
    const Category cat = Category(int(CatConduits) + t);
    m_linksByType[t].append(idx);
    const QString &lname = m_links[idx].name;
    if (!m_objectLocation.contains(lname))
        m_objectLocation.insert(lname, {cat, m_linksByType[t].size() - 1});
    if (!m_nameToSoa.contains(lname))
        m_nameToSoa.insert(lname, {SoaKind::Link, idx});
    if (!m_linkByName.contains(lname))
        m_linkByName.insert(lname, idx);

    // Spatial grid still references old indices; rebuild from current
    // bbox cache. O(L) but no OGR.
    m_linkGrid.rebuild(m_linkSceneBBoxes);
    ++m_geomRevision;
}

void SWMMModelLayer::appendCatchSceneEntry()
{
    const int idx = m_catchments.size() - 1;
    if (idx < 0)
        return;
    m_catchScenePts.resize(m_catchments.size());
    m_catchSceneBBoxes.resize(m_catchments.size());
    m_catchBboxes.append(_polylineBBox(m_catchments[idx].vertices));
    m_catchSelectedFlag.push_back(0);
    m_catchHiddenFlag.push_back(0);

    refreshSceneCoordsForSubcatch(idx); // also appends outlet line

    m_objectLocation.insert(m_catchments[idx].name, {CatSubcatchments, idx});
    m_nameToSoa.insert(m_catchments[idx].name, {SoaKind::Catch, idx});
    if (!m_catchByName.contains(m_catchments[idx].name))
        m_catchByName.insert(m_catchments[idx].name, idx);
    ++m_geomRevision;
}

void SWMMModelLayer::appendGageSceneEntry()
{
    const int idx = m_gages.size() - 1;
    if (idx < 0)
        return;
    m_gageScenePts.resize(m_gages.size());
    m_gageSelectedFlag.push_back(0);
    m_gageHiddenFlag.push_back(0);
    double x = m_gages[idx].x, y = m_gages[idx].y;
    if (m_transform)
        m_transform->Transform(1, &x, &y);
    m_gageScenePts[idx] = QPointF(x, -y);

    m_objectLocation.insert(m_gages[idx].name, {CatRainGages, idx});
    m_nameToSoa.insert(m_gages[idx].name, {SoaKind::Gage, idx});
    if (!m_gageByName.contains(m_gages[idx].name))
        m_gageByName.insert(m_gages[idx].name, idx);
    m_kdDirty = true;
    ++m_geomRevision;
}

void SWMMModelLayer::compactNodeSceneEntry(int nodeIdx)
{
    // m_nodes has already had removeAt(nodeIdx) by the caller.
    // Compact every parallel structure by the same shift.
    if (nodeIdx < 0)
        return;
    if (nodeIdx < int(m_nodeScenePts.size()))
        m_nodeScenePts.remove(nodeIdx);
    if (size_t(nodeIdx) < m_nodeSelectedFlag.size())
        m_nodeSelectedFlag.erase(m_nodeSelectedFlag.begin() + nodeIdx);
    if (size_t(nodeIdx) < m_nodeHiddenFlag.size())
        m_nodeHiddenFlag.erase(m_nodeHiddenFlag.begin() + nodeIdx);

    // Links reference node indices via fromNodeIdx/toNodeIdx — decrement
    // any pointing past the removed node so their polylines still
    // resolve to the correct endpoints.
    for (LinkGeom &lg : m_links) {
        if (lg.fromNodeIdx > nodeIdx)
            --lg.fromNodeIdx;
        if (lg.toNodeIdx > nodeIdx)
            --lg.toNodeIdx;
    }
    m_kdDirty = true;
    ++m_geomRevision;
}

void SWMMModelLayer::compactLinkSceneEntry(int linkIdx)
{
    // m_links has already had removeAt(linkIdx) by the caller.
    if (linkIdx < 0)
        return;
    const size_t lidx = size_t(linkIdx);

    // Drop the link's slice from the flat scene-coord buffer, then shift
    // every subsequent link's stored offset down by the same amount so
    // pointers remain coherent without re-transforming any coordinate.
    if (lidx < m_linkVertexCount.size()) {
        const uint32_t n = m_linkVertexCount[lidx];
        const uint32_t off = m_linkVertexOffset[lidx];
        if (n > 0) {
            const size_t span = size_t(n) * 2;
            m_linkSceneFlat.erase(m_linkSceneFlat.begin() + (size_t(off) * 2),
                                  m_linkSceneFlat.begin() + (size_t(off) * 2) + span);
            for (size_t i = 0; i < m_linkVertexOffset.size(); ++i)
                if (i != lidx && m_linkVertexOffset[i] > off)
                    m_linkVertexOffset[i] -= n;
        }
        m_linkVertexOffset.erase(m_linkVertexOffset.begin() + lidx);
        m_linkVertexCount.erase(m_linkVertexCount.begin() + lidx);
    }
    if (linkIdx < m_linkSceneBBoxes.size())
        m_linkSceneBBoxes.remove(linkIdx);
    if (linkIdx < m_linkBboxes.size())
        m_linkBboxes.remove(linkIdx);
    if (lidx < m_linkSelectedFlag.size())
        m_linkSelectedFlag.erase(m_linkSelectedFlag.begin() + linkIdx);
    if (lidx < m_linkHiddenFlag.size())
        m_linkHiddenFlag.erase(m_linkHiddenFlag.begin() + linkIdx);

    // Spatial grid references indices; rebuild it. Still O(L) but no
    // per-vertex OGR transforms involved.
    m_linkGrid.rebuild(m_linkSceneBBoxes);
    ++m_geomRevision;
}

void SWMMModelLayer::compactCatchSceneEntry(int catchIdx)
{
    if (catchIdx < 0)
        return;
    if (catchIdx < m_catchScenePts.size())
        m_catchScenePts.remove(catchIdx);
    if (catchIdx < m_catchSceneBBoxes.size())
        m_catchSceneBBoxes.remove(catchIdx);
    if (catchIdx < m_catchBboxes.size())
        m_catchBboxes.remove(catchIdx);
    if (size_t(catchIdx) < m_catchSelectedFlag.size())
        m_catchSelectedFlag.erase(m_catchSelectedFlag.begin() + catchIdx);
    if (size_t(catchIdx) < m_catchHiddenFlag.size())
        m_catchHiddenFlag.erase(m_catchHiddenFlag.begin() + catchIdx);

    // Drop outlet lines that pointed at the deleted catchment and
    // decrement catchIdx for the rest so the indices stay aligned.
    m_catchOutletLines.erase(
        std::remove_if(m_catchOutletLines.begin(), m_catchOutletLines.end(),
                       [catchIdx](const OutletLine &ol) { return ol.catchIdx == catchIdx; }),
        m_catchOutletLines.end());
    for (auto &ol : m_catchOutletLines)
        if (ol.catchIdx > catchIdx)
            --ol.catchIdx;

    ++m_geomRevision;
}

void SWMMModelLayer::compactGageSceneEntry(int gageIdx)
{
    if (gageIdx < 0)
        return;
    if (gageIdx < int(m_gageScenePts.size()))
        m_gageScenePts.remove(gageIdx);
    if (size_t(gageIdx) < m_gageSelectedFlag.size())
        m_gageSelectedFlag.erase(m_gageSelectedFlag.begin() + gageIdx);
    if (size_t(gageIdx) < m_gageHiddenFlag.size())
        m_gageHiddenFlag.erase(m_gageHiddenFlag.begin() + gageIdx);
    m_kdDirty = true;
    ++m_geomRevision;
}

// ---------------------------------------------------------------------------
// KD-tree management
// ---------------------------------------------------------------------------

void SWMMModelLayer::rebuildKdTrees() const
{
    // Recreate from scratch — ensures the stored raw pointers inside
    // PtAdaptor always point at the latest flat arrays.
    m_kdTrees = std::make_unique<SWMMKdTrees>();
    auto &kd = *m_kdTrees;

    // ---- nodes ----
    const int nNodes = m_nodes.size();
    kd.nodeX.resize(nNodes);
    kd.nodeY.resize(nNodes);
    for (int i = 0; i < nNodes; ++i) {
        kd.nodeX[i] = m_nodes[i].x;
        kd.nodeY[i] = m_nodes[i].y;
    }
    kd.nodeAdaptor = {kd.nodeX.constData(), kd.nodeY.constData(), static_cast<std::size_t>(nNodes)};
    kd.nodeTree =
        std::make_unique<Kd2>(2, kd.nodeAdaptor, nanoflann::KDTreeSingleIndexAdaptorParams(10));
    if (nNodes > 0)
        kd.nodeTree->buildIndex();

    // ---- gages ----
    const int nGages = m_gages.size();
    kd.gageX.resize(nGages);
    kd.gageY.resize(nGages);
    for (int i = 0; i < nGages; ++i) {
        kd.gageX[i] = m_gages[i].x;
        kd.gageY[i] = m_gages[i].y;
    }
    kd.gageAdaptor = {kd.gageX.constData(), kd.gageY.constData(), static_cast<std::size_t>(nGages)};
    kd.gageTree =
        std::make_unique<Kd2>(2, kd.gageAdaptor, nanoflann::KDTreeSingleIndexAdaptorParams(10));
    if (nGages > 0)
        kd.gageTree->buildIndex();

    m_kdDirty = false;
}

void SWMMModelLayer::ensureKdTrees() const
{
    // Rebuild when dirty, never built, OR when the cached index's point
    // count no longer matches the live SoA — the latter guards against a
    // tree built before the model finished loading (loadModel populates the
    // arrays without flipping m_kdDirty), which would otherwise serve an
    // empty index and make every node/gage click silently find nothing.
    const bool stale =
        m_kdTrees && (m_kdTrees->nodeAdaptor.n != static_cast<std::size_t>(m_nodes.size()) ||
                      m_kdTrees->gageAdaptor.n != static_cast<std::size_t>(m_gages.size()));
    if (m_kdDirty || !m_kdTrees || stale)
        rebuildKdTrees();
}

// ---------------------------------------------------------------------------
// Spatial-index rect queries
// ---------------------------------------------------------------------------

// Helper: transform a canvas-CRS rect into layer-CRS coords.
// Returns false if no transform is available (already in layer CRS).
/**
 * @param[in] fwdTransform Optional borrowed layer→canvas transform; temporary inverse destroyed
 *   after use.
 * @param[in] canvasMinX, canvasMinY, canvasMaxX, canvasMaxY Finite ordered canvas-MAP rectangle
 *   bounds.
 * @param[out] lMinX, lMinY, lMaxX, lMaxY Replaced axis-aligned native bounds from
 *   inverse-transformed four corners, or copied input on missing inverse.
 * @return False means missing forward/inverse and identity-copy fallback, not empty output. True
 *   means inverse obtained, even when unchecked Transform fails. Does not densify nonlinear edges
 *   or apply scene-Y inversion.
 */
static bool transformRectToLayer(const OGRCoordinateTransformation *fwdTransform, double canvasMinX,
                                 double canvasMinY, double canvasMaxX, double canvasMaxY,
                                 double &lMinX, double &lMinY, double &lMaxX, double &lMaxY)
{
    if (!fwdTransform) {
        lMinX = canvasMinX;
        lMinY = canvasMinY;
        lMaxX = canvasMaxX;
        lMaxY = canvasMaxY;
        return false;
    }
    auto *inv = fwdTransform->GetInverse();
    if (!inv) {
        lMinX = canvasMinX;
        lMinY = canvasMinY;
        lMaxX = canvasMaxX;
        lMaxY = canvasMaxY;
        return false;
    }
    // Transform all 4 corners and take the bounding box of the results.
    double cx[4] = {canvasMinX, canvasMaxX, canvasMinX, canvasMaxX};
    double cy[4] = {canvasMinY, canvasMinY, canvasMaxY, canvasMaxY};
    inv->Transform(4, cx, cy);
    OGRCoordinateTransformation::DestroyCT(inv);
    lMinX = *std::min_element(cx, cx + 4);
    lMaxX = *std::max_element(cx, cx + 4);
    lMinY = *std::min_element(cy, cy + 4);
    lMaxY = *std::max_element(cy, cy + 4);
    return true;
}

QStringList SWMMModelLayer::nodesInRect(double canvasMinX, double canvasMinY, double canvasMaxX,
                                        double canvasMaxY) const
{
    ensureKdTrees();
    if (!m_kdTrees || !m_kdTrees->nodeTree || m_nodes.isEmpty())
        return {};

    double lMinX, lMinY, lMaxX, lMaxY;
    transformRectToLayer(m_transform, canvasMinX, canvasMinY, canvasMaxX, canvasMaxY, lMinX, lMinY,
                         lMaxX, lMaxY);

    // Radius search from the rect center; circumradius guarantees all corners
    // are covered. Results are post-filtered to the exact rectangle.
    const double cx = (lMinX + lMaxX) * 0.5;
    const double cy = (lMinY + lMaxY) * 0.5;
    const double hw = (lMaxX - lMinX) * 0.5;
    const double hh = (lMaxY - lMinY) * 0.5;
    const double r2 = hw * hw + hh * hh; // squared circumradius

    const double qpt[2] = {cx, cy};
    std::vector<nanoflann::ResultItem<uint32_t, double>> matches;
    m_kdTrees->nodeTree->radiusSearch(qpt, r2, matches, nanoflann::SearchParameters());

    QStringList result;
    result.reserve(static_cast<int>(matches.size()));
    for (const auto &m : matches) {
        const int i = static_cast<int>(m.first);
        const double x = m_nodes[i].x, y = m_nodes[i].y;
        if (x < lMinX || x > lMaxX || y < lMinY || y > lMaxY)
            continue;
        if (m_hiddenObjects.contains(m_nodes[i].name))
            continue;
        result.append(m_nodes[i].name);
    }
    return result;
}

QStringList SWMMModelLayer::gagesInRect(double canvasMinX, double canvasMinY, double canvasMaxX,
                                        double canvasMaxY) const
{
    ensureKdTrees();
    if (!m_kdTrees || !m_kdTrees->gageTree || m_gages.isEmpty())
        return {};

    double lMinX, lMinY, lMaxX, lMaxY;
    transformRectToLayer(m_transform, canvasMinX, canvasMinY, canvasMaxX, canvasMaxY, lMinX, lMinY,
                         lMaxX, lMaxY);

    const double cx = (lMinX + lMaxX) * 0.5;
    const double cy = (lMinY + lMaxY) * 0.5;
    const double hw = (lMaxX - lMinX) * 0.5;
    const double hh = (lMaxY - lMinY) * 0.5;
    const double r2 = hw * hw + hh * hh;

    const double qpt[2] = {cx, cy};
    std::vector<nanoflann::ResultItem<uint32_t, double>> matches;
    m_kdTrees->gageTree->radiusSearch(qpt, r2, matches, nanoflann::SearchParameters());

    QStringList result;
    result.reserve(static_cast<int>(matches.size()));
    for (const auto &m : matches) {
        const int i = static_cast<int>(m.first);
        const double x = m_gages[i].x, y = m_gages[i].y;
        if (x < lMinX || x > lMaxX || y < lMinY || y > lMaxY)
            continue;
        if (m_hiddenObjects.contains(m_gages[i].name))
            continue;
        result.append(m_gages[i].name);
    }
    return result;
}

bool SWMMModelLayer::snapNearestPoint(double mapX, double mapY, double mapRadius, QPointF &outPt,
                                      std::optional<QPointF> excludePos) const
{
    double bestDist2 = mapRadius * mapRadius;
    bool found = false;

    // Squared distance threshold below which a candidate equals excludePos.
    // 1e-12 is sub-micrometer — tight enough to reject only the exact
    // drag-start vertex while always accepting every other vertex.
    constexpr double kExcludeEps2 = 1e-12;

    auto isExcluded = [&](double cx, double cy) -> bool {
        if (!excludePos.has_value())
            return false;
        const double ex = cx - excludePos->x();
        const double ey = cy - excludePos->y();
        return (ex * ex + ey * ey) < kExcludeEps2;
    };

    // --- Nodes via KD-tree (O(log N)) ---
    ensureKdTrees();
    if (m_kdTrees && m_kdTrees->nodeTree && !m_nodes.isEmpty()) {
        const double qpt[2] = {mapX, mapY};
        std::vector<nanoflann::ResultItem<uint32_t, double>> matches;
        m_kdTrees->nodeTree->radiusSearch(qpt, bestDist2, matches, nanoflann::SearchParameters());
        for (const auto &m : matches) {
            const int i = static_cast<int>(m.first);
            if (m_hiddenObjects.contains(m_nodes[i].name))
                continue;
            if (isExcluded(m_nodes[i].x, m_nodes[i].y))
                continue;
            if (m.second < bestDist2) {
                bestDist2 = m.second;
                outPt = QPointF(m_nodes[i].x, m_nodes[i].y);
                found = true;
            }
        }
    }

    // --- Link interior vertices (bbox-filtered) ---
    for (int li = 0; li < m_links.size(); ++li) {
        if (li < m_linkBboxes.size()) {
            const MapExtent &bb = m_linkBboxes[li];
            if (bb.xMax() < mapX - mapRadius || bb.xMin() > mapX + mapRadius)
                continue;
            if (bb.yMax() < mapY - mapRadius || bb.yMin() > mapY + mapRadius)
                continue;
        }
        // m_links[li].vertices holds interior bend points only.
        const auto &verts = m_links[li].vertices;
        for (int j = 0; j < verts.size(); ++j) {
            if (isExcluded(verts[j].x(), verts[j].y()))
                continue;
            const double dx = verts[j].x() - mapX;
            const double dy = verts[j].y() - mapY;
            const double d2 = dx * dx + dy * dy;
            if (d2 < bestDist2) {
                bestDist2 = d2;
                outPt = verts[j];
                found = true;
            }
        }
    }

    // --- Subcatchment polygon vertices (bbox-filtered) ---
    for (int ci = 0; ci < m_catchments.size(); ++ci) {
        if (ci < m_catchBboxes.size()) {
            const MapExtent &bb = m_catchBboxes[ci];
            if (bb.xMax() < mapX - mapRadius || bb.xMin() > mapX + mapRadius)
                continue;
            if (bb.yMax() < mapY - mapRadius || bb.yMin() > mapY + mapRadius)
                continue;
        }
        if (m_hiddenObjects.contains(m_catchments[ci].name))
            continue;
        for (const QPointF &v : m_catchments[ci].vertices) {
            if (isExcluded(v.x(), v.y()))
                continue;
            const double dx = v.x() - mapX;
            const double dy = v.y() - mapY;
            const double d2 = dx * dx + dy * dy;
            if (d2 < bestDist2) {
                bestDist2 = d2;
                outPt = v;
                found = true;
            }
        }
    }

    return found;
}

QStringList SWMMModelLayer::linksInRect(double canvasMinX, double canvasMinY, double canvasMaxX,
                                        double canvasMaxY) const
{
    if (m_links.isEmpty() || m_linkBboxes.size() != m_links.size())
        return {};

    double lMinX, lMinY, lMaxX, lMaxY;
    transformRectToLayer(m_transform, canvasMinX, canvasMinY, canvasMaxX, canvasMaxY, lMinX, lMinY,
                         lMaxX, lMaxY);

    QStringList result;
    result.reserve(m_links.size() / 4);
    for (int i = 0; i < m_links.size(); ++i) {
        const MapExtent &b = m_linkBboxes[i];
        // Skip features with NaN bbox (empty polylines).
        if (!std::isfinite(b.xMin()))
            continue;
        if (b.xMax() < lMinX || b.xMin() > lMaxX || b.yMax() < lMinY || b.yMin() > lMaxY)
            continue;
        if (m_hiddenObjects.contains(m_links[i].name))
            continue;
        result.append(m_links[i].name);
    }
    return result;
}

QStringList SWMMModelLayer::subcatchmentsInRect(double canvasMinX, double canvasMinY,
                                                double canvasMaxX, double canvasMaxY) const
{
    if (m_catchments.isEmpty() || m_catchBboxes.size() != m_catchments.size())
        return {};

    double lMinX, lMinY, lMaxX, lMaxY;
    transformRectToLayer(m_transform, canvasMinX, canvasMinY, canvasMaxX, canvasMaxY, lMinX, lMinY,
                         lMaxX, lMaxY);

    QStringList result;
    result.reserve(m_catchments.size() / 4);
    for (int i = 0; i < m_catchments.size(); ++i) {
        const MapExtent &b = m_catchBboxes[i];
        if (!std::isfinite(b.xMin()))
            continue;
        if (b.xMax() < lMinX || b.xMin() > lMaxX || b.yMax() < lMinY || b.yMin() > lMaxY)
            continue;
        if (m_hiddenObjects.contains(m_catchments[i].name))
            continue;
        result.append(m_catchments[i].name);
    }
    return result;
}

// ----- Polygon (lasso) queries ---------------------------------------------
// Implementation note: the candidate set comes from the polygon's bounding
// box via the existing *InRect queries (which already handle the canvas→layer
// CRS transform, the KD-tree / bbox-cache acceleration, and hidden-object
// filtering). The polygon itself is transformed to layer CRS once and the
// candidates are refined with QPolygonF::containsPoint, so concave lassos
// correctly exclude objects that fall in the bbox but outside the polygon.

// Transform a canvas-CRS polygon into layer CRS, vertex by vertex, using the
// layer's inverse transform. Mirrors the per-corner approach of
// transformRectToLayer so the test geometry matches feature coordinates.
QPolygonF SWMMModelLayer::polygonCanvasToLayer(const QPolygonF &poly) const
{
    QPolygonF out;
    out.reserve(poly.size());
    for (const QPointF &p : poly) {
        double lx = p.x(), ly = p.y();
        transformCanvasToLayer(p.x(), p.y(), lx, ly);
        out << QPointF(lx, ly);
    }
    return out;
}

QStringList SWMMModelLayer::nodesInPolygon(const QPolygonF &canvasPoly) const
{
    if (canvasPoly.size() < 3)
        return {};
    const QRectF bb = canvasPoly.boundingRect();
    const QStringList cand = nodesInRect(bb.left(), bb.top(), bb.right(), bb.bottom());
    if (cand.isEmpty())
        return {};

    const QSet<QString> candSet(cand.cbegin(), cand.cend());
    const QPolygonF lp = polygonCanvasToLayer(canvasPoly);

    QStringList result;
    for (const auto &n : m_nodes) {
        if (!candSet.contains(n.name))
            continue;
        if (lp.containsPoint(QPointF(n.x, n.y), Qt::OddEvenFill))
            result.append(n.name);
    }
    return result;
}

QStringList SWMMModelLayer::gagesInPolygon(const QPolygonF &canvasPoly) const
{
    if (canvasPoly.size() < 3)
        return {};
    const QRectF bb = canvasPoly.boundingRect();
    const QStringList cand = gagesInRect(bb.left(), bb.top(), bb.right(), bb.bottom());
    if (cand.isEmpty())
        return {};

    const QSet<QString> candSet(cand.cbegin(), cand.cend());
    const QPolygonF lp = polygonCanvasToLayer(canvasPoly);

    QStringList result;
    for (const auto &g : m_gages) {
        if (!candSet.contains(g.name))
            continue;
        if (lp.containsPoint(QPointF(g.x, g.y), Qt::OddEvenFill))
            result.append(g.name);
    }
    return result;
}

QStringList SWMMModelLayer::linksInPolygon(const QPolygonF &canvasPoly) const
{
    if (canvasPoly.size() < 3)
        return {};
    const QRectF bb = canvasPoly.boundingRect();
    const QStringList cand = linksInRect(bb.left(), bb.top(), bb.right(), bb.bottom());
    if (cand.isEmpty() || m_linkBboxes.size() != m_links.size())
        return {};

    const QSet<QString> candSet(cand.cbegin(), cand.cend());
    const QPolygonF lp = polygonCanvasToLayer(canvasPoly);

    QStringList result;
    for (int i = 0; i < m_links.size(); ++i) {
        if (!candSet.contains(m_links[i].name))
            continue;
        const MapExtent &b = m_linkBboxes[i];
        if (!std::isfinite(b.xMin()))
            continue;
        const QPointF c((b.xMin() + b.xMax()) * 0.5, (b.yMin() + b.yMax()) * 0.5);
        if (lp.containsPoint(c, Qt::OddEvenFill))
            result.append(m_links[i].name);
    }
    return result;
}

QStringList SWMMModelLayer::subcatchmentsInPolygon(const QPolygonF &canvasPoly) const
{
    if (canvasPoly.size() < 3)
        return {};
    const QRectF bb = canvasPoly.boundingRect();
    const QStringList cand = subcatchmentsInRect(bb.left(), bb.top(), bb.right(), bb.bottom());
    if (cand.isEmpty() || m_catchBboxes.size() != m_catchments.size())
        return {};

    const QSet<QString> candSet(cand.cbegin(), cand.cend());
    const QPolygonF lp = polygonCanvasToLayer(canvasPoly);

    QStringList result;
    for (int i = 0; i < m_catchments.size(); ++i) {
        if (!candSet.contains(m_catchments[i].name))
            continue;
        const MapExtent &b = m_catchBboxes[i];
        if (!std::isfinite(b.xMin()))
            continue;
        const QPointF c((b.xMin() + b.xMax()) * 0.5, (b.yMin() + b.yMax()) * 0.5);
        if (lp.containsPoint(c, Qt::OddEvenFill))
            result.append(m_catchments[i].name);
    }
    return result;
}

void SWMMModelLayer::rebuildTransform(const SpatialReferenceSystem *canvasSRS)
{
    // Idempotence guard. One srsChanged emission reaches this layer twice —
    // the project window's lambda drives MapCanvas::setCanvasSRS, whose
    // applyCRSInternal fans onCanvasCRSChanged out to every layer, and the
    // canvas's own per-layer srsChanged lambda then calls it again. Each
    // arrival used to redo the whole scene: rebuildSceneCoords walks every
    // link twice and rebuilds the spatial grid.
    //
    // Suppressing one of the two listeners would be wrong — the canvas
    // lambda is the ONLY path when the project-window lambda bails out
    // (geographic layer, or canvas already on the layer's authority), and
    // the layer→canvas transform still has to be rebuilt when the layer's
    // own SRS changes. So make the work idempotent instead of policing who
    // asks for it: identical (layer CRS, canvas CRS) pair ⇒ identical
    // transform ⇒ nothing to redo.
    const QString layerWkt = srs() ? srs()->toWkt() : QString();
    const QString canvasWkt = canvasSRS ? canvasSRS->toWkt() : QString();
    if (m_transformValid && layerWkt == m_transformLayerWkt && canvasWkt == m_transformCanvasWkt) {
        return;
    }
    m_transformLayerWkt = layerWkt;
    m_transformCanvasWkt = canvasWkt;
    m_transformValid = true;

    if (m_transform) {
        OGRCoordinateTransformation::DestroyCT(m_transform);
        m_transform = nullptr;
    }
    if (m_inverseTransform) {
        OGRCoordinateTransformation::DestroyCT(m_inverseTransform);
        m_inverseTransform = nullptr;
    }

    if (!srs() || !canvasSRS || !srs()->ogrSpatialReference() ||
        !canvasSRS->ogrSpatialReference()) {
        rebuildSceneCoords();
        return;
    }

    if (!srs()->ogrSpatialReference()->IsSame(canvasSRS->ogrSpatialReference())) {
        m_transform = OGRCreateCoordinateTransformation(srs()->ogrSpatialReference(),
                                                        canvasSRS->ogrSpatialReference());
    }

    // The cached scene-space coords depend on m_transform; the canvas CRS
    // change just invalidated all of them.
    rebuildSceneCoords();
}

bool SWMMModelLayer::transformCanvasToLayer(double cx, double cy, double &lx, double &ly) const
{
    lx = cx;
    ly = cy;
    if (!m_transform) // canvas CRS == layer CRS
        return true;

    if (!m_inverseTransform)
        m_inverseTransform = m_transform->GetInverse();
    if (!m_inverseTransform)
        return false;

    // Matches the call shape used elsewhere in this file (e.g. nodeAtClick
    // tolerance back-projection) — Transform returns non-zero on success.
    if (!m_inverseTransform->Transform(1, &lx, &ly)) {
        lx = cx;
        ly = cy;
        return false;
    }
    return true;
}

bool SWMMModelLayer::transformLayerToCanvas(double lx, double ly, double &cx, double &cy) const
{
    cx = lx;
    cy = ly;
    if (!m_transform) // canvas CRS == layer CRS
        return true;

    if (!m_transform->Transform(1, &cx, &cy)) {
        cx = lx;
        cy = ly;
        return false;
    }
    return true;
}
