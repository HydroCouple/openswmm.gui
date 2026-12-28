#include "core/swmmunits.h"
#include "layers/traceanalysislayer.h"
/**
 * @file      swmmresultslayer.cpp
 * @brief     geometry for interactive time-stepped playback.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmmresultslayer.h"
#include "core/swmmdatetime.h"
#include "core/preferencesmanager.h"
#include "layers/speciesattributes.h" // Y2a — dynamic species attributes
#include "layers/swmmmodellayer.h"
#include "map/graphicsitems.h"
#include "map/mapcanvas.h" // label scale-window gating
#include "map/spatialreferencesystem.h"
#include "map/mapextent.h"
#include "render/labelpainter.h" // LabelPainter::scaleVisible
#include "layers/gisrasterlayer.h"
#include "render/categoricalpalette.h"
#include "render/fillsymbollayer.h" // VS.2b — fill primitive for polygon brush
#include "render/ifeaturerenderer.h"
#include "render/intervalbinner.h" // Slice OUT.1 — default kind binner
// Gap A1.3 — archetype-seeded renderer construction.
#include "render/rendererfactory.h"
#include "render/renderers/graduatedrenderer.h"
#include "render/renderers/categorizedrenderer.h"
// Slice B.5 — Rule Model mirror over per-kind renderers.
#include "render/rule.h"
#include "render/rulelist.h"
#include "render/renderers/singlesymbolrenderer.h"
#include "render/sublayers/feature/featuresublayer.h"
// Slice SS.5 — Rule → FeatureSublayerStyle back-propagation.
#include "render/sublayers/feature/featuresublayerstyle.h"
#include "render/sublayers/pipefullnesssublayer.h"
#include "render/sublayers/surchargesublayer.h"
#include "render/linesymbollayer.h"
#include "render/linkstroke.h"
#include "render/markersymbollayer.h"
#include "render/symbollayer.h"
#include "render/symbolstyle.h"
#include "ui/dialogs/ilayerstylesubject.h"

#include <QAtomicInteger>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QPointer>
#include <QSet>
#include <QRegularExpression>
#include <QtNumeric>
#include <QSettings>
#include <QtConcurrent/QtConcurrentRun>
#include <QVariant>

#include <limits>
#include <utility>

#include <openswmm/engine/openswmm_output.h>
// Subcatchment area — needed to turn the .out file's rainfall RATE series
// into the precipitation VOLUME the engine's own statistic reports.
#include <openswmm/engine/openswmm_subcatchments.h>
// Link full depth (y_full) — the divisor behind the max-filling / surcharge
// statistics, and not derivable from the .out file alone.
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_xsect.h>

#include <QDateTime>
#include <QGraphicsScene>
#include <QGraphicsEllipseItem>
#include <QGraphicsLineItem>
#include <QGraphicsPathItem>
#include <QGraphicsPolygonItem>
#include <QGraphicsRectItem>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsView>
#include <QPainterPath>
#include <QPolygonF>

#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QPen>
#include <QBrush>
#include <cmath>
#include <algorithm>
#include <limits>

// GDAL
#include <ogr_spatialref.h>

namespace swmmunits = openswmmvis::core::units;

// Load-phase profiling (opt-in). Enable with:
//   QT_LOGGING_RULES="openswmm.load.*=true"
// Splits swmm_output_open / metadata read from the id-map build and the
// period-0 pre-fetch. The per-attribute stats sweep is already background
// (QtConcurrent). Off by default.
Q_LOGGING_CATEGORY(lcLoadResults, "openswmm.load.results")

namespace
{

/**
 * @param[in] layer Required stable owner supplying current order/base stacking value.
 * @param[in] sub Borrowed part whose current order position is used; missing membership yields base-level offset.
 * @param[in] label Whether to add a quarter subslot above that part's geometry.
 * @return Z within the parent layer's unit stacking interval; may lazily seed sublayer order.
 */
double resultSublayerZ(const SWMMResultsLayer *layer, OpenSWMM::Render::ISublayer *sub,
                       bool label = false)
{
    const auto order = layer->sublayers();
    // Keep every child (including its labels) inside its parent's stack slot.
    return layer->layerZValue() +
           (order.indexOf(sub) + 1. + (label ? .25 : 0.)) / (order.size() + 1.);
}

// Forward declarations for TU-local helpers defined further down (their
// definitions live next to the Slice OUT.1 / OUT.2 blocks they belong to).
/**
 * @param[in] c Category ordinal.
 * @return Whether c is one of the junction/outfall/storage/divider result-bearing categories; false for unsupported ordinals.
 */
bool catIsNodeScope(SWMMModelLayer::Category c);
/**
 * @param[in] c Category ordinal.
 * @return Whether c is one of the conduit/pump/orifice/weir/outlet result-bearing categories; false for unsupported ordinals.
 */
bool catIsLinkScope(SWMMModelLayer::Category c);
/**
 * @param[in] c Category ordinal.
 * @return Whether c is one of the subcatchment result-bearing categories; false for unsupported ordinals.
 */
bool catIsSubcatchScope(SWMMModelLayer::Category c);
/**
 * @param[in] c Category supplying shared factory archetype/default output field.
 * @return Caller-owned factory graduated renderer with dynamic FixedOverRun policy, viridis/five-interval defaults; no file reads or classification performed yet.
 */
std::unique_ptr<OpenSWMM::Render::IFeatureRenderer>
makeDefaultKindRenderer(SWMMModelLayer::Category c);

// Scene-space Y-flip — matches SWMMLayerItem convention.
/**
 * @param[in] mx,my Already transformed finite map XY.
 * @return (mx,-my), reversing Y for scene coordinates without reprojecting.
 */
inline QPointF toScene(double mx, double my)
{
    return QPointF(mx, -my);
}

// The kind's size channel — marker size for point kinds, stroke width for
// line kinds; null for polygons (and empty slots).
/**
 * @param[in] sub Optional borrowed stable category part.
 * @return Borrowed point marker-size or line width channel inside its style, null for absent/polygon style. Lifetime follows part/style.
 */
const OpenSWMM::Render::SizeChannel *
sublayerSizeChannel(const OpenSWMM::Render::FeatureSublayer *sub)
{
    if (!sub)
        return nullptr;
    if (auto *ps = sub->pointStyle())
        return &ps->sizeChannel();
    if (auto *ls = sub->lineStyle())
        return &ls->widthChannel();
    return nullptr;
}

// Map SWMMResultVariable to the SWMM_OutNodeVar / LinkVar / SubcatchVar enum.
/**
 * @param[in] v Layer-level variable enum.
 * @return Corresponding node output code, or minus one for variables outside the explicit supported mapping. No output handle needed.
 */
int nodeVar(SWMMResultVariable v)
{
    switch (v) {
    case SWMMResultVariable::NodeDepth:
        return SWMM_OUT_NODE_DEPTH;
    case SWMMResultVariable::NodeHead:
        return SWMM_OUT_NODE_HEAD;
    case SWMMResultVariable::NodeVolume:
        return SWMM_OUT_NODE_VOLUME;
    case SWMMResultVariable::NodeInflow:
        return SWMM_OUT_NODE_TOTAL_INFLOW;
    case SWMMResultVariable::NodeOverflow:
        return SWMM_OUT_NODE_OVERFLOW;
    case SWMMResultVariable::NodeLateralInflow:
        return SWMM_OUT_NODE_LATERAL_INFLOW;
    default:
        return -1;
    }
}

/**
 * @param[in] v Layer-level variable enum.
 * @return Corresponding link output code, or minus one for variables outside the explicit supported mapping. No output handle needed.
 */
int linkVar(SWMMResultVariable v)
{
    switch (v) {
    case SWMMResultVariable::LinkFlow:
        return SWMM_OUT_LINK_FLOW;
    case SWMMResultVariable::LinkDepth:
        return SWMM_OUT_LINK_DEPTH;
    case SWMMResultVariable::LinkVelocity:
        return SWMM_OUT_LINK_VELOCITY;
    case SWMMResultVariable::LinkCapacity:
        return SWMM_OUT_LINK_CAPACITY;
    default:
        return -1;
    }
}

/**
 * @param[in] v Layer-level variable enum.
 * @return Corresponding subcatchment output code, or minus one for variables outside the explicit supported mapping. No output handle needed.
 */
int subcatchVar(SWMMResultVariable v)
{
    switch (v) {
    case SWMMResultVariable::SubcatchRunoff:
        return SWMM_OUT_SUBCATCH_RUNOFF;
    case SWMMResultVariable::SubcatchInfiltration:
        return SWMM_OUT_SUBCATCH_INFIL;
    case SWMMResultVariable::SubcatchEvaporation:
        return SWMM_OUT_SUBCATCH_EVAP;
    case SWMMResultVariable::SubcatchSnowDepth:
        return SWMM_OUT_SUBCATCH_SNOW_DEPTH;
    case SWMMResultVariable::SubcatchRainfall:
        return SWMM_OUT_SUBCATCH_RAINFALL;
    case SWMMResultVariable::SubcatchGwFlow:
        return SWMM_OUT_SUBCATCH_GW_FLOW;
    case SWMMResultVariable::SubcatchGwElevation:
        return SWMM_OUT_SUBCATCH_GW_ELEV;
    case SWMMResultVariable::SubcatchSoilMoisture:
        return SWMM_OUT_SUBCATCH_SOIL_MOIST;
    default:
        return -1;
    }
}

/**
 * @param[in] v Variable enum/raw cast ordinal.
 * @return True for ordinals NodeDepth through NodeLateralInflow inclusive.
 */
bool isNodeVar(SWMMResultVariable v)
{
    return (v >= SWMMResultVariable::NodeDepth && v <= SWMMResultVariable::NodeLateralInflow);
}

/**
 * @param[in] v Variable enum/raw cast ordinal.
 * @return True for ordinals LinkFlow through LinkCapacity inclusive.
 */
bool isLinkVar(SWMMResultVariable v)
{
    return (v >= SWMMResultVariable::LinkFlow && v <= SWMMResultVariable::LinkCapacity);
}

/**
 * @param[in] v Variable enum/raw cast ordinal.
 * @return True for any ordinal at least SubcatchRunoff, including unsupported larger cast values.
 */
bool isSubcatchVar(SWMMResultVariable v)
{
    return (v >= SWMMResultVariable::SubcatchRunoff);
}

// ---------------------------------------------------------------------------
// Phase 2 (2026-05-25) — attribute string → SWMM_OUT_* code mappers used by
// the per-sublayer concurrent paint path. The strings are the values each
// sublayer's `style.attribute` Q_PROPERTY carries (e.g. "depth", "flow").
// Returns -1 for unknown attributes so callers can skip cleanly.
// ---------------------------------------------------------------------------

// Accept either the sublayer's short attribute form ("depth", "flow",
// "runoff") or the renderer's stringified SWMMResultVariable enum form
// ("NodeDepth", "LinkFlow", "SubcatchRunoff"). Both naming conventions
// flow into rebuildKindFeatureOverrides → it pulls classifyAttribute()
// from the per-kind renderer (CamelCase) while the legacy paint path
// pulls style.attribute() from FeatureSublayerStyle (lower-case). One
// table, both spellings, no broken lookups.
// Y2a — species attributes ("qual:<name>") resolve against the run's own
// species list, so the code is transient and the persisted token is the
// NAME (GUI plan D-G1). The species-aware overloads are what the layer
// calls; the bare forms stay for hydraulic-only call sites. Forward
// declarations because the hydraulic tables are defined below.
/**
 * @param[in] attr Exact case-sensitive short hydraulic key or matching stringified result enum; quality names require the species-aware overload.
 * @return Node hydraulic code or minus one for an unknown token. Pure lookup.
 */
int nodeOutCodeForAttribute(const QString &attr);
/**
 * @param[in] attr Exact case-sensitive short hydraulic key or matching stringified result enum; quality names require the species-aware overload.
 * @return Link hydraulic code or minus one for an unknown token. Pure lookup.
 */
int linkOutCodeForAttribute(const QString &attr);
/**
 * @param[in] attr Exact case-sensitive short hydraulic key or matching stringified result enum; quality names require the species-aware overload.
 * @return Subcatchment hydraulic code or minus one for an unknown token. Pure lookup.
 */
int subcatchOutCodeForAttribute(const QString &attr);

/**
 * @param[in] attr Exact persisted hydraulic key or qual:name species token.
 * @param[in] species Current output's ordered species identities; lookup resolves name rather than persisting a numeric slot.
 * @return Scope-specific transient quality code for a resolvable species, hydraulic mapping otherwise, or minus one on miss. No warning or file read occurs here.
 */
int nodeOutCodeForAttribute(const QString &attr, const QStringList &species)
{
    if (OpenSWMMVis::Species::isSpeciesAttribute(attr))
        return OpenSWMMVis::Species::speciesOutCode(attr, species, SWMM_OUT_NODE_POLLUT_BASE);
    return nodeOutCodeForAttribute(attr);
}

/**
 * @param[in] attr Exact persisted hydraulic key or qual:name species token.
 * @param[in] species Current output's ordered species identities; lookup resolves name rather than persisting a numeric slot.
 * @return Scope-specific transient quality code for a resolvable species, hydraulic mapping otherwise, or minus one on miss. No warning or file read occurs here.
 */
int linkOutCodeForAttribute(const QString &attr, const QStringList &species)
{
    if (OpenSWMMVis::Species::isSpeciesAttribute(attr))
        return OpenSWMMVis::Species::speciesOutCode(attr, species, SWMM_OUT_LINK_POLLUT_BASE);
    return linkOutCodeForAttribute(attr);
}

/**
 * @param[in] attr Exact persisted hydraulic key or qual:name species token.
 * @param[in] species Current output's ordered species identities; lookup resolves name rather than persisting a numeric slot.
 * @return Scope-specific transient quality code for a resolvable species, hydraulic mapping otherwise, or minus one on miss. No warning or file read occurs here.
 */
int subcatchOutCodeForAttribute(const QString &attr, const QStringList &species)
{
    if (OpenSWMMVis::Species::isSpeciesAttribute(attr))
        return OpenSWMMVis::Species::speciesOutCode(attr, species, SWMM_OUT_SUBCATCH_POLLUT_BASE);
    return subcatchOutCodeForAttribute(attr);
}

int nodeOutCodeForAttribute(const QString &attr)
{
    static const QHash<QString, int> kMap = {
        {QStringLiteral("depth"), SWMM_OUT_NODE_DEPTH},
        {QStringLiteral("head"), SWMM_OUT_NODE_HEAD},
        {QStringLiteral("volume"), SWMM_OUT_NODE_VOLUME},
        {QStringLiteral("inflow"), SWMM_OUT_NODE_TOTAL_INFLOW},
        {QStringLiteral("overflow"), SWMM_OUT_NODE_OVERFLOW},
        {QStringLiteral("lateralInflow"), SWMM_OUT_NODE_LATERAL_INFLOW},
        {QStringLiteral("NodeDepth"), SWMM_OUT_NODE_DEPTH},
        {QStringLiteral("NodeHead"), SWMM_OUT_NODE_HEAD},
        {QStringLiteral("NodeVolume"), SWMM_OUT_NODE_VOLUME},
        {QStringLiteral("NodeInflow"), SWMM_OUT_NODE_TOTAL_INFLOW},
        {QStringLiteral("NodeOverflow"), SWMM_OUT_NODE_OVERFLOW},
        {QStringLiteral("NodeLateralInflow"), SWMM_OUT_NODE_LATERAL_INFLOW},
    };
    return kMap.value(attr, -1);
}

int linkOutCodeForAttribute(const QString &attr)
{
    static const QHash<QString, int> kMap = {
        {QStringLiteral("flow"), SWMM_OUT_LINK_FLOW},
        {QStringLiteral("depth"), SWMM_OUT_LINK_DEPTH},
        {QStringLiteral("velocity"), SWMM_OUT_LINK_VELOCITY},
        {QStringLiteral("capacity"), SWMM_OUT_LINK_CAPACITY},
        {QStringLiteral("LinkFlow"), SWMM_OUT_LINK_FLOW},
        {QStringLiteral("LinkDepth"), SWMM_OUT_LINK_DEPTH},
        {QStringLiteral("LinkVelocity"), SWMM_OUT_LINK_VELOCITY},
        {QStringLiteral("LinkCapacity"), SWMM_OUT_LINK_CAPACITY},
    };
    return kMap.value(attr, -1);
}

int subcatchOutCodeForAttribute(const QString &attr)
{
    static const QHash<QString, int> kMap = {
        {QStringLiteral("runoff"), SWMM_OUT_SUBCATCH_RUNOFF},
        {QStringLiteral("infiltration"), SWMM_OUT_SUBCATCH_INFIL},
        {QStringLiteral("evaporation"), SWMM_OUT_SUBCATCH_EVAP},
        {QStringLiteral("snowDepth"), SWMM_OUT_SUBCATCH_SNOW_DEPTH},
        {QStringLiteral("rainfall"), SWMM_OUT_SUBCATCH_RAINFALL},
        {QStringLiteral("gwFlow"), SWMM_OUT_SUBCATCH_GW_FLOW},
        {QStringLiteral("gwElevation"), SWMM_OUT_SUBCATCH_GW_ELEV},
        {QStringLiteral("soilMoisture"), SWMM_OUT_SUBCATCH_SOIL_MOIST},
        {QStringLiteral("SubcatchRunoff"), SWMM_OUT_SUBCATCH_RUNOFF},
        {QStringLiteral("SubcatchInfiltration"), SWMM_OUT_SUBCATCH_INFIL},
        {QStringLiteral("SubcatchEvaporation"), SWMM_OUT_SUBCATCH_EVAP},
        {QStringLiteral("SubcatchSnowDepth"), SWMM_OUT_SUBCATCH_SNOW_DEPTH},
        {QStringLiteral("SubcatchRainfall"), SWMM_OUT_SUBCATCH_RAINFALL},
        {QStringLiteral("SubcatchGwFlow"), SWMM_OUT_SUBCATCH_GW_FLOW},
        {QStringLiteral("SubcatchGwElevation"), SWMM_OUT_SUBCATCH_GW_ELEV},
        {QStringLiteral("SubcatchSoilMoisture"), SWMM_OUT_SUBCATCH_SOIL_MOIST},
    };
    return kMap.value(attr, -1);
}

} // namespace

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

bool SWMMResultsLayer::drawsObject(SWMMModelLayer::Category cat, const QString &name) const
{
    auto *sub = featureSublayer(cat);
    if (!sub || !sub->isVisible() || sub->opacity() <= 0)
        return false;
    if (cat >= SWMMModelLayer::CatJunctions && cat <= SWMMModelLayer::CatDividers)
        return nodeOutputIndex(name) >= 0;
    if (cat >= SWMMModelLayer::CatConduits && cat <= SWMMModelLayer::CatOutlets)
        return linkOutputIndex(name) >= 0;
    if (cat == SWMMModelLayer::CatSubcatchments)
        return subcatchOutputIndex(name) >= 0;
    return false;
}

SWMMResultsLayer::RectHits SWMMResultsLayer::elementsInRect(double minX, double minY, double maxX,
                                                            double maxY) const
{
    RectHits hits;
    if (!isVisible() || opacity() <= 0 || !m_modelLayer || !outputHandle())
        return hits;
    auto engine = m_modelLayer->engine();
    // The categories follow the engine's node and link type order (CatJunctions + type,
    // CatConduits + type), as pickAt's geographic fallback reads them.
    for (const QString &name : m_modelLayer->nodesInRect(minX, minY, maxX, maxY)) {
        const int index = m_modelLayer->nodeIndex(name);
        int type = 0;
        if (index < 0 || swmm_node_get_type(engine, index, &type) != 0 || type < 0 || type > 3)
            continue;
        if (drawsObject(SWMMModelLayer::Category(int(SWMMModelLayer::CatJunctions) + type), name))
            hits.nodes.append(name);
    }
    for (const QString &name : m_modelLayer->linksInRect(minX, minY, maxX, maxY)) {
        const int index = m_modelLayer->linkIndex(name);
        int type = 0;
        if (index < 0 || swmm_link_get_type(engine, index, &type) != 0 || type < 0 || type > 4)
            continue;
        if (drawsObject(SWMMModelLayer::Category(int(SWMMModelLayer::CatConduits) + type), name))
            hits.links.append(name);
    }
    for (const QString &name : m_modelLayer->subcatchmentsInRect(minX, minY, maxX, maxY))
        if (drawsObject(SWMMModelLayer::CatSubcatchments, name))
            hits.subcatchments.append(name);
    return hits;
}

SWMMModelLayer::PickResult SWMMResultsLayer::pickAt(double mapX, double mapY,
                                                    double tolerance) const
{
    if (!isVisible() || opacity() <= 0 || !m_modelLayer || !outputHandle())
        return {};
    const auto visible = [this](SWMMModelLayer::Category cat, int index) {
        auto engine = m_modelLayer->engine();
        if (cat >= SWMMModelLayer::CatJunctions && cat <= SWMMModelLayer::CatDividers)
            return drawsObject(cat, QString::fromUtf8(swmm_node_id(engine, index)));
        if (cat >= SWMMModelLayer::CatConduits && cat <= SWMMModelLayer::CatOutlets)
            return drawsObject(cat, QString::fromUtf8(swmm_link_id(engine, index)));
        if (cat == SWMMModelLayer::CatSubcatchments)
            return drawsObject(cat, QString::fromUtf8(swmm_subcatch_id(engine, index)));
        return false;
    };
    auto hit = m_modelLayer->pickAt(mapX, mapY, tolerance, visible);
    // Geographic inverse projection can return -160 for a node authored
    // at 200 degrees. Match the forward-projected marker on those misses,
    // including when the underlying model layer is hidden.
    if (!hit.valid && m_modelLayer->srs() && m_modelLayer->srs()->isGeographic()) {
        double nearest = tolerance * tolerance;
        auto engine = m_modelLayer->engine();
        for (int index = 0; index < m_modelLayer->cachedNodeCount(); ++index) {
            int type = 0;
            if (swmm_node_get_type(engine, index, &type) != 0)
                continue;
            const auto cat = SWMMModelLayer::Category(int(SWMMModelLayer::CatJunctions) +
                                                      (type >= 0 && type < 4 ? type : 0));
            if (!visible(cat, index))
                continue;
            double x = 0, y = 0;
            if (!m_modelLayer->cachedNodeCoord(index, &x, &y) ||
                !m_modelLayer->transformLayerToCanvas(x, y, x, y))
                continue;
            const double distance = (x - mapX) * (x - mapX) + (y - mapY) * (y - mapY);
            if (!std::isfinite(distance) || distance >= nearest)
                continue;
            nearest = distance;
            hit = {true, cat, index, QString::fromUtf8(swmm_node_id(engine, index))};
        }
    }
    return hit;
}

SWMMResultsLayer::SWMMResultsLayer(const QString &resultsFilePath, class SWMMModelLayer *modelLayer,
                                   OpenSWMMVisWorkspace *parent)
    : OpenSWMMVisLayer(parent), m_resultsFilePath(resultsFilePath), m_modelLayer(modelLayer)
{
    setLayerType(OpenSWMMVisLayer::SWMMResultsLayer);
    setName(QStringLiteral("SWMM Results"));

    // Outputs take on the coordinate system of their input file: copy the
    // model layer's CRS so the Properties window reports a meaningful CRS
    // for results layers (instead of "(none)") and so any future
    // CRS-aware operation on the results layer reprojects correctly.
    // The drawn objects are the model's, so its extent is this layer's too
    // (Zoom to Layer), and both follow the model when they change.
    if (modelLayer) {
        followModelFrame_();
        m_modelFrameConnections = {
            connect(modelLayer, &OpenSWMMVisLayer::srsChanged, this,
                    &SWMMResultsLayer::followModelFrame_),
            connect(modelLayer, &OpenSWMMVisLayer::extentChanged, this,
                    &SWMMResultsLayer::followModelFrame_)};
    }

    m_colorRamp = RasterColorRamp::viridis(0.0, 1.0);

    // Slice BI Phase 8.13.6.3 — initialize the renderer eagerly so renderer()
    // never returns nullptr. The default is a GraduatedRenderer; the paint
    // loop (sub-phase 8.13.6.4) will later read from it instead of m_colorRamp.
    m_renderer = std::make_unique<OpenSWMM::Render::GraduatedRenderer>();

    // Auto-assign a profile-plot line color from the categorical palette,
    // cycled per instantiation so simultaneously-open result layers land
    // on visually-distinct colors without user intervention.
    static QAtomicInteger<int> s_counter{0};
    m_profileLineColor = CategoricalPalette::at(s_counter.fetchAndAddRelaxed(1));

    // Derive default per-source profile-plot pens & brushes from the
    // categorical color so two simultaneously-open layers render with
    // visually-distinct HGL/EGL passes without any user customization.
    // The dash patterns mirror the plot-level defaults on ProfilePlotOptions
    // (hglLinePen / eglLinePen / maxHglLinePen / maxEglLinePen), which the
    // profile dialog pushes onto every source when the user edits them:
    //   - HGL    : solid
    //   - EGL    : long-dash (12/6)
    //   - Max HGL: short-dash, thinner
    //   - Max EGL: short-dash, thinner
    const QColor &c = m_profileLineColor;
    {
        QPen p(c, 2.0, Qt::SolidLine);
        p.setCapStyle(Qt::FlatCap);
        m_profileHglLinePen = p;
    }
    m_profileHglFillBrush = QBrush(QColor(c.red(), c.green(), c.blue(), 110));
    {
        QPen p(c, 2.0, Qt::CustomDashLine);
        p.setDashPattern({12.0, 6.0});
        p.setCapStyle(Qt::FlatCap);
        m_profileEglLinePen = p;
    }
    {
        QPen p(c, 1.4, Qt::DashLine);
        p.setCapStyle(Qt::FlatCap);
        m_profileMaxHglLinePen = p;
    }
    m_profileMaxHglFillBrush = QBrush(QColor(c.red(), c.green(), c.blue(), 60));
    {
        QPen p(c, 1.4, Qt::DashLine);
        p.setCapStyle(Qt::FlatCap);
        m_profileMaxEglLinePen = p;
    }

    // Slice U-0 — granular per-Category sublayer mix. One FeatureSublayer
    // instance per SWMMModelLayer::Category (11 total). Each carries its
    // own archetype-appropriate style bag so every visual object type can
    // be styled independently. QObject parent-child ownership keeps each
    // sublayer alive for the layer's lifetime.
    struct KindSpec {
        SWMMModelLayer::Category cat;
        const char *idSuffix;
        const char *displayName;
        const char *defaultAttribute;
    };
    static const KindSpec kKindSpecs[] = {
        // Point archetypes (node kinds) — default attribute = depth.
        {SWMMModelLayer::CatJunctions, "junctions", QT_TR_NOOP("Junctions"), "depth"},
        {SWMMModelLayer::CatOutfalls, "outfalls", QT_TR_NOOP("Outfalls"), "depth"},
        {SWMMModelLayer::CatStorage, "storage", QT_TR_NOOP("Storage units"), "depth"},
        {SWMMModelLayer::CatDividers, "dividers", QT_TR_NOOP("Dividers"), "depth"},
        // Line archetypes (link kinds) — default attribute = flow.
        {SWMMModelLayer::CatConduits, "conduits", QT_TR_NOOP("Conduits"), "flow"},
        {SWMMModelLayer::CatPumps, "pumps", QT_TR_NOOP("Pumps"), "flow"},
        {SWMMModelLayer::CatOrifices, "orifices", QT_TR_NOOP("Orifices"), "flow"},
        {SWMMModelLayer::CatWeirs, "weirs", QT_TR_NOOP("Weirs"), "flow"},
        {SWMMModelLayer::CatOutlets, "outlets", QT_TR_NOOP("Outlets"), "flow"},
        // Polygon archetype — default attribute = runoff.
        {SWMMModelLayer::CatSubcatchments, "subcatchments", QT_TR_NOOP("Subcatchments"), "runoff"},
        // Marker-only (no result feed) — empty attribute, static.
        {SWMMModelLayer::CatRainGages, "raingages", QT_TR_NOOP("Rain gages"), ""},
    };
    for (const KindSpec &spec : kKindSpecs) {
        auto *s = new OpenSWMM::Render::FeatureSublayer(
            spec.cat, QStringLiteral("results.") + QString::fromLatin1(spec.idSuffix),
            tr(spec.displayName), this);
        if (s->featureStyle() && spec.defaultAttribute[0])
            s->featureStyle()->setAttribute(QString::fromLatin1(spec.defaultAttribute));
        m_featureSublayers[static_cast<int>(spec.cat)] = s;
    }

    // 2026-05-25 — sublayer invalidated → re-fetch results for the
    // current period and emit a layer repaint so the canvas re-runs
    // populateScene with the updated per-var cache. This is what makes
    // the layer-tree checkbox + sublayer style edits actually show/hide
    // overlays AND swap colored attributes live.
    auto wireRefresh = [this](OpenSWMM::Render::ISublayer *s) {
        if (!s)
            return;
        connect(s, &OpenSWMM::Render::ISublayer::invalidated, this, [this]() {
            if (m_handle && m_totalSteps > 0)
                fetchResultsForStep(m_currentStep);
            // Slice §Y.2 — sublayer invalidation covers visibility
            // toggles + style + attribute changes; any of those can
            // alter the set of items the next paint produces, so
            // the cached scene is no longer authoritative.
            escalateSceneDirty(SceneDirty::Structural);
            emit repaintRequested();
        });
    };
    for (auto *s : m_featureSublayers)
        wireRefresh(s);
    // 3D globe viewer (owner 2026-12-09): the water in the pipes and the dashed grade line over
    // surcharged crowns (static; the 2D renderers draw nothing for it), before the cones' row.
    m_pipeFullnessSublayer =
        new OpenSWMM::Render::PipeFullnessSublayer(QStringLiteral("results.pipeFullness3d"), this);
    connect(m_pipeFullnessSublayer, &OpenSWMM::Render::ISublayer::invalidated, this,
            &SWMMResultsLayer::repaintRequested);
    // 3D globe viewer R40: the cones the 3D view stands on surcharged nodes (static; the 2D
    // renderers draw nothing for it). Its toggles repaint, so a shown 3D view hears them.
    m_surchargeSublayer =
        new OpenSWMM::Render::SurchargeSublayer(QStringLiteral("results.surcharge3d"), this);
    connect(m_surchargeSublayer, &OpenSWMM::Render::ISublayer::invalidated, this,
            &SWMMResultsLayer::repaintRequested);

    // Output picks share the source model's typed selection. Refresh the
    // output itself even when that model is hidden beneath the results.
    auto refreshSelection = [this]() {
        escalateSceneDirty(SceneDirty::Values);
        emit repaintRequested();
    };
    if (m_modelLayer)
        connect(m_modelLayer, &SWMMModelLayer::selectionChanged, this, refreshSelection);
    connect(
        PreferencesManager::instance(), &PreferencesManager::preferenceChanged, this,
        [refreshSelection](const QString &group, const QString &key) {
            if (group == QLatin1String("Selection") &&
                (key.startsWith(QLatin1String("Pen/")) || key.startsWith(QLatin1String("Brush/"))))
                refreshSelection();
        });

    // Slice Z.7a / gap A1.1 — per-frame rebinning. Connected here (not in
    // buildRuleListLazy) so PerFrameAutoStretch works on projects restored
    // from .oswp even when the symbology dialog — and therefore the lazy
    // rule-list mirror — was never opened. rebinDynamicRulesIfNeeded()
    // drives off m_kindRenderers directly, so no rule list is required.
    connect(this, &SWMMResultsLayer::currentTimeStepChanged, this,
            [this](int) { rebinDynamicRulesIfNeeded(); });
}

QList<OpenSWMM::Render::ISublayer *> SWMMResultsLayer::sublayers() const
{
    // Paint order (bottom-up): polygons → lines → point markers. RainGages
    // paint on top of everything else since they're informational glyphs.
    // After Slice GUI-2026-05-30 §2 the user can reorder via the layer tree,
    // so the order is cached in m_sublayerOrder and seeded once with the
    // archetype default below.
    if (m_sublayerOrder.isEmpty() && property("traceStoredRunId").toString().isEmpty()) {
        static const SWMMModelLayer::Category kOrder[] = {
            SWMMModelLayer::CatSubcatchments, SWMMModelLayer::CatConduits,
            SWMMModelLayer::CatPumps,         SWMMModelLayer::CatOrifices,
            SWMMModelLayer::CatWeirs,         SWMMModelLayer::CatOutlets,
            SWMMModelLayer::CatJunctions,     SWMMModelLayer::CatOutfalls,
            SWMMModelLayer::CatStorage,       SWMMModelLayer::CatDividers,
            SWMMModelLayer::CatRainGages,
        };
        for (auto c : kOrder)
            if (auto *s = m_featureSublayers[static_cast<int>(c)])
                m_sublayerOrder.append(s);
        if (m_pipeFullnessSublayer)
            m_sublayerOrder.append(m_pipeFullnessSublayer); // 3D only: nothing in 2D
        if (m_surchargeSublayer)
            m_sublayerOrder.append(m_surchargeSublayer); // 3D only (R40): nothing in 2D
    }
    return m_sublayerOrder;
}

void SWMMResultsLayer::addAnalysisSublayer(OpenSWMM::Render::ISublayer *sub)
{
    (void)sublayers();
    if (!sub || m_sublayerOrder.contains(sub))
        return;
    sub->setParent(this);
    m_sublayerOrder.append(sub);
    connect(this, &OpenSWMMVisLayer::visibilityChanged, sub, [this] {
        m_sceneDirty = SceneDirty::Structural;
        emit repaintRequested();
    });
    connect(sub, &OpenSWMM::Render::ISublayer::invalidated, this, [this] {
        m_sceneDirty = SceneDirty::Structural;
        emit repaintRequested();
    });
    m_sceneDirty = SceneDirty::Structural;
    emit childrenChanged();
    emit repaintRequested();
}
void SWMMResultsLayer::takeAnalysisSublayer(OpenSWMM::Render::ISublayer *sub)
{
    if (!m_sublayerOrder.removeOne(sub))
        return;
    disconnect(sub, nullptr, this, nullptr);
    disconnect(this, nullptr, sub, nullptr);
    m_sceneDirty = SceneDirty::Structural;
    emit childrenChanged();
    emit repaintRequested();
}

bool SWMMResultsLayer::moveSublayer(int from, int to)
{
    (void)sublayers(); // force lazy seed
    if (from < 0 || from >= m_sublayerOrder.size() || to < 0 || to >= m_sublayerOrder.size() ||
        from == to)
        return false;
    m_sublayerOrder.move(from, to);
    emit repaintRequested();
    return true;
}

OpenSWMM::Render::FeatureSublayer *
SWMMResultsLayer::featureSublayer(SWMMModelLayer::Category c) const
{
    const int idx = static_cast<int>(c);
    if (idx < 0 || idx >= SWMMModelLayer::NumCategories)
        return nullptr;
    return m_featureSublayers[idx];
}

double SWMMResultsLayer::featureSizeOverride(SWMMModelLayer::Category c, int row) const
{
    const int idx = static_cast<int>(c);
    if (idx < 0 || idx >= SWMMModelLayer::NumCategories)
        return -1.0;
    return m_kindFeatureSizes[idx].value(row, -1.0);
}

int SWMMResultsLayer::featureShapeOverride(SWMMModelLayer::Category c, int row) const
{
    const int idx = static_cast<int>(c);
    if (idx < 0 || idx >= SWMMModelLayer::NumCategories)
        return -1;
    return m_kindFeatureShapes[idx].value(row, -1);
}

int SWMMResultsLayer::featureDashOverride(SWMMModelLayer::Category c, int row) const
{
    const int idx = static_cast<int>(c);
    if (idx < 0 || idx >= SWMMModelLayer::NumCategories)
        return -1;
    return m_kindFeatureDashes[idx].value(row, -1);
}

QColor SWMMResultsLayer::featureColorOverride(SWMMModelLayer::Category c, int row) const
{
    const int idx = static_cast<int>(c);
    if (idx < 0 || idx >= SWMMModelLayer::NumCategories || !m_kindUsesOverrides[idx])
        return {};
    return m_kindFeatureColors[idx].value(row);
}

double SWMMResultsLayer::featureWidthOverride(SWMMModelLayer::Category c, int row) const
{
    const int idx = static_cast<int>(c);
    if (idx < 0 || idx >= SWMMModelLayer::NumCategories)
        return -1.0;
    return m_kindFeatureWidths[idx].value(row, -1.0);
}

std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>> SWMMResultsLayer::styleSubjects()
{
    std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>> out;
    // One subject per Category — grouped into archetype sections so the
    // dialog can present them as nested tabs ("Nodes" → Junctions/Outfalls/
    // Storage/Dividers, "Links" → Conduits/Pumps/Orifices/Weirs/Outlets,
    // "Areas" → Subcatchments, "Other" → RainGages).
    auto archetypeSection = [](SWMMModelLayer::Category c) -> QString {
        switch (c) {
        case SWMMModelLayer::CatJunctions:
        case SWMMModelLayer::CatOutfalls:
        case SWMMModelLayer::CatStorage:
        case SWMMModelLayer::CatDividers:
            return QStringLiteral("Nodes");
        case SWMMModelLayer::CatConduits:
        case SWMMModelLayer::CatPumps:
        case SWMMModelLayer::CatOrifices:
        case SWMMModelLayer::CatWeirs:
        case SWMMModelLayer::CatOutlets:
            return QStringLiteral("Links");
        case SWMMModelLayer::CatSubcatchments:
            return QStringLiteral("Areas");
        case SWMMModelLayer::CatRainGages:
            return QStringLiteral("Other");
        default:
            return QStringLiteral("Other");
        }
    };

    for (int i = 0; i < SWMMModelLayer::NumCategories; ++i) {
        auto *sub = m_featureSublayers[i];
        if (!sub || !sub->style())
            continue;
        out.push_back(std::make_unique<openswmmvis::ui::LayerStyleSubject>(
            sub->displayName(), sub->style(), sub->id(),
            archetypeSection(static_cast<SWMMModelLayer::Category>(i))));
    }
    for (auto *sub : sublayers())
        if (dynamic_cast<openswmmvis::trace::TraceSublayer *>(sub))
            out.push_back(std::make_unique<openswmmvis::ui::LayerStyleSubject>(
                sub->displayName(), sub->style(), sub->id(), tr("Analyses")));
    return out;
}

void SWMMResultsLayer::followModelFrame_()
{
    if (!m_modelLayer)
        return;
    // Deep copy: this layer owns its CRS independently of the model layer's lifetime.
    if (const auto *modelSrs = m_modelLayer->srs(); modelSrs && !(srs() && srs()->equals(*modelSrs)))
        setSRS(new SpatialReferenceSystem(*modelSrs, this), /*ownsSRS=*/true);
    if (m_modelLayer->extent() != extent())
        setExtent(m_modelLayer->extent());
}

void SWMMResultsLayer::detachModelFrame()
{
    for (const auto &connection : std::as_const(m_modelFrameConnections))
        disconnect(connection);
    m_modelFrameConnections.clear();
}

SWMMResultsLayer::~SWMMResultsLayer()
{
    closeResults();

    if (m_transform) {
        OCTDestroyCoordinateTransformation(
            reinterpret_cast<OGRCoordinateTransformationH>(m_transform));
        m_transform = nullptr;
    }
}

SWMMModelLayer *SWMMResultsLayer::modelLayer() const
{
    return m_modelLayer;
}

// ---------------------------------------------------------------------------
// Results file
// ---------------------------------------------------------------------------

QString SWMMResultsLayer::resultsFilePath() const
{
    // Absolute path so the Properties window shows the full on-disk
    // location of the .out file.
    return m_resultsFilePath.isEmpty() ? m_resultsFilePath
                                       : QFileInfo(m_resultsFilePath).absoluteFilePath();
}

QString SWMMResultsLayer::reportFilePath() const
{
    return m_reportFilePath.isEmpty() ? m_reportFilePath
                                      : QFileInfo(m_reportFilePath).absoluteFilePath();
}

QString SWMMResultsLayer::sourceDescription() const
{
    const QString p = resultsFilePath();
    return p.isEmpty() ? tr("(no results file)") : p;
}

QVector<QPair<QString, QString>> SWMMResultsLayer::extendedMetadata() const
{
    QVector<QPair<QString, QString>> md;

    const QString rpt = reportFilePath();
    if (!rpt.isEmpty())
        md.append({tr("Report file"), rpt});

    const QDateTime start = startDateTime();
    const QDateTime end = endDateTime();
    if (start.isValid() && end.isValid())
        md.append({tr("Time range"), QStringLiteral("%1 → %2").arg(start.toString(Qt::ISODate),
                                                                   end.toString(Qt::ISODate))});

    const int step = reportStepSeconds();
    if (step > 0)
        md.append({tr("Report step"), QStringLiteral("%1 s").arg(step)});

    return md;
}

void SWMMResultsLayer::setReportFilePath(const QString &path)
{
    m_reportFilePath = path;
}

QString SWMMResultsLayer::scenarioName() const
{
    return m_scenarioName;
}

void SWMMResultsLayer::setScenarioName(const QString &name)
{
    if (m_scenarioName == name)
        return;
    m_scenarioName = name;
    emit scenarioNameChanged(name);
}

QColor SWMMResultsLayer::profileLineColor() const
{
    return m_profileLineColor;
}

void SWMMResultsLayer::setProfileLineColor(const QColor &color)
{
    if (m_profileLineColor == color)
        return;
    m_profileLineColor = color;
    emit profileLineColorChanged(color);
}

// ---------------------------------------------------------------------------
// Per-source profile-plot style accessors.
//
// The constructor derives sensible defaults from m_profileLineColor.  These
// setters do NOT auto-update on profileLineColor changes — once the user
// customizes a pen, it stays put.  Callers that want the "follow the
// categorical color" behavior should call setProfileLineColor and then
// also reset each pen explicitly.
// ---------------------------------------------------------------------------

QPen SWMMResultsLayer::profileHglLinePen() const
{
    return m_profileHglLinePen;
}
QBrush SWMMResultsLayer::profileHglFillBrush() const
{
    return m_profileHglFillBrush;
}
QPen SWMMResultsLayer::profileEglLinePen() const
{
    return m_profileEglLinePen;
}
QPen SWMMResultsLayer::profileMaxHglLinePen() const
{
    return m_profileMaxHglLinePen;
}
QBrush SWMMResultsLayer::profileMaxHglFillBrush() const
{
    return m_profileMaxHglFillBrush;
}
QPen SWMMResultsLayer::profileMaxEglLinePen() const
{
    return m_profileMaxEglLinePen;
}

void SWMMResultsLayer::setProfileHglLinePen(const QPen &pen)
{
    if (m_profileHglLinePen == pen)
        return;
    m_profileHglLinePen = pen;
    emit profileStyleChanged();
}
void SWMMResultsLayer::setProfileHglFillBrush(const QBrush &brush)
{
    if (m_profileHglFillBrush == brush)
        return;
    m_profileHglFillBrush = brush;
    emit profileStyleChanged();
}
void SWMMResultsLayer::setProfileEglLinePen(const QPen &pen)
{
    if (m_profileEglLinePen == pen)
        return;
    m_profileEglLinePen = pen;
    emit profileStyleChanged();
}
void SWMMResultsLayer::setProfileMaxHglLinePen(const QPen &pen)
{
    if (m_profileMaxHglLinePen == pen)
        return;
    m_profileMaxHglLinePen = pen;
    emit profileStyleChanged();
}
void SWMMResultsLayer::setProfileMaxHglFillBrush(const QBrush &brush)
{
    if (m_profileMaxHglFillBrush == brush)
        return;
    m_profileMaxHglFillBrush = brush;
    emit profileStyleChanged();
}
void SWMMResultsLayer::setProfileMaxEglLinePen(const QPen &pen)
{
    if (m_profileMaxEglLinePen == pen)
        return;
    m_profileMaxEglLinePen = pen;
    emit profileStyleChanged();
}

// ---------------------------------------------------------------------------
// QSettings persistence helpers
//
// Stored as QVariants of QPen / QBrush — Qt's metatype machinery wires
// the QDataStream operators automatically, so color, width, dash style,
// dash pattern and brush color all round-trip.
// ---------------------------------------------------------------------------

void SWMMResultsLayer::writeProfileStyle(QSettings &settings) const
{
    settings.setValue(QStringLiteral("profileHglLinePen"),
                      QVariant::fromValue(m_profileHglLinePen));
    settings.setValue(QStringLiteral("profileHglFillBrush"),
                      QVariant::fromValue(m_profileHglFillBrush));
    settings.setValue(QStringLiteral("profileEglLinePen"),
                      QVariant::fromValue(m_profileEglLinePen));
    settings.setValue(QStringLiteral("profileMaxHglLinePen"),
                      QVariant::fromValue(m_profileMaxHglLinePen));
    settings.setValue(QStringLiteral("profileMaxHglFillBrush"),
                      QVariant::fromValue(m_profileMaxHglFillBrush));
    settings.setValue(QStringLiteral("profileMaxEglLinePen"),
                      QVariant::fromValue(m_profileMaxEglLinePen));
    // profileEglFillBrush / profileMaxEglFillBrush removed (no physical
    // meaning) — legacy keys, if any, are silently ignored by readProfileStyle.
}

void SWMMResultsLayer::readProfileStyle(QSettings &settings)
{
    auto applyPen = [&](const QString &key, void (SWMMResultsLayer::*setter)(const QPen &)) {
        if (!settings.contains(key))
            return;
        const QVariant v = settings.value(key);
        if (!v.canConvert<QPen>())
            return;
        (this->*setter)(v.value<QPen>());
    };
    auto applyBrush = [&](const QString &key, void (SWMMResultsLayer::*setter)(const QBrush &)) {
        if (!settings.contains(key))
            return;
        const QVariant v = settings.value(key);
        if (!v.canConvert<QBrush>())
            return;
        (this->*setter)(v.value<QBrush>());
    };
    applyPen(QStringLiteral("profileHglLinePen"), &SWMMResultsLayer::setProfileHglLinePen);
    applyBrush(QStringLiteral("profileHglFillBrush"), &SWMMResultsLayer::setProfileHglFillBrush);
    applyPen(QStringLiteral("profileEglLinePen"), &SWMMResultsLayer::setProfileEglLinePen);
    applyPen(QStringLiteral("profileMaxHglLinePen"), &SWMMResultsLayer::setProfileMaxHglLinePen);
    applyBrush(QStringLiteral("profileMaxHglFillBrush"),
               &SWMMResultsLayer::setProfileMaxHglFillBrush);
    applyPen(QStringLiteral("profileMaxEglLinePen"), &SWMMResultsLayer::setProfileMaxEglLinePen);
}

namespace
{
// Legacy output headers store the report interval as an integer number of
// seconds. For fractional intervals the recorded period timestamps retain the
// actual clock, even though the header interval is zero.
int recordedPeriodForTime(SWMM_Output handle, int count, const QDateTime &time, bool asOf)
{
    if (!handle || count <= 0 || !time.isValid())
        return 0;
    const auto at = [handle](int period) {
        double value = 0;
        if (swmm_output_get_period_time(handle, period, &value) != 0)
            return QDateTime{};
        return openswmmvis::core::swmmReportDateTimeToQDateTime(value);
    };
    int lo = 0, hi = count;
    while (lo < hi) {
        const int mid = lo + (hi - lo) / 2;
        const auto stamp = at(mid);
        if (!stamp.isValid())
            return 0;
        if (stamp <= time)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (asOf || lo == count)
        return std::max(0, lo - 1);
    if (lo == 0)
        return 0;
    const auto before = at(lo - 1), after = at(lo);
    if (!before.isValid() || !after.isValid())
        return 0;
    return before.msecsTo(time) < time.msecsTo(after) ? lo - 1 : lo;
}
}

int SWMMResultsLayer::periodIndexForDateTime(const QDateTime &dt) const
{
    // Snap the requested time to this layer's report-step grid.  Clamped to
    // [0, totalSteps - 1] so the result is always a valid index even when
    // `dt` lies outside the simulated range — secondary layers fed a
    // primary-layer time will then render their nearest-available period.
    //
    // 2026-07-19 — grid origin is the REPORTED start (period 0's time),
    // not the simulation start: period_time(k) = reportedStart +
    // k * reportStep. Anchoring on the simulation start mapped period 0's
    // exact time to index 1 (off-by-one) whenever the first frame sits a
    // report step (or a whole REPORT_START offset) after START_DATE.
    const QDateTime origin = reportedStartDateTime();
    if (m_reportStepSec <= 0)
        return recordedPeriodForTime(m_handle, m_totalSteps, dt, false);
    if (m_totalSteps <= 0 || !origin.isValid())
        return 0;
    const qint64 offsetMs = origin.msecsTo(dt);
    const double periodF =
        static_cast<double>(offsetMs) / (static_cast<double>(m_reportStepSec) * 1000.0);
    int period = static_cast<int>(std::lround(periodF));
    if (period < 0)
        period = 0;
    if (period >= m_totalSteps)
        period = m_totalSteps - 1;
    return period;
}

int SWMMResultsLayer::periodIndexForDateTimeAsOf(const QDateTime &dt) const
{
    // Causal floor: the latest report step at or before dt. A small epsilon
    // absorbs sub-step rounding so an exact-grid time lands on its own step
    // rather than the previous one.
    //
    // 2026-07-19 — same reported-start origin as periodIndexForDateTime();
    // see the comment there.
    const QDateTime origin = reportedStartDateTime();
    if (m_reportStepSec <= 0)
        return recordedPeriodForTime(m_handle, m_totalSteps, dt, true);
    if (m_totalSteps <= 0 || !origin.isValid())
        return 0;
    const qint64 offsetMs = origin.msecsTo(dt);
    const double periodF =
        static_cast<double>(offsetMs) / (static_cast<double>(m_reportStepSec) * 1000.0);
    int period = static_cast<int>(std::floor(periodF + 1e-6));
    if (period < 0)
        period = 0;
    if (period >= m_totalSteps)
        period = m_totalSteps - 1;
    return period;
}

SWMM_Output SWMMResultsLayer::outputHandle() const
{
    return m_handle;
}

int SWMMResultsLayer::nodeOutputIndex(const QString &name) const
{
    return m_nodeOutputIdx.value(name, -1);
}

int SWMMResultsLayer::linkOutputIndex(const QString &name) const
{
    return m_linkOutputIdx.value(name, -1);
}

int SWMMResultsLayer::subcatchOutputIndex(const QString &name) const
{
    return m_subcatchOutputIdx.value(name, -1);
}

int SWMMResultsLayer::subcatchOutCode(const QString &attribute) const
{
    return attribute.isEmpty() ? -1 : subcatchOutCodeForAttribute(attribute, speciesNames());
}

std::optional<QPair<double, double>> SWMMResultsLayer::subcatchRunRange(int code)
{
    if (code < 0 || !m_handle || m_totalSteps <= 0)
        return std::nullopt;
    // While the scan runs ensureSubcatchAttributeRange answers {0, 1}: never that placeholder.
    ensureSubcatchAttributeRange(code);
    const auto it = m_subcatchAttributeRange.constFind(code);
    if (it == m_subcatchAttributeRange.constEnd())
        return std::nullopt;
    return it.value();
}

int SWMMResultsLayer::flowUnits() const
{
    return m_handle ? swmm_output_get_flow_units(m_handle) : -1;
}

void SWMMResultsLayer::setStaleReason(const QString &reason)
{
    if (reason == m_staleReason)
        return;
    m_staleReason = reason;
    emit staleReasonChanged();
}

bool SWMMResultsLayer::openResults(QList<QString> &warnings, QList<QString> &errors)
{
    // Synchronous open — the shared post-open work lives in finishOpen() so the
    // async path (openResultsAsync) can run swmm_output_open on a worker and
    // reuse the exact same adoption logic here.
    QElapsedTimer openTimer;
    openTimer.start();

    const QPointer<SWMMResultsLayer> self(this);
    const auto generation = beginResultsOpen();
    if (!self || generation != m_sourceGeneration)
        return false;

    if (!QFile::exists(m_resultsFilePath)) {
        errors.append(QStringLiteral("Results file not found: ") + m_resultsFilePath);
        completeResultsOpen(errors.last());
        if (!self || generation != m_sourceGeneration)
            return false;
        emit resultsError(errors.last());
        return false;
    }

    m_handle = swmm_output_open(m_resultsFilePath.toUtf8().constData());
    if (!m_handle) {
        errors.append(QStringLiteral("Failed to open results file: ") + m_resultsFilePath);
        completeResultsOpen(errors.last());
        if (!self || generation != m_sourceGeneration)
            return false;
        emit resultsError(errors.last());
        return false;
    }
    m_adoptedSourcePath = resultsFilePath();

    return finishOpen(openTimer.elapsed(), warnings, errors);
}

bool SWMMResultsLayer::openResultsLive(QList<QString> &errors)
{
    // Tail a .out the engine is still writing (LIVE_1D_RESULTS_PLAN_V2 §4.1).
    // swmm_output_open_live parses the header forward and counts whole
    // periods from the file size; refreshLive() re-counts on demand. Fails
    // quietly (return false, no resultsError) while the header is not yet
    // on disk so the caller can simply retry on the next progress tick.
    QElapsedTimer openTimer;
    openTimer.start();

    const QPointer<SWMMResultsLayer> self(this);
    const auto generation = beginResultsOpen();
    if (!self || generation != m_sourceGeneration)
        return false;

    if (!QFile::exists(m_resultsFilePath)) {
        completeResultsOpen();
        return false;
    }

    m_handle = swmm_output_open_live(m_resultsFilePath.toUtf8().constData());
    if (!m_handle) {
        completeResultsOpen();
        return false;
    }
    m_adoptedSourcePath = resultsFilePath();

    m_live = true;
    QList<QString> warnings;
    return finishOpen(openTimer.elapsed(), warnings, errors);
}

int SWMMResultsLayer::refreshLive()
{
    if (!m_handle || !m_live)
        return m_totalSteps;

    int periods = 0;
    if (swmm_output_refresh(m_handle, &periods) != 0)
        return m_totalSteps;
    const bool finalized = (swmm_output_is_live(m_handle) == 0);

    const int oldSteps = m_totalSteps;
    if (periods > oldSteps) {
        m_totalSteps = periods;

        // The reported origin is only knowable once period 0 exists.
        if (oldSteps == 0) {
            double reportedStartJulian = 0.0;
            swmm_output_get_period_time(m_handle, 0, &reportedStartJulian);
            m_reportedStartDateTime =
                openswmmvis::core::swmmReportDateTimeToQDateTime(reportedStartJulian);
        }
        double endJulian = 0.0;
        swmm_output_get_period_time(m_handle, m_totalSteps - 1, &endJulian);
        m_endDateTime = openswmmvis::core::swmmReportDateTimeToQDateTime(endJulian);

        // Whole-file aggregates are stale the moment a period is appended.
        // Per-step result buffers are keyed by step and stay valid. Scans in
        // flight read fewer periods: drop them and let the next draw rescan.
        m_nodeAttributeRange.clear();
        m_linkAttributeRange.clear();
        m_subcatchAttributeRange.clear();
        ++m_rangeScanEpoch;
        m_nodeRangePending.clear();
        m_linkRangePending.clear();
        m_subcatchRangePending.clear();
        m_linkStats.clear();
        m_subcatchStats.clear();
        m_nodeStats.clear();

        if (oldSteps == 0) {
            // First data: the open-time prefetch had nothing to fetch.
            m_currentStep = 0;
            fetchResultsForStep(0);
            escalateSceneDirty(SceneDirty::Structural);
        }

        emit totalTimeStepsChanged(m_totalSteps);
        emit periodsAppended(oldSteps, m_totalSteps - oldSteps);
        if (oldSteps == 0) {
            emit currentTimeStepChanged(m_currentStep);
            emit currentDateTimeChanged(currentDateTime());
        }
    }

    if (finalized) {
        m_live = false;
        emit resultsFinalized();
    }
    return m_totalSteps;
}

bool SWMMResultsLayer::finishOpen(qint64 msOpen, QList<QString> &warnings, QList<QString> &errors)
{
    const QPointer<SWMMResultsLayer> self(this);
    const auto generation = m_sourceGeneration;
    // Y2b-3: a new run may carry species the old one missed (or vice
    // versa) — the warn-once ledger starts fresh.
    m_speciesMissWarner.reset();
    Q_UNUSED(warnings)

    // Everything after swmm_output_open — runs on the GUI thread (touches
    // renderers + emits repaints/signals). m_handle is already the newly-opened
    // handle. Own timer covers the header read + id-map build + period-0 fetch.
    QElapsedTimer loadTimer;
    loadTimer.start();

    m_totalSteps = swmm_output_get_period_count(m_handle);
    m_reportStepSec = swmm_output_get_report_step(m_handle);

    // A live open may legitimately see zero periods (header on disk, first
    // report step not yet flushed); refreshLive() fills the time range in.
    if (m_totalSteps <= 0 && !m_live) {
        errors.append(QStringLiteral("Results file contains no output periods."));
        clearResults();
        completeResultsOpen(errors.last());
        if (!self || generation != m_sourceGeneration)
            return false;
        emit resultsError(errors.last());
        return false;
    }

    // Simulation start datetime from the .out header (START_DATE — NOT
    // period 0's report time; the old comment here was misleading).
    double startJulian = 0.0;
    swmm_output_get_start_date(m_handle, &startJulian);
    m_startDateTime = openswmmvis::core::swmmDateTimeToMilliseconds(startJulian);

    // 2026-07-19 — reported data origin: period 0's report time. This is
    // where the data frames actually begin (reportStart + reportStep),
    // possibly well after START_DATE when the model sets REPORT_START.
    // Feeds reportedStartDateTime(), which anchors the animation slider
    // span and the period-index grid so the slider's left edge is frame 0
    // instead of a dead zone.
    double reportedStartJulian = startJulian;
    if (m_totalSteps > 0)
        swmm_output_get_period_time(m_handle, 0, &reportedStartJulian);
    m_reportedStartDateTime = openswmmvis::core::swmmReportDateTimeToQDateTime(reportedStartJulian);

    // End datetime from last period time.
    double endJulian = reportedStartJulian;
    if (m_totalSteps > 0)
        swmm_output_get_period_time(m_handle, m_totalSteps - 1, &endJulian);
    m_endDateTime = openswmmvis::core::swmmReportDateTimeToQDateTime(endJulian);

    const qint64 msMeta = loadTimer.elapsed(); // header scalars read

    // Build name → output-index maps for fast lookup during rendering.
    buildOutputIdMaps();
    const qint64 msMaps = loadTimer.elapsed() - msMeta;

    // Gap A2.1 — eager per-kind renderers. Install an archetype-seeded
    // Graduated default for every result-bearing kind that doesn't already
    // carry one (kinds restored from .oswp keep theirs; the serializer
    // re-applies after open either way). The renderer-driven override-cache
    // path thereby becomes the only paint path; the legacy m_colorRamp
    // branch survives only as the data-missing fallback. RainGages carry
    // no result feed, so they keep their lazy (null) slot.
    for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i) {
        const auto c = static_cast<SWMMModelLayer::Category>(i);
        if (c == SWMMModelLayer::CatRainGages)
            continue;
        if (!kindRenderer(c))
            setKindRenderer(c, makeDefaultKindRenderer(c));
    }

    // Pre-fetch results for period 0. (Runs after the eager-renderer
    // install so the fetch collects each renderer's classify attribute and
    // the trailing rebuildAllActiveKindFeatureOverrides sees real data.)
    m_currentStep = 0;
    if (m_totalSteps > 0)
        fetchResultsForStep(0);
    const qint64 msFetch = loadTimer.elapsed() - msMeta - msMaps;

    // Slice §Y.2 — new results file: every cached item from any previous
    // file is stale. Force structural rebuild on the next refreshScene.
    escalateSceneDirty(SceneDirty::Structural);

    emit totalTimeStepsChanged(m_totalSteps);
    if (!self || generation != m_sourceGeneration)
        return false;
    emit currentTimeStepChanged(m_currentStep);
    if (!self || generation != m_sourceGeneration)
        return false;
    emit currentDateTimeChanged(currentDateTime());
    if (!self || generation != m_sourceGeneration)
        return false;
    emit resultsOpened();
    if (!self || generation != m_sourceGeneration)
        return false;

    qCInfo(lcLoadResults).noquote()
        << QStringLiteral("%1: %2 periods — open (ms): output_open=%3 header=%4 "
                          "id_maps=%5 prefetch_step0=%6 total=%7")
               .arg(QFileInfo(m_resultsFilePath).fileName())
               .arg(m_totalSteps)
               .arg(msOpen)
               .arg(msMeta)
               .arg(msMaps)
               .arg(msFetch)
               .arg(msOpen + loadTimer.elapsed());

    completeResultsOpen();
    return self && generation == m_sourceGeneration && m_handle;
}

void SWMMResultsLayer::openResultsAsync()
{
    // Moves the blocking swmm_output_open (file + header/index parse — the
    // part that scales with .out size) onto a worker; the renderer install +
    // period-0 fetch + emits stay on the GUI thread in finishOpen(). Fires
    // resultsOpenFinished(bool) when done. If the layer dies mid-open the
    // finished handler closes the orphaned handle.
    const QString path = m_resultsFilePath;
    const bool missing = !QFile::exists(path);
    const QPointer<SWMMResultsLayer> self(this);
    const auto generation = beginResultsOpen(missing);
    if (!self || generation != m_sourceGeneration)
        return;
    if (missing) {
        const QString message = QStringLiteral("Results file not found: ") + path;
        completeResultsOpen(message);
        if (!self || generation != m_sourceGeneration)
            return;
        emit resultsError(message);
        if (self && generation == m_sourceGeneration)
            emit resultsOpenFinished(false);
        return;
    }

    /** @brief Close a prepared reader unless the current GUI generation adopts it. */
    struct PreparedOutput {
        SWMM_Output handle = nullptr; ///< Exclusively released into the live layer on adoption.
        ~PreparedOutput()
        {
            if (handle)
                swmm_output_close(handle);
        }
    };
    /** @brief Copyable future value with shared RAII ownership of a prepared handle. */
    struct HandleOpen {
        std::shared_ptr<PreparedOutput> output = std::make_shared<PreparedOutput>();
        qint64 msOpen = 0; ///< Blocking output-open elapsed time, excluding GUI adoption.
    };
    auto *watcher = new QFutureWatcher<HandleOpen>();
    QObject::connect(watcher, &QFutureWatcherBase::finished, watcher,
                     [watcher, self, path, generation]() {
        HandleOpen r = watcher->result();
        watcher->deleteLater();
        if (!self || generation != self->m_sourceGeneration)
            return;
        if (!r.output->handle) {
            const QString message = QStringLiteral("Failed to open results file: ") + path;
            self->completeResultsOpen(message);
            if (!self || generation != self->m_sourceGeneration)
                return;
            emit self->resultsError(message);
            if (self && generation == self->m_sourceGeneration)
                emit self->resultsOpenFinished(false);
            return;
        }
        self->m_handle = std::exchange(r.output->handle, nullptr);
        self->m_adoptedSourcePath = self->resultsFilePath();
        QList<QString> w, e;
        const bool ok = self->finishOpen(r.msOpen, w, e);
        if (self && generation == self->m_sourceGeneration)
            emit self->resultsOpenFinished(ok);
    });
    watcher->setFuture(QtConcurrent::run([path]() {
        HandleOpen r;
        QElapsedTimer t;
        t.start();
        r.output->handle = swmm_output_open(path.toUtf8().constData());
        r.msOpen = t.elapsed();
        return r;
    }));
}

openswmmvis::io::LidStateFrame SWMMResultsLayer::lidStateAt(const QDateTime &time,
                                                            const QStringList &nodes)
{
    if (!m_handle) {
        openswmmvis::io::LidStateFrame frame;
        frame.status = tr("No open results source.");
        return frame;
    }
    return m_lidStateReader.frameAt(resultsFilePath(), isLive(), time, nodes);
}

void SWMMResultsLayer::closeResults()
{
    ++m_sourceGeneration;
    clearResults();
    m_sourceLoading = false;
    m_sourceError.clear();
    emit sourceStateChanged();
}

quint64 SWMMResultsLayer::beginResultsOpen(bool keepReader)
{
    const auto generation = ++m_sourceGeneration;
    if (!keepReader)
        clearResults();
    m_sourceLoading = true;
    m_sourceError.clear();
    emit sourceStateChanged();
    return generation;
}

void SWMMResultsLayer::completeResultsOpen(const QString &error)
{
    m_sourceLoading = false;
    m_sourceError = error;
    emit sourceStateChanged();
}

void SWMMResultsLayer::clearResults()
{
    m_lidStateReader = {};
    m_adoptedSourcePath.clear();
    if (m_handle) {
        swmm_output_close(m_handle);
        m_handle = nullptr;
    }

    m_totalSteps = 0;
    m_currentStep = 0;
    m_reportStepSec = 0;
    m_live = false;
    m_nodeResults.clear();
    m_linkResults.clear();
    m_subcatchResults.clear();
    m_nodeOutputIdx.clear();
    m_linkOutputIdx.clear();
    m_subcatchOutputIdx.clear();

    // Phase 2 + Phase 7 — drop per-var caches and sampled-range caches.
    m_nodeResultsByVar.clear();
    m_linkResultsByVar.clear();
    m_subcatchResultsByVar.clear();
    m_nodeAttributeRange.clear();
    m_linkAttributeRange.clear();
    m_subcatchAttributeRange.clear();
    ++m_rangeScanEpoch; // in-flight scans belong to the closed file
    m_nodeRangePending.clear();
    m_linkRangePending.clear();
    m_subcatchRangePending.clear();

    // Aggregated node / link / subcatchment summary statistics are keyed by
    // output index, so they MUST go with the file that defined those indices.
    m_linkStats.clear();
    m_subcatchStats.clear();
    m_nodeStats.clear();
}

// ---------------------------------------------------------------------------
// Slice QA.3 — per-output node summary statistics
// ---------------------------------------------------------------------------
//
// Engine gap QA-01 landed alongside these accessors: the four
// `swmm_output_get_node_stat_*` C functions in openswmm_output.h
// aggregate the four flooding statistics on-demand from the .out file's
// per-period node results (the binary format has no dedicated stats
// block, so the work is one O(n_periods) walk per call). Semantics
// match the editing-engine accessors (`swmm_node_get_stat_*`) except
// values are sourced from this specific output file — which is exactly
// what the Stats-source combo (Slice QA.2) needs for multi-output
// comparison.
//
// nodeOutputIndex(name) returns -1 when the layer is closed OR the
// name doesn't appear in this output's node list; either case yields
// 0.0 here so the caller path stays exception-free and identical to
// the legacy "unknown index → 0" semantics. Engine call failures
// (which shouldn't happen mid-open but the API is defensively coded)
// fall through to 0.0 the same way.

// Each of the four engine aggregators walks the whole .out file for its
// variable (one seek + one 4-byte read per period), so the four accessors
// below used to cost four full-file walks EVERY time a node dynamics cell
// was painted — and a table scroll repaints them constantly. Memoize the
// set exactly the way linkStatsFor / subcatchStatsFor already do.
//
// This is a pure memoization: the same aggregators produce the same
// numbers, just once per node instead of once per cell read.
SWMMResultsLayer::NodeStats SWMMResultsLayer::nodeStatsFor(int outIdx) const
{
    if (outIdx < 0 || !m_handle)
        return {};
    if (const auto it = m_nodeStats.constFind(outIdx); it != m_nodeStats.constEnd())
        return *it;

    NodeStats st;
    double v = 0.0;
    if (swmm_output_get_node_stat_max_depth(m_handle, outIdx, &v) == 0)
        st.maxDepth = v;
    if (swmm_output_get_node_stat_max_overflow(m_handle, outIdx, &v) == 0)
        st.maxOverflow = v;
    if (swmm_output_get_node_stat_vol_flooded(m_handle, outIdx, &v) == 0)
        st.volFlooded = v;
    // Seconds out of the engine (OutputReader counts flooded periods and
    // multiplies by report_step); the column is "Time Flooded (hr)", and
    // this used to be handed over unconverted — a 3600x overstatement.
    if (swmm_output_get_node_stat_time_flooded(m_handle, outIdx, &v) == 0)
        st.timeFloodedHr = v / 3600.0;

    m_nodeStats.insert(outIdx, st);
    return st;
}

double SWMMResultsLayer::nodeStatMaxDepth(const QString &nodeName) const
{
    return nodeStatsFor(nodeOutputIndex(nodeName)).maxDepth;
}

double SWMMResultsLayer::nodeStatMaxOverflow(const QString &nodeName) const
{
    return nodeStatsFor(nodeOutputIndex(nodeName)).maxOverflow;
}

double SWMMResultsLayer::nodeStatVolFlooded(const QString &nodeName) const
{
    return nodeStatsFor(nodeOutputIndex(nodeName)).volFlooded;
}

double SWMMResultsLayer::nodeStatTimeFlooded(const QString &nodeName) const
{
    return nodeStatsFor(nodeOutputIndex(nodeName)).timeFloodedHr;
}

// ---------------------------------------------------------------------------
// Per-output link / subcatchment summary statistics
// ---------------------------------------------------------------------------
//
// The .out file has no stats block and — unlike the node case (engine gap
// QA-01) — no `swmm_output_get_link_stat_*` aggregators either, so these are
// computed here from the per-period series.
//
// Unit bookkeeping is the delicate part. The series carry the file's OWN
// display units (flow in the file's flow-units code; rainfall in in/hr or
// mm/hr), while the editing-engine getters these stand in for report project
// VOLUME units. The engine's two conversion tables give the round trip:
//
//     internal = display / Ucf   and   display_flow = cfs * Qcf
//
// so a volume integral is  Σ (flow / Qcf) * dt  [ft³]  * Ucf[VOLUME].
// The tables are duplicated here rather than #included because they live in
// the engine's private src/engine/core/UnitConversion.hpp, which is not part
// of the installed public headers the GUI links against.

namespace
{

// Qcf / Ucf: the engine's tables, defined once in core/swmmunits.h. Indices
// match swmm_output_get_flow_units(): 0=CFS 1=GPM 2=MGD 3=CMS 4=LPS 5=MLD.
using swmmunits::kQcf;
using swmmunits::kUcfLandArea;
using swmmunits::kUcfRainfall;
using swmmunits::kUcfVolume;

// Flow-unit codes 3..5 (CMS/LPS/MLD) are the SI set.
/**
 * @param[in] code Raw flow-unit code.
 * @return True for any code>=three (including unsupported larger codes); false otherwise. Normal supported SI codes are CMS/LPS/MLD.
 */
bool flowUnitsAreSI(int code)
{
    return code >= 3;
}

} // namespace

SWMMResultsLayer::LinkStats SWMMResultsLayer::linkStatsFor(int outIdx) const
{
    if (outIdx < 0 || !m_handle || m_totalSteps <= 0)
        return {};
    if (const auto it = m_linkStats.constFind(outIdx); it != m_linkStats.constEnd())
        return *it;

    const int last = m_totalSteps - 1;
    const int fu = swmm_output_get_flow_units(m_handle);
    const bool si = flowUnitsAreSI(fu);
    const double qcf = (fu >= 0 && fu < 6) ? kQcf[fu] : 1.0;
    const double dtSec = double(m_reportStepSec);

    QVector<float> buf(m_totalSteps);
    LinkStats st;

    auto readSeries = [&](int var) -> bool {
        return swmm_output_get_link_series(m_handle, outIdx, var, 0, last, buf.data()) == 0;
    };

    if (readSeries(SWMM_OUT_LINK_FLOW)) {
        double vol = 0.0;
        for (const float f : buf) {
            // Flow is SIGNED in the .out file (the engine multiplies by the
            // link's direction), but both engine statistics are built from
            // |q| — see SWMMEngine's per-step link loop — so take magnitudes
            // here too. Signing max-flow instead would report a negative
            // peak for any reverse-flowing conduit.
            const double q = std::abs(double(f));
            if (q > st.maxFlow)
                st.maxFlow = q;
            vol += q;
        }
        // Σ|q| * dt with q converted to cfs, then out to project volume units.
        st.volFlow = (qcf != 0.0) ? (vol / qcf) * dtSec * kUcfVolume[si ? 1 : 0] : 0.0;
    }
    if (readSeries(SWMM_OUT_LINK_VELOCITY)) {
        // Signed for the same reason; the engine's stat_max_veloc is derived
        // from |q| and is therefore non-negative.
        for (const float f : buf)
            if (std::abs(double(f)) > st.maxVelocity)
                st.maxVelocity = std::abs(double(f));
    }

    // The remaining statistics need model-side facts the .out file does not
    // carry — the link's type, and (for conduits) its full depth — so resolve
    // the engine index once here.
    SWMM_Engine eng = m_modelLayer ? m_modelLayer->engine() : nullptr;
    int lIdx = -1, lType = -1;
    if (eng) {
        const QString name = m_linkOutputIdx.key(outIdx);
        lIdx = swmm_link_index(eng, name.toUtf8().constData());
        if (lIdx >= 0)
            swmm_link_get_type(eng, lIdx, &lType);
    }

    if (lType == SWMM_LINK_PUMP) {
        // Pump utilization. The engine's on/off test is
        // `setting > 0 && flow > 0`, and both operands survive into the .out
        // file: flow directly, and `setting` as CAPACITY — for a non-conduit
        // that variable is the pump speed / regulator opening, NOT a fill
        // ratio (legacy link.c). Reconstructing from those reproduces the
        // engine's own accumulation loop step for step.
        QVector<float> flow(m_totalSteps);
        if (swmm_output_get_link_series(m_handle, outIdx, SWMM_OUT_LINK_FLOW, 0, last,
                                        flow.data()) == 0 &&
            readSeries(SWMM_OUT_LINK_CAPACITY)) {
            int cycles = 0, onPeriods = 0;
            bool wasOn = false;
            double vol = 0.0;
            for (int p = 0; p < m_totalSteps; ++p) {
                const double q = std::abs(double(flow[p]));
                const bool isOn = (double(buf[p]) > 0.0 && q > 0.0);
                if (isOn && !wasOn)
                    ++cycles; // OFF→ON only, as the engine counts
                wasOn = isOn;
                if (isOn) {
                    ++onPeriods;
                    vol += q;
                }
            }
            st.pumpCycles = cycles;
            st.pumpOnTimeHr = onPeriods * dtSec / 3600.0;
            st.pumpVolume = (qcf != 0.0) ? (vol / qcf) * dtSec * kUcfVolume[si ? 1 : 0] : 0.0;
        }
    } else if (readSeries(SWMM_OUT_LINK_DEPTH)) {
        // Filling and surcharge both need the FULL DEPTH.
        //
        // The tempting shortcut is SWMM_OUT_LINK_CAPACITY, and it is wrong:
        // for a conduit that variable is xsect_getAofY(y)/aFull — an AREA
        // ratio — while the engine's max-filling statistic is depth/y_full.
        // The two differ by roughly a factor of two at part-full flow
        // (validated against site_drainage_model: capacity gave 0.16 where
        // the .rpt reports 0.32).
        //
        // So divide the depth series by the y_full the engine itself uses,
        // taken from the model's resolved cross-section. That handles
        // IRREGULAR and CUSTOM shapes, whose y_full is not simply geom1.
        double yFull = 0.0;
        SWMM_XSect xs = nullptr;
        if (lIdx >= 0 && swmm_link_create_xsect(eng, lIdx, &xs) == SWMM_OK && xs) {
            swmm_xsect_full_properties(xs, &yFull, nullptr, nullptr, nullptr, nullptr, nullptr);
            swmm_xsect_free(xs);
        }
        if (yFull > 0.0) {
            int surchargedPeriods = 0;
            for (const float f : buf) {
                const double fill = double(f) / yFull;
                if (fill > st.maxFilling)
                    st.maxFilling = fill;
                if (fill >= 1.0)
                    ++surchargedPeriods;
            }
            st.surchargeTimeHr = surchargedPeriods * dtSec / 3600.0;
        }
    }

    m_linkStats.insert(outIdx, st);
    return st;
}

SWMMResultsLayer::SubcatchStats SWMMResultsLayer::subcatchStatsFor(int outIdx) const
{
    if (outIdx < 0 || !m_handle || m_totalSteps <= 0)
        return {};
    if (const auto it = m_subcatchStats.constFind(outIdx); it != m_subcatchStats.constEnd())
        return *it;

    const int last = m_totalSteps - 1;
    const int fu = swmm_output_get_flow_units(m_handle);
    const bool si = flowUnitsAreSI(fu);
    const double qcf = (fu >= 0 && fu < 6) ? kQcf[fu] : 1.0;
    const double dtSec = double(m_reportStepSec);

    QVector<float> buf(m_totalSteps);
    SubcatchStats st;

    auto readSeries = [&](int var) -> bool {
        return swmm_output_get_subcatch_series(m_handle, outIdx, var, 0, last, buf.data()) == 0;
    };

    if (readSeries(SWMM_OUT_SUBCATCH_RUNOFF)) {
        double vol = 0.0;
        for (const float f : buf) {
            if (double(f) > st.maxRunoff)
                st.maxRunoff = double(f);
            vol += double(f);
        }
        st.runoffVol = (qcf != 0.0) ? (vol / qcf) * dtSec * kUcfVolume[si ? 1 : 0] : 0.0;
    }
    if (readSeries(SWMM_OUT_SUBCATCH_RAINFALL)) {
        // Rainfall is a DEPTH rate, so the volume needs the subcatchment's
        // area — which the .out file does not carry. Read it from the model
        // layer's engine; without a model layer there is nothing to scale by
        // and precipitation volume stays 0 rather than reporting a depth as
        // if it were a volume.
        double areaFt2 = 0.0;
        if (m_modelLayer) {
            if (SWMM_Engine eng = m_modelLayer->engine()) {
                const QString name = m_subcatchOutputIdx.key(outIdx);
                const int sIdx = swmm_subcatch_index(eng, name.toUtf8().constData());
                double areaProj = 0.0;
                if (sIdx >= 0 && swmm_subcatch_get_area(eng, sIdx, &areaProj) == SWMM_OK)
                    areaFt2 = areaProj / kUcfLandArea[si ? 1 : 0];
            }
        }
        if (areaFt2 > 0.0) {
            double depthFt = 0.0;
            for (const float f : buf)
                depthFt += double(f) / kUcfRainfall[si ? 1 : 0] * dtSec;
            st.precipVol = depthFt * areaFt2 * kUcfVolume[si ? 1 : 0];
        }
    }

    m_subcatchStats.insert(outIdx, st);
    return st;
}

double SWMMResultsLayer::linkStatMaxFlow(const QString &linkName) const
{
    return linkStatsFor(linkOutputIndex(linkName)).maxFlow;
}

double SWMMResultsLayer::linkStatMaxVelocity(const QString &linkName) const
{
    return linkStatsFor(linkOutputIndex(linkName)).maxVelocity;
}

double SWMMResultsLayer::linkStatMaxFilling(const QString &linkName) const
{
    return linkStatsFor(linkOutputIndex(linkName)).maxFilling;
}

double SWMMResultsLayer::linkStatVolFlow(const QString &linkName) const
{
    return linkStatsFor(linkOutputIndex(linkName)).volFlow;
}

double SWMMResultsLayer::linkStatSurchargeTime(const QString &linkName) const
{
    return linkStatsFor(linkOutputIndex(linkName)).surchargeTimeHr;
}

double SWMMResultsLayer::linkStatPumpCycles(const QString &linkName) const
{
    return linkStatsFor(linkOutputIndex(linkName)).pumpCycles;
}

double SWMMResultsLayer::linkStatPumpOnTime(const QString &linkName) const
{
    return linkStatsFor(linkOutputIndex(linkName)).pumpOnTimeHr;
}

double SWMMResultsLayer::linkStatPumpVolume(const QString &linkName) const
{
    return linkStatsFor(linkOutputIndex(linkName)).pumpVolume;
}

double SWMMResultsLayer::subcatchStatPrecip(const QString &subName) const
{
    return subcatchStatsFor(subcatchOutputIndex(subName)).precipVol;
}

double SWMMResultsLayer::subcatchStatRunoffVol(const QString &subName) const
{
    return subcatchStatsFor(subcatchOutputIndex(subName)).runoffVol;
}

double SWMMResultsLayer::subcatchStatMaxRunoff(const QString &subName) const
{
    return subcatchStatsFor(subcatchOutputIndex(subName)).maxRunoff;
}

void SWMMResultsLayer::buildOutputIdMaps()
{
    if (!m_handle)
        return;

    const int nNodes = swmm_output_get_node_count(m_handle);
    m_nodeOutputIdx.reserve(nNodes);
    for (int i = 0; i < nNodes; ++i) {
        const char *id = swmm_output_get_node_id(m_handle, i);
        if (id)
            m_nodeOutputIdx.insert(QString::fromUtf8(id), i);
    }

    const int nLinks = swmm_output_get_link_count(m_handle);
    m_linkOutputIdx.reserve(nLinks);
    for (int i = 0; i < nLinks; ++i) {
        const char *id = swmm_output_get_link_id(m_handle, i);
        if (id)
            m_linkOutputIdx.insert(QString::fromUtf8(id), i);
    }

    const int nSubs = swmm_output_get_subcatch_count(m_handle);
    m_subcatchOutputIdx.reserve(nSubs);
    for (int i = 0; i < nSubs; ++i) {
        const char *id = swmm_output_get_subcatch_id(m_handle, i);
        if (id)
            m_subcatchOutputIdx.insert(QString::fromUtf8(id), i);
    }
}

void SWMMResultsLayer::fetchResultsForStep(int step)
{
    // Y2a — resolved once per call: species attributes ("qual:<name>")
    // map to POLLUT_BASE + index against THIS run's species list.
    const QStringList species = speciesNames();
    if (!m_handle || step < 0 || step >= m_totalSteps)
        return;

    // Y2b-3 (D-G1 warn-on-miss): a −1 from a species token degrades to
    // "no theme" exactly as before — but now it SAYS so, once per token
    // per run, instead of silently painting nothing.
    auto warnMiss = [this](int code, const QString &attr) {
        if (code < 0) {
            const QString msg = m_speciesMissWarner.noteMiss(attr, name());
            if (!msg.isEmpty())
                qCWarning(lcLoadResults).noquote() << msg;
        }
        return code;
    };

    // Phase 2 (2026-05-25) — collect the set of (kind, varCode) pairs the
    // visible sublayers need so concurrent painting works (e.g. node markers
    // showing depth WHILE conduit lines show flow). The active m_variable
    // is always included so the legacy m_*Results vectors stay populated
    // for any older callers (Slice OUT.2 override caches, comparison-plot
    // dialog, etc.).
    QSet<int> neededNodeVars;
    QSet<int> neededLinkVars;
    QSet<int> neededSubcatchVars;

    auto collect = [](QSet<int> &set, int code) {
        if (code >= 0)
            set.insert(code);
    };

    // Active variable — legacy path.
    if (isNodeVar(m_variable))
        collect(neededNodeVars, nodeVar(m_variable));
    else if (isLinkVar(m_variable))
        collect(neededLinkVars, linkVar(m_variable));
    else if (isSubcatchVar(m_variable))
        collect(neededSubcatchVars, subcatchVar(m_variable));

    // Slice U-0 — walk the granular per-Category sublayer set. Each
    // visible sublayer contributes its attribute's output-code to the
    // matching needed-vars set. Line sublayers with showFlowArrows on
    // also need LinkFlow.
    using OpenSWMM::Render::FeatureSublayer;
    for (auto *base : sublayers()) {
        auto *sub = qobject_cast<FeatureSublayer *>(base);
        if (!sub || !sub->isVisible() || !sub->featureStyle())
            continue;
        const QString attr = sub->featureStyle()->attribute();
        switch (sub->archetype()) {
        case FeatureSublayer::Archetype::Point:
            collect(neededNodeVars, warnMiss(nodeOutCodeForAttribute(attr, species), attr));
            break;
        case FeatureSublayer::Archetype::Line:
            collect(neededLinkVars, warnMiss(linkOutCodeForAttribute(attr, species), attr));
            if (auto *ls = sub->lineStyle(); ls && ls->showFlowArrows())
                collect(neededLinkVars, SWMM_OUT_LINK_FLOW);
            break;
        case FeatureSublayer::Archetype::Polygon:
            collect(neededSubcatchVars, warnMiss(subcatchOutCodeForAttribute(attr, species), attr));
            break;
        }
        const auto &subLabels = sub->featureStyle()->labelConfig();
        const auto labels = subLabels.enabled ? subLabels : labelConfig();
        if (labels.enabled) {
            QStringList fields{labels.fieldName};
            static const QRegularExpression token(QStringLiteral("\\{([^{}]+)\\}"));
            auto matches = token.globalMatch(labels.expression);
            while (matches.hasNext())
                fields.append(matches.next().captured(1).trimmed());
            for (const QString &field : fields) {
                switch (sub->archetype()) {
                case FeatureSublayer::Archetype::Point:
                    collect(neededNodeVars, nodeOutCodeForAttribute(field, species));
                    break;
                case FeatureSublayer::Archetype::Line:
                    collect(neededLinkVars, linkOutCodeForAttribute(field, species));
                    break;
                case FeatureSublayer::Archetype::Polygon:
                    collect(neededSubcatchVars, subcatchOutCodeForAttribute(field, species));
                    break;
                }
            }
        }
    }

    // Gap A2.1 — kind renderers can classify a different output variable
    // than their sublayer's attribute (graduated Conduits on LinkVelocity
    // while the conduit sublayer attribute reads "flow"). Include every
    // installed renderer's classify attribute so the override-cache
    // rebuild at the end of this fetch always finds its data.
    for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i) {
        if (i >= static_cast<int>(m_kindRenderers.size()))
            break;
        auto *kr = m_kindRenderers[static_cast<size_t>(i)].get();
        if (!kr)
            continue;
        QStringList attrsNeeded;
        if (auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(kr)) {
            attrsNeeded << g->classifyAttribute();
            // Independent size attribute — the size/width axes may read a
            // different output variable than the color classification.
            if (g->sizeAxisIndependent() && (g->outputSizeEnabled() || g->outputWidthEnabled()))
                attrsNeeded << g->sizeAttribute();
        } else if (auto *cz = dynamic_cast<OpenSWMM::Render::CategorizedRenderer *>(kr)) {
            attrsNeeded << cz->classifyAttribute();
        }
        const auto c = static_cast<SWMMModelLayer::Category>(i);
        for (const QString &attr : attrsNeeded) {
            if (attr.isEmpty())
                continue;
            if (catIsNodeScope(c))
                collect(neededNodeVars, warnMiss(nodeOutCodeForAttribute(attr, species), attr));
            else if (catIsLinkScope(c))
                collect(neededLinkVars, warnMiss(linkOutCodeForAttribute(attr, species), attr));
            else if (catIsSubcatchScope(c))
                collect(neededSubcatchVars,
                        warnMiss(subcatchOutCodeForAttribute(attr, species), attr));
        }
    }

    // Size channel — the sublayer style's own result variable for marker
    // size / stroke width, independent of the kind renderer.
    for (auto *sub : m_featureSublayers) {
        const OpenSWMM::Render::SizeChannel *ch = sublayerSizeChannel(sub);
        if (!ch || !ch->enabled || ch->attribute.isEmpty())
            continue;
        if (sub->archetype() == FeatureSublayer::Archetype::Point)
            collect(neededNodeVars,
                    warnMiss(nodeOutCodeForAttribute(ch->attribute, species), ch->attribute));
        else
            collect(neededLinkVars,
                    warnMiss(linkOutCodeForAttribute(ch->attribute, species), ch->attribute));
    }

    // Drop cache entries for vars no longer needed (sublayer toggled off /
    // attribute changed) so memory tracks visible-sublayer set. QHash
    // iterators don't support arithmetic, so explicit if/else around
    // increment vs erase.
    for (auto it = m_nodeResultsByVar.begin(); it != m_nodeResultsByVar.end();) {
        if (neededNodeVars.contains(it.key()))
            ++it;
        else
            it = m_nodeResultsByVar.erase(it);
    }
    for (auto it = m_linkResultsByVar.begin(); it != m_linkResultsByVar.end();) {
        if (neededLinkVars.contains(it.key()))
            ++it;
        else
            it = m_linkResultsByVar.erase(it);
    }
    for (auto it = m_subcatchResultsByVar.begin(); it != m_subcatchResultsByVar.end();) {
        if (neededSubcatchVars.contains(it.key()))
            ++it;
        else
            it = m_subcatchResultsByVar.erase(it);
    }

    // Fetch each needed (kind, var) once for this period.
    const int nodeCount = swmm_output_get_node_count(m_handle);
    const int linkCount = swmm_output_get_link_count(m_handle);
    const int subcatchCount = swmm_output_get_subcatch_count(m_handle);

    for (int v : neededNodeVars) {
        QVector<float> &buf = m_nodeResultsByVar[v];
        buf.resize(nodeCount);
        swmm_output_get_node_result(m_handle, step, v, buf.data());
    }
    for (int v : neededLinkVars) {
        QVector<float> &buf = m_linkResultsByVar[v];
        buf.resize(linkCount);
        swmm_output_get_link_result(m_handle, step, v, buf.data());
    }
    for (int v : neededSubcatchVars) {
        QVector<float> &buf = m_subcatchResultsByVar[v];
        buf.resize(subcatchCount);
        swmm_output_get_subcatch_result(m_handle, step, v, buf.data());
    }

    // Legacy single-vector mirrors. Kept for back-compat with code paths
    // (Slice OUT.2 override caches, identify dialog, comparison plot) that
    // still read these directly. They alias the active variable's entry.
    if (isNodeVar(m_variable))
        m_nodeResults = m_nodeResultsByVar.value(nodeVar(m_variable));
    else if (isLinkVar(m_variable))
        m_linkResults = m_linkResultsByVar.value(linkVar(m_variable));
    else if (isSubcatchVar(m_variable))
        m_subcatchResults = m_subcatchResultsByVar.value(subcatchVar(m_variable));

    // Slice OUT.2 — refresh per-feature override caches for every kind
    // in the active variable's scope so animation frames pick up the new
    // values. Each rebuild is O(kindFeatures) and cheap relative to the
    // result-fetch above.
    rebuildAllActiveKindFeatureOverrides();
}

// ---------------------------------------------------------------------------
// Phase 7 (2026-05-25) — per-attribute observed range, sampled across all
// periods. Replaces the hardcoded [0, 1] ramp range so values aren't
// clamped at one end. Sampling is O(periods × features) per variable;
// each variable is sampled at most once per opened results file.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Lazy attribute-range scans
//
// Each ensure*AttributeRange returns immediately:
//   - cached range if already computed,
//   - {0.0, 1.0} placeholder otherwise,
// and kicks off a background QtConcurrent scan if one isn't already
// running for this outCode. When the scan finishes, it posts back to
// the layer thread, fills the cache, drops the pending marker, and
// emits repaintRequested so the canvas re-styles with the real range.
//
// Previously these blocked the main thread on first call — for West
// Whiteland's 427 MB .out that meant several seconds of UI freeze the
// first time a results-styled sublayer was painted.
// ---------------------------------------------------------------------------

namespace
{

enum class RangeKind { Node, Link, Subcatch };

// Worker: opens its own swmm_output handle to the same file (so it
// doesn't race the main thread's m_handle), scans every period for the
// given variable, returns the (min, max). Returns {0.0, 1.0} on any
// failure / degenerate case so callers don't have to special-case.
/**
 * @param[in] path Output path opened with an independently owned finalized-reader handle, closed before return.
 * @param[in] kind Scope selecting node/link/subcatch result vectors.
 * @param[in] outCode Scope-appropriate output variable code.
 * @param[in] totalSteps Captured positive number of periods to scan, zero through totalSteps-1.
 * @return Native-unit finite min/max across readable periods/objects; failed period reads are skipped. Invalid/no data gives[0,1]; constant data gives[0,positive maximum] or[0,1] for nonpositive constants. Negative code/empty path/open failure also falls back.
 * @note Blocks on complete scan but touches no QObject/live layer reader, suitable for a worker. Live-incomplete files may fail finalized open and return placeholder range.
 */
QPair<double, double> scanRangeBlocking(const QString &path, RangeKind kind, int outCode,
                                        int totalSteps)
{
    auto fallback = QPair<double, double>(0.0, 1.0);
    if (outCode < 0 || totalSteps <= 0 || path.isEmpty())
        return fallback;

    auto *handle = swmm_output_open(path.toUtf8().constData());
    if (!handle)
        return fallback;

    int n = 0;
    switch (kind) {
    case RangeKind::Node:
        n = swmm_output_get_node_count(handle);
        break;
    case RangeKind::Link:
        n = swmm_output_get_link_count(handle);
        break;
    case RangeKind::Subcatch:
        n = swmm_output_get_subcatch_count(handle);
        break;
    }
    if (n <= 0) {
        swmm_output_close(handle);
        return fallback;
    }

    QVector<float> buf(n);
    double mn = std::numeric_limits<double>::infinity();
    double mx = -std::numeric_limits<double>::infinity();
    for (int t = 0; t < totalSteps; ++t) {
        int rc = 0;
        switch (kind) {
        case RangeKind::Node:
            rc = swmm_output_get_node_result(handle, t, outCode, buf.data());
            break;
        case RangeKind::Link:
            rc = swmm_output_get_link_result(handle, t, outCode, buf.data());
            break;
        case RangeKind::Subcatch:
            rc = swmm_output_get_subcatch_result(handle, t, outCode, buf.data());
            break;
        }
        if (rc != 0)
            continue;
        for (float v : buf) {
            if (!std::isfinite(v))
                continue;
            if (double(v) < mn)
                mn = double(v);
            if (double(v) > mx)
                mx = double(v);
        }
    }
    swmm_output_close(handle);

    if (!std::isfinite(mn) || !std::isfinite(mx) || mn >= mx) {
        mn = 0.0;
        mx = (std::isfinite(mx) && mx > 0.0) ? mx : 1.0;
    }
    return {mn, mx};
}

} // namespace

QPair<double, double> SWMMResultsLayer::ensureNodeAttributeRange(int outCode)
{
    if (outCode < 0 || !m_handle || m_totalSteps <= 0)
        return {0.0, 1.0};
    auto it = m_nodeAttributeRange.constFind(outCode);
    if (it != m_nodeAttributeRange.constEnd())
        return it.value();
    if (m_nodeRangePending.contains(outCode))
        return {0.0, 1.0};
    m_nodeRangePending.insert(outCode);

    const QString path = m_resultsFilePath;
    const int totalSteps = m_totalSteps;
    const quint64 epoch = m_rangeScanEpoch;
    QPointer<SWMMResultsLayer> self(this);
    QtConcurrent::run([self, path, totalSteps, outCode, epoch]() {
        const auto range = scanRangeBlocking(path, RangeKind::Node, outCode, totalSteps);
        QMetaObject::invokeMethod(
            qApp,
            [self, outCode, range, epoch]() {
                if (!self || epoch != self->m_rangeScanEpoch)
                    return; // scanned a file / period count that is gone
                self->m_nodeAttributeRange.insert(outCode, range);
                self->m_nodeRangePending.remove(outCode);
                // Gap A2.2 — FixedOverRun renderers classified against the
                // frame showing at install time re-classify with run extremes.
                self->reclassifyKindsForResolvedRange(0, outCode);
                emit self->repaintRequested();
            },
            Qt::QueuedConnection);
    });
    return {0.0, 1.0};
}

QPair<double, double> SWMMResultsLayer::ensureLinkAttributeRange(int outCode)
{
    if (outCode < 0 || !m_handle || m_totalSteps <= 0)
        return {0.0, 1.0};
    auto it = m_linkAttributeRange.constFind(outCode);
    if (it != m_linkAttributeRange.constEnd())
        return it.value();
    if (m_linkRangePending.contains(outCode))
        return {0.0, 1.0};
    m_linkRangePending.insert(outCode);

    const QString path = m_resultsFilePath;
    const int totalSteps = m_totalSteps;
    const quint64 epoch = m_rangeScanEpoch;
    QPointer<SWMMResultsLayer> self(this);
    QtConcurrent::run([self, path, totalSteps, outCode, epoch]() {
        const auto range = scanRangeBlocking(path, RangeKind::Link, outCode, totalSteps);
        QMetaObject::invokeMethod(
            qApp,
            [self, outCode, range, epoch]() {
                if (!self || epoch != self->m_rangeScanEpoch)
                    return; // scanned a file / period count that is gone
                self->m_linkAttributeRange.insert(outCode, range);
                self->m_linkRangePending.remove(outCode);
                self->reclassifyKindsForResolvedRange(1, outCode); // Gap A2.2
                emit self->repaintRequested();
            },
            Qt::QueuedConnection);
    });
    return {0.0, 1.0};
}

QPair<double, double> SWMMResultsLayer::ensureSubcatchAttributeRange(int outCode)
{
    if (outCode < 0 || !m_handle || m_totalSteps <= 0)
        return {0.0, 1.0};
    auto it = m_subcatchAttributeRange.constFind(outCode);
    if (it != m_subcatchAttributeRange.constEnd())
        return it.value();
    if (m_subcatchRangePending.contains(outCode))
        return {0.0, 1.0};
    m_subcatchRangePending.insert(outCode);

    const QString path = m_resultsFilePath;
    const int totalSteps = m_totalSteps;
    const quint64 epoch = m_rangeScanEpoch;
    QPointer<SWMMResultsLayer> self(this);
    QtConcurrent::run([self, path, totalSteps, outCode, epoch]() {
        const auto range = scanRangeBlocking(path, RangeKind::Subcatch, outCode, totalSteps);
        QMetaObject::invokeMethod(
            qApp,
            [self, outCode, range, epoch]() {
                if (!self || epoch != self->m_rangeScanEpoch)
                    return; // scanned a file / period count that is gone
                self->m_subcatchAttributeRange.insert(outCode, range);
                self->m_subcatchRangePending.remove(outCode);
                self->reclassifyKindsForResolvedRange(2, outCode); // Gap A2.2
                emit self->repaintRequested();
            },
            Qt::QueuedConnection);
    });
    return {0.0, 1.0};
}

// ---------------------------------------------------------------------------
// Phase 8 (2026-05-25) — ramp-aware sublayer legend rows. Returns N
// graduated swatches per visible result-driven sublayer so the legend dock
// reflects what populateScene actually paints (a ramp), not the sublayer's
// fallback single color. Bin count matches the BB legacy 5-interval
// convention; values labeled at bin centers.
// ---------------------------------------------------------------------------

QList<OpenSWMM::Render::LegendSymbolItem> SWMMResultsLayer::sublayerLegendItems()
{
    // Y2a — resolved once per call: species attributes ("qual:<name>")
    // map to POLLUT_BASE + index against THIS run's species list.
    const QStringList species = speciesNames();
    using OpenSWMM::Render::LegendSymbolItem;
    using OpenSWMM::Render::SymbolLayer;
    using OpenSWMM::Render::SymbolLayerKind;

    QList<LegendSymbolItem> out;
    constexpr int kBinCount = 5;

    // Helper — build kBinCount graduated rows for one sublayer/attribute
    // pair. `kind` selects the swatch geometry (SimpleMarker / SimpleLine /
    // SimpleFill / MarkerLine) to match what populateScene draws.
    auto appendRampRows = [&](const QString &sublayerId, const QString &attribute,
                              QPair<double, double> range, SymbolLayerKind swatchKind,
                              double sizeOrWidthPx) {
        // Degenerate range → still emit ONE row at the midpoint color so
        // the legend isn't empty when sampling failed.
        if (!(range.second > range.first)) {
            LegendSymbolItem item;
            item.label = QStringLiteral("%1 = %2").arg(attribute).arg(range.first, 0, 'g', 3);
            item.sublayerId = sublayerId;
            item.range = range;
            SymbolLayer sl;
            sl.kind = swatchKind;
            OpenSWMM::Render::SymbolProps::writeColor(sl.props, QStringLiteral("color"),
                                                      m_colorRamp.colorForValue(range.first));
            if (swatchKind == SymbolLayerKind::SimpleMarker)
                sl.props.insert(QStringLiteral("size"), sizeOrWidthPx);
            if (swatchKind == SymbolLayerKind::SimpleLine)
                sl.props.insert(QStringLiteral("width"), sizeOrWidthPx);
            item.symbol.layers.append(sl);
            out.append(item);
            return;
        }

        // Build a local ramp with the attribute's sampled range so
        // colorForValue interpolates correctly across the bins.
        RasterColorRamp localRamp = m_colorRamp;
        localRamp.minValue = range.first;
        localRamp.maxValue = range.second;

        const double span = range.second - range.first;
        for (int i = 0; i < kBinCount; ++i) {
            // Bin center value (uniform spacing).
            const double t = (kBinCount == 1) ? 0.5 : (double(i) + 0.5) / double(kBinCount);
            const double value = range.first + t * span;

            LegendSymbolItem item;
            // Label format mirrors the BB convention "<low> – <high>" so
            // users see the bin extents, not just centers.
            const double binLo = range.first + double(i) / kBinCount * span;
            const double binHi = range.first + double(i + 1) / kBinCount * span;
            item.label = QStringLiteral("%1 – %2").arg(binLo, 0, 'g', 3).arg(binHi, 0, 'g', 3);
            item.sublayerId = sublayerId;
            item.range = {binLo, binHi};
            item.classKey = QString::number(i); // matches BB legend editor's class indexing

            QColor col = localRamp.colorForValue(value);
            SymbolLayer sl;
            sl.kind = swatchKind;
            OpenSWMM::Render::SymbolProps::writeColor(sl.props, QStringLiteral("color"), col);
            if (swatchKind == SymbolLayerKind::SimpleMarker)
                sl.props.insert(QStringLiteral("size"), sizeOrWidthPx);
            if (swatchKind == SymbolLayerKind::SimpleLine)
                sl.props.insert(QStringLiteral("width"), sizeOrWidthPx);
            item.symbol.layers.append(sl);
            out.append(item);
        }
    };

    // Slice U-0 — walk the granular per-Category sublayer set. Each
    // visible sublayer with an attribute and result data emits a header
    // row + N graduated swatches. Static / no-attribute sublayers (e.g.
    // RainGages, or any sublayer with useColorRamp=false) emit a single
    // swatch row drawn from the sublayer's single-symbol color.
    using OpenSWMM::Render::FeatureSublayer;
    using OpenSWMM::Render::PointFeatureSublayerStyle;
    using OpenSWMM::Render::LineFeatureSublayerStyle;
    using OpenSWMM::Render::PolygonFeatureSublayerStyle;

    for (auto *base : sublayers()) {
        auto *sub = qobject_cast<FeatureSublayer *>(base);
        if (!sub || !sub->isVisible() || !sub->featureStyle())
            continue;

        const QString sublayerId = sub->id();
        const QString attribute = sub->featureStyle()->attribute();
        const bool useRamp = sub->featureStyle()->useColorRamp();
        const QColor singleCol = sub->featureStyle()->color();

        // Pick the swatch geometry + per-archetype size/width to feed
        // appendRampRows. Records also which range sampler to call.
        SymbolLayerKind swatchKind = SymbolLayerKind::SimpleMarker;
        double swatchSize = 6.0;
        QPair<double, double> range{0.0, 1.0};
        bool haveData = false;

        switch (sub->archetype()) {
        case FeatureSublayer::Archetype::Point: {
            auto *st = sub->pointStyle();
            swatchKind = SymbolLayerKind::SimpleMarker;
            swatchSize = std::max(2.0, st->markerSizePx());
            if (!attribute.isEmpty()) {
                const int code = nodeOutCodeForAttribute(attribute, species);
                if (code >= 0) {
                    range = ensureNodeAttributeRange(code);
                    haveData = true;
                }
            }
            break;
        }
        case FeatureSublayer::Archetype::Line: {
            auto *st = sub->lineStyle();
            swatchKind = SymbolLayerKind::SimpleLine;
            swatchSize = std::max(1.0, st->lineWidthPx());
            if (!attribute.isEmpty()) {
                const int code = linkOutCodeForAttribute(attribute, species);
                if (code >= 0) {
                    range = ensureLinkAttributeRange(code);
                    haveData = true;
                }
            }
            break;
        }
        case FeatureSublayer::Archetype::Polygon: {
            swatchKind = SymbolLayerKind::SimpleFill;
            swatchSize = 0.0;
            if (!attribute.isEmpty()) {
                const int code = subcatchOutCodeForAttribute(attribute, species);
                if (code >= 0) {
                    range = ensureSubcatchAttributeRange(code);
                    haveData = true;
                }
            }
            break;
        }
        }

        // Gap A2.3 — legend-from-renderer (§J.5 invariant): when a kind
        // renderer is installed, paint colors come from its override
        // cache, so the legend rows MUST come from the same renderer or
        // map and legend disagree (e.g. Jenks-7 breaks on the map vs the
        // synthesized 5-equal-bin block below). The synthesized path
        // survives only as the no-renderer fallback.
        bool rendererDrove = false;
        if (auto *kr = kindRenderer(sub->category())) {
            QString rendererAttr;
            if (auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(kr))
                rendererAttr = g->classifyAttribute();
            else if (auto *cz = dynamic_cast<OpenSWMM::Render::CategorizedRenderer *>(kr))
                rendererAttr = cz->classifyAttribute();
            const auto rows = kr->legendSymbolItems();
            if (!rows.isEmpty()) {
                LegendSymbolItem header;
                header.label =
                    rendererAttr.isEmpty()
                        ? sub->displayName()
                        : QStringLiteral("%1 — %2").arg(sub->displayName(), rendererAttr);
                header.sublayerId = sublayerId;
                out.append(header);
                const QString kk = SWMMModelLayer::kindKey(sub->category());
                for (LegendSymbolItem item : rows) {
                    item.sublayerId = sublayerId;
                    // Gap B1 — kind-qualify so per-class edits route back
                    // to this kind's renderer (two kinds share bin keys).
                    if (!item.classKey.isEmpty())
                        item.classKey = kk + QChar(0x1F) + item.classKey;
                    out.append(item);
                }
                rendererDrove = true;
            }
        }

        if (!rendererDrove) {
            if (useRamp && haveData) {
                // Header row (text-only) + graduated swatch rows below.
                LegendSymbolItem header;
                header.label = QStringLiteral("%1 — %2").arg(sub->displayName(), attribute);
                header.sublayerId = sublayerId;
                out.append(header);
                appendRampRows(sublayerId, attribute, range, swatchKind, swatchSize);
            } else {
                // No graduated colors — ONE row: the kind label carrying
                // the feature's own color as its swatch (a separate
                // color-named row under a patch-less header read as
                // noise; the patch belongs on the label here).
                LegendSymbolItem item;
                item.label = sub->displayName();
                item.sublayerId = sublayerId;
                SymbolLayer sl;
                sl.kind = swatchKind;
                OpenSWMM::Render::SymbolProps::writeColor(
                    sl.props, QStringLiteral("color"),
                    singleCol.isValid() ? singleCol : QColor(0x60, 0x60, 0x60));
                if (swatchKind == SymbolLayerKind::SimpleMarker)
                    sl.props.insert(QStringLiteral("size"), swatchSize);
                if (swatchKind == SymbolLayerKind::SimpleLine)
                    sl.props.insert(QStringLiteral("width"), swatchSize);
                item.symbol.layers.append(sl);
                out.append(item);
            }
        }

        // Size channel — header + a min and a max swatch drawn at the
        // channel's px limits, labeled with the value range the map was
        // sized against this frame (rebuildKindFeatureOverrides).
        if (const auto *ch = sublayerSizeChannel(sub); ch && ch->enabled) {
            const SizeRange r = m_kindSizeRange[static_cast<int>(sub->category())];
            if (std::isfinite(r.low) && std::isfinite(r.high)) {
                const bool point = sub->archetype() == FeatureSublayer::Archetype::Point;
                LegendSymbolItem header;
                header.label = (point ? tr("%1 — size by %2") : tr("%1 — width by %2"))
                                   .arg(sub->displayName(), ch->attribute);
                if (ch->rangeMode == OpenSWMM::Render::RangeMode::PerFrameAutoStretch)
                    header.label += tr(" (this frame)");
                header.sublayerId = sublayerId;
                out.append(header);
                const QColor swatchCol = singleCol.isValid() ? singleCol : QColor(0x60, 0x60, 0x60);
                for (const auto &[value, px] :
                     {std::pair{r.low, ch->minPx}, std::pair{r.high, ch->maxPx}}) {
                    LegendSymbolItem item;
                    item.label = QString::number(value, 'g', 3);
                    item.sublayerId = sublayerId;
                    SymbolLayer sl;
                    sl.kind = point ? SymbolLayerKind::SimpleMarker : SymbolLayerKind::SimpleLine;
                    OpenSWMM::Render::SymbolProps::writeColor(sl.props, QStringLiteral("color"),
                                                              swatchCol);
                    sl.props.insert(point ? QStringLiteral("size") : QStringLiteral("width"), px);
                    item.symbol.layers.append(sl);
                    out.append(item);
                }
            }
        }

        // Optional: emit a Flow-arrows row when the line sublayer has
        // arrows enabled. Single swatch (single color, single size).
        if (sub->archetype() == FeatureSublayer::Archetype::Line) {
            auto *st = sub->lineStyle();
            if (st && st->showFlowArrows()) {
                const auto flowRange = ensureLinkAttributeRange(SWMM_OUT_LINK_FLOW);
                const double magMax =
                    std::max(std::abs(flowRange.first), std::abs(flowRange.second));
                LegendSymbolItem item;
                item.label = tr("%1 flow arrows (|Q|max = %2)")
                                 .arg(sub->displayName())
                                 .arg(magMax, 0, 'g', 3);
                item.sublayerId = sublayerId;
                SymbolLayer sl;
                sl.kind = SymbolLayerKind::SimpleMarker;
                sl.props.insert(QStringLiteral("shape"), QStringLiteral("arrow"));
                OpenSWMM::Render::SymbolProps::writeColor(sl.props, QStringLiteral("color"),
                                                          st->arrowColor());
                sl.props.insert(QStringLiteral("size"), st->arrowLengthPx());
                item.symbol.layers.append(sl);
                out.append(item);
            }
        }
    }

    return out;
}

// ---------------------------------------------------------------------------
// Animation
// ---------------------------------------------------------------------------

int SWMMResultsLayer::currentTimeStep() const
{
    return m_currentStep;
}

QDateTime SWMMResultsLayer::currentDateTime() const
{
    if (!m_handle || m_totalSteps <= 0)
        return m_startDateTime;

    double t = 0.0;
    swmm_output_get_period_time(m_handle, m_currentStep, &t);
    return openswmmvis::core::swmmReportDateTimeToQDateTime(t);
}

int SWMMResultsLayer::totalTimeSteps() const
{
    return m_totalSteps;
}
QDateTime SWMMResultsLayer::startDateTime() const
{
    return m_startDateTime;
}
QDateTime SWMMResultsLayer::endDateTime() const
{
    return m_endDateTime;
}
int SWMMResultsLayer::reportStepSeconds() const
{
    return m_reportStepSec;
}

// 2026-07-19 — reported data origin (slider range fix); see header. Falls
// back to the simulation start so callers degrade to the old behavior when
// period 0's time was unavailable at load.
QDateTime SWMMResultsLayer::reportedStartDateTime() const
{
    return m_reportedStartDateTime.isValid() ? m_reportedStartDateTime : m_startDateTime;
}

void SWMMResultsLayer::setCurrentTimeStep(int step)
{
    if (m_totalSteps <= 0)
        return;

    step = std::clamp(step, 0, m_totalSteps - 1);
    if (step == m_currentStep && !m_nodeResults.isEmpty())
        return;

    m_currentStep = step;
    fetchResultsForStep(m_currentStep);

    // Slice §Y.2 — timestep-only advance: scene geometry is unchanged,
    // only per-feature colors and override values need to be re-applied.
    // restyleScene picks this up via the cached items in m_itemByFeature.
    escalateSceneDirty(SceneDirty::Values);

    emit currentTimeStepChanged(m_currentStep);
    emit currentDateTimeChanged(currentDateTime());
    emit repaintRequested();
}

// 2026-07-19 — animation-tick fast path (slider scrub perf); see header.
// The base implementation invalidated every dynamic sublayer, and each
// invalidation re-ran fetchResultsForStep() and escalated Structural via
// the wireRefresh lambda — ~8 redundant .out fetches plus a full
// populateScene rebuild per tick. A tick only moves the time cursor: the
// item set is unchanged, so the Values restyle path is sufficient. On the
// primary-driver path the controller dispatches AFTER setCurrentTimeStep()
// has already fetched this step, so the else-branch is a cheap re-assert
// (repaints are coalesced by MapCanvas::m_refreshTimer).
void SWMMResultsLayer::dispatchAnimationTick(int period)
{
    if (m_totalSteps <= 0)
        return;

    if (period != m_currentStep) {
        setCurrentTimeStep(period); // cheap Values fetch + restyle
    } else {
        escalateSceneDirty(SceneDirty::Values);
        emit repaintRequested();
    }
}

void SWMMResultsLayer::escalateSceneDirty(SceneDirty next)
{
    if (static_cast<int>(next) > static_cast<int>(m_sceneDirty))
        m_sceneDirty = next;
}

void SWMMResultsLayer::stepForward(bool loop)
{
    if (m_totalSteps <= 0)
        return;

    int next = m_currentStep + 1;
    if (next >= m_totalSteps)
        next = loop ? 0 : m_totalSteps - 1;

    setCurrentTimeStep(next);
}

void SWMMResultsLayer::stepBackward(bool loop)
{
    if (m_totalSteps <= 0)
        return;

    int prev = m_currentStep - 1;
    if (prev < 0)
        prev = loop ? m_totalSteps - 1 : 0;

    setCurrentTimeStep(prev);
}

// ---------------------------------------------------------------------------
// Variable & color mapping
// ---------------------------------------------------------------------------

SWMMResultVariable SWMMResultsLayer::variable() const
{
    return m_variable;
}

namespace
{
// Defined in the Slice OUT.2 block further down this TU.
/**
 * @param[in] v Supported result-variable enum.
 * @return Exact enum spelling used as a renderer classify attribute, or empty for unsupported cast values.
 */
QString variableEnumName(SWMMResultVariable v);
} // namespace

void SWMMResultsLayer::setVariable(SWMMResultVariable var)
{
    if (m_variable == var)
        return;

    m_variable = var;

    // Gap A2.4 — facade over the per-kind renderers: the renderer model is
    // the single source of truth for what paints, so retarget every kind
    // in the variable's scope. The classify attribute uses the enumerator
    // name ("NodeDepth", "LinkFlow", …) — the same vocabulary the kind
    // panels and the override-cache rebuild round-trip through. Breaks are
    // dropped so the next rebuild re-classifies against the new variable.
    const QString attrName = variableEnumName(var);
    if (!attrName.isEmpty()) {
        for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i) {
            const auto c = static_cast<SWMMModelLayer::Category>(i);
            const bool scopeMatch = (isNodeVar(var) && catIsNodeScope(c)) ||
                                    (isLinkVar(var) && catIsLinkScope(c)) ||
                                    (isSubcatchVar(var) && catIsSubcatchScope(c));
            if (!scopeMatch)
                continue;
            auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(kindRenderer(c));
            if (!g || g->classifyAttribute() == attrName)
                continue;
            g->setClassifyAttribute(attrName);
            g->clearBreaks();
        }
    }

    // Re-fetch results for the current step with the new variable. The
    // fetch collects the retargeted renderers' attributes and its trailing
    // rebuildAllActiveKindFeatureOverrides re-classifies + recolors.
    m_nodeResults.clear();
    m_linkResults.clear();
    m_subcatchResults.clear();
    fetchResultsForStep(m_currentStep);

    // Slice §Y.2 — variable swap changes which results-vector each sublayer
    // reads + may flip rows in/out of finite-value range. Force structural.
    escalateSceneDirty(SceneDirty::Structural);

    emit variableChanged(m_variable);
    emit repaintRequested();
}

RasterColorRamp SWMMResultsLayer::colorRamp() const
{
    return m_colorRamp;
}

void SWMMResultsLayer::setColorRamp(const RasterColorRamp &ramp)
{
    m_colorRamp = ramp;

    // Gap A2.4 — facade over the per-kind renderers (legacy semantic:
    // one ramp for the whole layer). Each renderer keeps its own
    // classified range; only the stops / interpolation change.
    for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i) {
        const auto c = static_cast<SWMMModelLayer::Category>(i);
        auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(kindRenderer(c));
        if (!g)
            continue;
        RasterColorRamp r = ramp;
        r.minValue = g->ramp().minValue;
        r.maxValue = g->ramp().maxValue;
        g->setRamp(r);
        rebuildKindFeatureOverrides(c);
    }

    // Slice §Y.2 — ramp swap only changes colors, not geometry.
    escalateSceneDirty(SceneDirty::Values);
    emit repaintRequested();
}

// ── Slice BI Phase 8.13.6.3 — renderer plumbing ─────────────────────────────
//
// API additions only. The paint loop still reads m_colorRamp / m_variable;
// sub-phase 8.13.6.4 will swap those reads over to m_renderer. Until then the
// renderer is essentially write-only state — callers can configure it but
// nothing here consumes it.

OpenSWMM::Render::IFeatureRenderer *SWMMResultsLayer::renderer() const
{
    return m_renderer.get();
}

void SWMMResultsLayer::setRenderer(std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> r)
{
    if (!r) // contract: renderer() never returns nullptr
        return;
    if (r.get() == m_renderer.get())
        return; // no-op if the same pointer is reassigned
    m_renderer = std::move(r);
    // Slice §Y.2 — renderer swap can change filter / override semantics
    // for every kind; the cached items may no longer represent the right
    // set of visible features. Force structural.
    escalateSceneDirty(SceneDirty::Structural);
    emit rendererChanged();
}

// Slice OUT.1 — per-kind renderer slots. Mirrors SWMMModelLayer's
// kindRenderer / setKindRenderer / resetKindRendererToDefaults API.
// Slot construction is lazy: slots default to nullptr until the user
// explicitly customizes a kind. Slice OUT.2 will refactor the paint
// loop to consult these slots (with the layer-level renderer as
// fallback).

namespace
{

/**
 * @param[in] c Category ordinal.
 * @return NodeDepth/LinkFlow/SubcatchRunoff for matching scope, empty for rain gages/unsupported ordinal; no source lookup.
 */
QString kindDefaultResultVariable(SWMMModelLayer::Category c)
{
    switch (c) {
    case SWMMModelLayer::CatJunctions:
    case SWMMModelLayer::CatOutfalls:
    case SWMMModelLayer::CatStorage:
    case SWMMModelLayer::CatDividers:
        return QStringLiteral("NodeDepth");
    case SWMMModelLayer::CatConduits:
    case SWMMModelLayer::CatPumps:
    case SWMMModelLayer::CatOrifices:
    case SWMMModelLayer::CatWeirs:
    case SWMMModelLayer::CatOutlets:
        return QStringLiteral("LinkFlow");
    case SWMMModelLayer::CatSubcatchments:
        return QStringLiteral("SubcatchRunoff");
    case SWMMModelLayer::CatRainGages:
    case SWMMModelLayer::NumCategories:
        return QString();
    }
    return QString();
}

std::unique_ptr<OpenSWMM::Render::IFeatureRenderer>
makeDefaultKindRenderer(SWMMModelLayer::Category c)
{
    using namespace OpenSWMM::Render;
    // Gap A1.3 — construct through the shared factory so the renderer
    // carries an archetype-appropriate, fully-keyed base symbol (an empty
    // base symbol made paint silently fall back to the legacy ramp).
    // Factory defaults match the old inline construction: viridis ramp +
    // 5 equal intervals.
    auto r = RendererFactory::makeRenderer(QStringLiteral("graduated"),
                                           FeatureSublayer::archetypeFor(c));
    if (auto *g = dynamic_cast<GraduatedRenderer *>(r.get())) {
        g->setClassifyAttribute(kindDefaultResultVariable(c));
        // Gap A2.1 — results-layer kinds classify a per-frame output
        // variable; FixedOverRun keeps colors stable across animation.
        g->setSourceKind(OpenSWMM::Render::AttributeSourceKind::Dynamic);
        g->setRangeMode(OpenSWMM::Render::RangeMode::FixedOverRun);
    }
    return r;
}

} // namespace

bool SWMMResultsLayer::legendNumberFormat(OpenSWMM::Render::NumberLabelFormat *out) const
{
    QList<OpenSWMM::Render::IFeatureRenderer *> renderers;
    for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i)
        renderers.append(kindRenderer(static_cast<SWMMModelLayer::Category>(i)));
    return legendNumberFormatOf(renderers, out);
}

bool SWMMResultsLayer::setLegendNumberFormat(const OpenSWMM::Render::NumberLabelFormat &f)
{
    QList<OpenSWMM::Render::IFeatureRenderer *> renderers;
    for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i)
        renderers.append(kindRenderer(static_cast<SWMMModelLayer::Category>(i)));
    return setLegendNumberFormatOn(renderers, f);
}

OpenSWMM::Render::IFeatureRenderer *SWMMResultsLayer::kindRenderer(SWMMModelLayer::Category c) const
{
    const int i = static_cast<int>(c);
    if (i < 0 || i >= static_cast<int>(m_kindRenderers.size()))
        return nullptr;
    return m_kindRenderers[i].get();
}

void SWMMResultsLayer::setKindRenderer(SWMMModelLayer::Category c,
                                       std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> r)
{
    const int i = static_cast<int>(c);
    if (i < 0 || i >= static_cast<int>(SWMMModelLayer::NumCategories))
        return;
    if (m_kindRenderers.size() < static_cast<size_t>(SWMMModelLayer::NumCategories))
        m_kindRenderers.resize(SWMMModelLayer::NumCategories);
    if (m_kindRenderers[i].get() == r.get())
        return;
    if (auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(r.get()))
        migrateGraduatedOutputAxes(c, *g);
    m_kindRenderers[i] = std::move(r);
    // Slice OUT.2 — installing a new kind renderer invalidates the
    // override cache for that kind; rebuild immediately so the next
    // paint hits the new colors without an extra animation tick.
    rebuildKindFeatureOverrides(c);

    // Keep the lazily-built Rule mirror in sync (two-way). The mirror is
    // what the symbology dialog's kind editors read (ctx.rule path); a
    // stale one-time clone meant selecting a kind showed the renderer
    // state captured when the rule list was FIRST built, not the current
    // style.
    if (!m_ruleKindSyncGuard)
        refreshRuleMirror(c);

    // Slice §Y.2 — renderer swap can flip size / shape / width / dash
    // overrides too (X.15 / X.20), which changes item geometry. Force
    // structural rebuild rather than restyle.
    escalateSceneDirty(SceneDirty::Structural);
    emit rendererChanged();
    emit repaintRequested();
}

// ─── Slice B.5 — Rule Model mirror over per-kind renderers ─────────────

OpenSWMM::Render::RuleList *SWMMResultsLayer::ruleList()
{
    if (!m_ruleList)
        buildRuleListLazy();
    return m_ruleList.get();
}

const OpenSWMM::Render::RuleList *SWMMResultsLayer::ruleList() const
{
    if (!m_ruleList)
        buildRuleListLazy();
    return m_ruleList.get();
}

void SWMMResultsLayer::buildRuleListLazy() const
{
    auto *self = const_cast<SWMMResultsLayer *>(this);
    m_ruleList = std::make_unique<OpenSWMM::Render::RuleList>(self);

    // Walk every Category. Each Rule's name is the matching kindKey
    // ("Junctions", "Conduits", ...) — same vocabulary as B.4 so the
    // Active Rule combo reads identically on model and results layers.
    for (int i = 0; i < SWMMModelLayer::NumCategories; ++i) {
        const SWMMModelLayer::Category c = static_cast<SWMMModelLayer::Category>(i);
        OpenSWMM::Render::IFeatureRenderer *src =
            (i < static_cast<int>(m_kindRenderers.size()))
                ? m_kindRenderers[static_cast<size_t>(i)].get()
                : nullptr;
        std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> cloned =
            src ? src->clone() : std::make_unique<OpenSWMM::Render::SingleSymbolRenderer>();
        auto *rule = m_ruleList->append(std::make_unique<OpenSWMM::Render::Rule>(
            SWMMModelLayer::kindKey(c), std::move(cloned)));

        // Rule-side renderer swaps propagate back through
        // attachRuleToKind → applyRuleToKind, the hook the Style Manager's
        // in-place reload path shares (feedback C1).
        self->attachRuleToKind(rule, c);
    }

    // Feedback C1 — RuleListIO::load repopulates THIS list in place
    // (clear + fromJson), replacing every Rule object; without this the
    // fresh Rules carried no hooks and the loaded renderers never reached
    // the painter. Connected after the loop so the initial appends don't
    // re-install their own clones.
    QObject::connect(m_ruleList.get(), &OpenSWMM::Render::RuleList::ruleListChanged, self,
                     &SWMMResultsLayer::onRuleListRepopulated);

    // Per-frame rebinning is wired in the constructor (gap A1.1) — it
    // drives off m_kindRenderers directly and must not depend on this
    // lazily-built rule-list mirror.
}

void SWMMResultsLayer::attachRuleToKind(OpenSWMM::Render::Rule *rule, SWMMModelLayer::Category c)
{
    if (!rule || rule->property("swmmvis.kindAttached").toBool())
        return;
    rule->setProperty("swmmvis.kindAttached", true);
    QObject::connect(rule, &OpenSWMM::Render::Rule::rendererReplaced, this,
                     [this, c, rule]() { applyRuleToKind(rule, c); });
}

void SWMMResultsLayer::applyRuleToKind(OpenSWMM::Render::Rule *rule, SWMMModelLayer::Category c)
{
    // Push the Rule's renderer through the existing setKindRenderer
    // setter — which rebuilds override caches + escalates structural
    // dirtiness so the next animation tick picks up the new symbol
    // geometry.
    //
    // Slice SS.5 — also back-propagate single-symbol attribute edits onto
    // the matching FeatureSublayerStyle so the painter (which reads
    // line/arrow/marker knobs from the style, not from per-feature
    // override caches) renders the change. No-op when the renderer isn't
    // SingleSymbol — Graduated / Categorized modes feed the painter via
    // the per-feature override caches (see plan §4.5).
    if (!rule)
        return;
    if (auto *r = rule->renderer()) {
        // Guard so setKindRenderer's mirror-refresh doesn't bounce straight
        // back into this Rule (it already holds the new renderer — that's
        // what fired this signal).
        m_ruleKindSyncGuard = true;
        setKindRenderer(c, r->clone());
        m_ruleKindSyncGuard = false;
    }

    // Slice SS.5 — back-propagate to the per-category FeatureSublayerStyle.
    // Marker / Line / Polygon archetypes each pick the matching prop subset.
    using namespace OpenSWMM::Render;
    auto *ssr = dynamic_cast<const SingleSymbolRenderer *>(rule->renderer());
    if (!ssr)
        return;
    const SymbolStyle &style = ssr->symbol();
    if (style.layers.isEmpty())
        return;
    const SymbolLayer &layer = style.layers.first();

    auto *sub = featureSublayer(c);
    if (!sub || !sub->featureStyle())
        return;

    // Common: base-style fallback color (used when neither override cache
    // nor ramp resolves a feature color). For point/polygon this is
    // `fillColor`; for line it's the line `color`. Both flow into
    // FeatureSublayerStyle::color.
    switch (sub->archetype()) {
    case FeatureSublayer::Archetype::Point: {
        auto *st = sub->pointStyle();
        if (!st)
            break;
        const auto spec = MarkerSymbolLayerSpec::fromSymbolLayer(layer);
        st->setColor(spec.fillColor);
        st->setMarkerSizePx(spec.sizePx);
        // PointFeatureSublayerStyle::MarkerShape only models 4 shapes
        // (Circle / Square / Triangle / Diamond / Star — int values 0..4).
        // Richer Z.4 shapes round-trip through the SymbolLayer prop bag but
        // fall back to Circle on the legacy sublayer; same convention as
        // Slice Z.6a step 3 in swmm2dmeshlayer.cpp.
        int shapeIdx = static_cast<int>(spec.shape);
        if (shapeIdx < 0 || shapeIdx > 4)
            shapeIdx = 0;
        st->setShape(static_cast<PointFeatureSublayerStyle::MarkerShape>(shapeIdx));
        break;
    }
    case FeatureSublayer::Archetype::Line: {
        auto *st = sub->lineStyle();
        if (!st)
            break;
        const auto spec = LineSymbolLayerSpec::fromSymbolLayer(layer);
        st->setColor(spec.color);
        st->setLineWidthPx(spec.width);
        st->setDashPattern(spec.penStyle);
        st->setShowFlowArrows(spec.drawArrows);
        st->setArrowLengthPx(spec.arrows.lengthPx);
        st->setArrowWidthPx(spec.arrows.widthPx);
        st->setArrowColor(spec.arrows.color);
        break;
    }
    case FeatureSublayer::Archetype::Polygon: {
        auto *st = sub->polygonStyle();
        if (!st)
            break;
        // Polygon reuses marker keys for fill / outline. The dedicated
        // fillOpacity knob comes from a direct prop read since
        // MarkerSymbolLayerSpec doesn't carry it.
        const auto spec = MarkerSymbolLayerSpec::fromSymbolLayer(layer);
        st->setColor(spec.fillColor);
        st->setOutlineColor(spec.outlineColor);
        st->setOutlineWidthPx(spec.outlineWidth);
        if (layer.props.contains(QStringLiteral("fillOpacity"))) {
            st->setFillOpacity(layer.props.value(QStringLiteral("fillOpacity")).toDouble());
        }
        break;
    }
    }
}

void SWMMResultsLayer::onRuleListRepopulated()
{
    if (!m_ruleList)
        return;
    for (int i = 0; i < m_ruleList->count(); ++i) {
        auto *rule = m_ruleList->at(i);
        if (!rule || rule->property("swmmvis.kindAttached").toBool())
            continue;
        for (int k = 0; k < SWMMModelLayer::NumCategories; ++k) {
            const auto c = static_cast<SWMMModelLayer::Category>(k);
            if (rule->name() != SWMMModelLayer::kindKey(c))
                continue; // foreign rule
            attachRuleToKind(rule, c);
            applyRuleToKind(rule, c);
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Slice DM.1 — IAttributeProvider
// ---------------------------------------------------------------------------
//
// Returns the engine output codes the painter already consumes (see the
// nodeOutCodeForAttribute / linkOutCodeForAttribute /
// subcatchOutCodeForAttribute mappers earlier in this file). Canonical
// keys use the short lower-case form — those are the values the
// Graduated / Categorized renderer's `classifyAttribute()` and the
// FeatureSublayerStyle's `attribute` Q_PROPERTY both round-trip through
// .oswp today. Display strings carry units so the picker reads
// naturally. All entries are isDynamic=true (per animation frame); Z.7's
// "Recompute breaks per frame" keys off this flag.
//
// See RENDERING_DIALOG_DEMO_PLAN.md §2.

QVector<OpenSWMM::Render::AttributeField>
SWMMResultsLayer::availableAttributes(OpenSWMMVis::SwmmCategory cat) const
{
    using OpenSWMM::Render::AttributeField;
    // Switch is over the `cat` parameter (OpenSWMMVis::SwmmCategory); alias L
    // to that enum so the case labels match the switched type. (The matching
    // SWMMModelLayer::Category ordinals are identical, but SWMMModelLayer is
    // only forward-declared in this scope, hence the incomplete-type errors.)
    using L = OpenSWMMVis::SwmmCategory;

    // fromUtf8, not fromLatin1: the display and unit literals below carry
    // "m³", which is two UTF-8 bytes. Decoding those as Latin-1 rendered
    // every volume and flow unit as "mÂ³" wherever a field list is shown --
    // the label expression builder, for one.
    auto make = [](const char *name, const char *display, const char *unit) -> AttributeField {
        AttributeField f;
        f.name = QString::fromLatin1(name);
        f.displayName = QString::fromUtf8(display);
        f.type = QMetaType::Double;
        f.isDynamic = true;
        f.unit = QString::fromUtf8(unit);
        return f;
    };

    QVector<AttributeField> out;
    switch (cat) {
    case L::CatJunctions:
    case L::CatOutfalls:
    case L::CatStorage:
    case L::CatDividers:
        out.append(make("depth", "depth (m)", "m"));
        out.append(make("head", "head (m)", "m"));
        out.append(make("volume", "volume (m³)", "m³"));
        out.append(make("inflow", "inflow (m³/s)", "m³/s"));
        out.append(make("overflow", "overflow (m³/s)", "m³/s"));
        out.append(make("lateralInflow", "lateral inflow (m³/s)", "m³/s"));
        break;
    case L::CatConduits:
    case L::CatPumps:
    case L::CatOrifices:
    case L::CatWeirs:
    case L::CatOutlets:
        out.append(make("flow", "flow (m³/s)", "m³/s"));
        out.append(make("depth", "depth (m)", "m"));
        out.append(make("velocity", "velocity (m/s)", "m/s"));
        out.append(make("capacity", "capacity", ""));
        break;
    case L::CatSubcatchments:
        out.append(make("runoff", "runoff (m³/s)", "m³/s"));
        out.append(make("infiltration", "infiltration (m/s)", "m/s"));
        out.append(make("evaporation", "evaporation (m/s)", "m/s"));
        out.append(make("snowDepth", "snow depth (m)", "m"));
        out.append(make("rainfall", "rainfall (mm/hr)", "mm/hr"));
        out.append(make("gwFlow", "groundwater flow (m³/s)", "m³/s"));
        out.append(make("gwElevation", "groundwater elevation (m)", "m"));
        out.append(make("soilMoisture", "soil moisture", ""));
        break;
    case L::CatRainGages:
        // Rain gages don't carry per-feature engine output today.
        break;
    default:
        break;
    }

    // Y2a — dynamic species (pollutants + the reserved age/temperature
    // columns). N is a property of the RUN, not of the build, so these are
    // appended from the open `.out` rather than enumerated at compile time
    // (GUI plan D-G1). A run with no quality appends nothing, which is why
    // a legacy `.out` shows no species entries at all.
    switch (cat) {
    case L::CatJunctions:
    case L::CatOutfalls:
    case L::CatStorage:
    case L::CatDividers:
    case L::CatConduits:
    case L::CatPumps:
    case L::CatOrifices:
    case L::CatWeirs:
    case L::CatOutlets:
    case L::CatSubcatchments: {
        // V0: the run's species catalog supplies the kind and the units the
        // .out states (ug/L, count/L, hours, deg C), not an assumed mg/L.
        const auto catalog = speciesCatalog();
        for (const auto &s : catalog.entries()) {
            if (!s.in1D())
                continue;
            using namespace OpenSWMMVis::Species;
            AttributeField f;
            f.name = speciesAttributeName(s.name);
            f.displayName = QStringLiteral("%1 [%2]").arg(s.displayLabel(), s.kindBadge());
            f.type = QMetaType::Double;
            f.isDynamic = true;
            f.unit = s.units;
            out.append(f);
        }
        break;
    }
    default:
        break;
    }
    return out;
}

// Y2a — the run's species list, in `.out` order. Read through the public
// reader rather than cached: the layer reopens its handle on reload, and a
// stale cache would silently repoint every species theme by one slot.
// The name is the discriminator (engine A2b) — an hours column and a
// concentration column are otherwise indistinguishable.
QStringList SWMMResultsLayer::speciesNames() const
{
    QStringList out;
    if (!m_handle)
        return out;
    const int n = swmm_output_get_pollut_count(m_handle);
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        const char *id = swmm_output_get_pollut_id(m_handle, i);
        if (id && *id)
            out.append(QString::fromUtf8(id));
    }
    return out;
}

openswmmvis::results::RunSpeciesCatalog SWMMResultsLayer::speciesCatalog(
    const QVector<openswmmvis::io::Mesh2DResultVariable> &meshVariables) const
{
    using openswmmvis::results::RunSpeciesCatalog;
    return RunSpeciesCatalog::fromOutput(
        m_handle, meshVariables,
        RunSpeciesCatalog::declaredFromEngine(m_modelLayer ? m_modelLayer->engine() : nullptr),
        !meshVariables.isEmpty());
}

namespace
{
bool catIsNodeScope(SWMMModelLayer::Category c);
bool catIsLinkScope(SWMMModelLayer::Category c);
}

void SWMMResultsLayer::rebinDynamicRulesIfNeeded()
{
    // Y2a — resolved once per call: species attributes ("qual:<name>")
    // map to POLLUT_BASE + index against THIS run's species list.
    const QStringList species = speciesNames();
    using namespace OpenSWMM::Render;

    // O1-3 — drive off the canonical per-kind renderers (m_kindRenderers),
    // not the m_ruleList mirror. setKindRenderer() never invalidates the
    // lazily-built rule list, so the mirror goes stale after any kind-tree
    // edit; the per-kind renderers are the single source of truth post-MVC
    // switch. For each kind whose Graduated renderer requests
    // PerFrameAutoStretch, re-classify against this frame's samples and
    // refresh the override cache so the next repaint shows the new breaks.
    for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i) {
        if (i >= static_cast<int>(m_kindRenderers.size()))
            break;

        auto *g = dynamic_cast<GraduatedRenderer *>(m_kindRenderers[static_cast<size_t>(i)].get());
        if (!g)
            continue; // only Graduated rebins; Single/Categorized N/A

        if (g->rangeMode() != RangeMode::PerFrameAutoStretch)
            continue;

        const SWMMModelLayer::Category cat = static_cast<SWMMModelLayer::Category>(i);

        // Collect the current step's samples for the renderer's bound
        // attribute via the same lookup rebuildKindFeatureOverrides
        // uses. When no samples are available (variable not loaded,
        // empty file, etc.) skip silently — leave existing breaks.
        const QString attr = g->classifyAttribute();
        const QVector<float> *valuesPtr = nullptr;
        if (catIsNodeScope(cat)) {
            const int outCode = nodeOutCodeForAttribute(attr, species);
            const auto it = m_nodeResultsByVar.constFind(outCode);
            if (it != m_nodeResultsByVar.constEnd())
                valuesPtr = &it.value();
        } else if (catIsLinkScope(cat)) {
            const int outCode = linkOutCodeForAttribute(attr, species);
            const auto it = m_linkResultsByVar.constFind(outCode);
            if (it != m_linkResultsByVar.constEnd())
                valuesPtr = &it.value();
        } else if (cat == SWMMModelLayer::CatSubcatchments) {
            const int outCode = subcatchOutCodeForAttribute(attr, species);
            const auto it = m_subcatchResultsByVar.constFind(outCode);
            if (it != m_subcatchResultsByVar.constEnd())
                valuesPtr = &it.value();
        }
        if (!valuesPtr || valuesPtr->isEmpty())
            continue;

        // autoClassify takes doubles; convert from float storage.
        QVector<double> samples;
        samples.reserve(valuesPtr->size());
        for (float v : *valuesPtr)
            samples.append(static_cast<double>(v));
        g->autoClassify(samples);

        // Refresh per-feature override cache so paint uses the new
        // breaks immediately on the next repaint.
        rebuildKindFeatureOverrides(cat);
    }
}

void SWMMResultsLayer::resetKindRendererToDefaults(SWMMModelLayer::Category c)
{
    setKindRenderer(c, makeDefaultKindRenderer(c));
}

void SWMMResultsLayer::refreshRuleMirror(SWMMModelLayer::Category c)
{
    // Re-clone the live kind renderer into the lazily-built Rule mirror so
    // dialog editors (which read ctx.rule) see the CURRENT state — kind
    // renderers are also mutated in place (setVariable retargeting,
    // run-range re-classification, per-frame rebin), which the
    // setKindRenderer hook alone cannot observe. Signals are blocked: the
    // rule's content is being made equal to the source of truth, so no
    // back-propagation must fire.
    const int i = static_cast<int>(c);
    if (!m_ruleList || i < 0 || i >= static_cast<int>(m_kindRenderers.size()) ||
        !m_kindRenderers[static_cast<size_t>(i)])
        return;
    // Locate the kind's Rule by name rather than by index: a list reloaded
    // from a library file (feedback C1) carries the file's rule order.
    const QString key = SWMMModelLayer::kindKey(c);
    for (int r = 0; r < m_ruleList->count(); ++r) {
        auto *rule = m_ruleList->at(r);
        if (!rule || rule->name() != key)
            continue;
        QSignalBlocker block(rule);
        rule->setRenderer(m_kindRenderers[static_cast<size_t>(i)]->clone());
        break;
    }
}

void SWMMResultsLayer::reclassifyKindsForResolvedRange(int scope, int outCode)
{
    // Y2a — resolved once per call: species attributes ("qual:<name>")
    // map to POLLUT_BASE + index against THIS run's species list.
    const QStringList species = speciesNames();
    using namespace OpenSWMM::Render;
    if (outCode < 0)
        return;

    bool any = false;
    for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i) {
        if (i >= static_cast<int>(m_kindRenderers.size()))
            break;
        const auto c = static_cast<SWMMModelLayer::Category>(i);
        const bool scopeMatch = (scope == 0 && catIsNodeScope(c)) ||
                                (scope == 1 && catIsLinkScope(c)) ||
                                (scope == 2 && catIsSubcatchScope(c));
        if (!scopeMatch)
            continue;

        auto *g = dynamic_cast<GraduatedRenderer *>(m_kindRenderers[static_cast<size_t>(i)].get());
        if (!g || g->rangeMode() != RangeMode::FixedOverRun)
            continue;

        const QString attr = g->classifyAttribute();
        const int krCode = (scope == 0)   ? nodeOutCodeForAttribute(attr, species)
                           : (scope == 1) ? linkOutCodeForAttribute(attr, species)
                                          : subcatchOutCodeForAttribute(attr, species);
        if (krCode != outCode)
            continue;

        // Drop frame-derived breaks; the rebuild below re-classifies with
        // the run extremes appended (the cache is now populated).
        g->clearBreaks();
        rebuildKindFeatureOverrides(c);
        any = true;
    }

    // Size channels sized from this frame while the run scan was pending.
    if (scope == 0 || scope == 1) {
        for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i) {
            const auto c = static_cast<SWMMModelLayer::Category>(i);
            if (scope == 0 ? !catIsNodeScope(c) : !catIsLinkScope(c))
                continue;
            const SizeChannel *ch = sublayerSizeChannel(featureSublayer(c));
            if (!ch || !ch->enabled || ch->rangeMode != RangeMode::FixedOverRun)
                continue;
            const int chCode = scope == 0 ? nodeOutCodeForAttribute(ch->attribute, species)
                                          : linkOutCodeForAttribute(ch->attribute, species);
            if (chCode != outCode)
                continue;
            rebuildKindFeatureOverrides(c);
            any = true;
        }
    }
    if (any)
        escalateSceneDirty(SceneDirty::Values);
    // repaintRequested is emitted by the caller (scan-completion hook).
}

bool SWMMResultsLayer::kindRendererIsDefault(SWMMModelLayer::Category c) const
{
    const auto *kr = kindRenderer(c);
    if (!kr)
        return true; // empty slot — nothing to persist either way

    const auto def = makeDefaultKindRenderer(c);
    if (!def || kr->rendererId() != def->rendererId())
        return false;

    // Compare normalized JSON: classification breaks and the sampled ramp
    // range are derived from the data, not user intent — strip them so a
    // default renderer that has merely classified still counts as default.
    auto normalize = [](QJsonObject j) {
        j.remove(QStringLiteral("lastBreaks"));
        QJsonObject ramp = j.value(QStringLiteral("ramp")).toObject();
        ramp.remove(QStringLiteral("minValue"));
        ramp.remove(QStringLiteral("maxValue"));
        j.insert(QStringLiteral("ramp"), ramp);
        return j;
    };
    return normalize(kr->toJson()) == normalize(def->toJson());
}

// ----- Gap B1 — legend-as-editor facade (mirrors SWMMModelLayer X4) --------

namespace
{
// Kind-qualified legend class key separator; never appears in renderer
// class keys, so the split is unambiguous. Same convention as
// SWMMModelLayer's X4 facade.
const QChar kResultsKindClassSep = QChar(0x1F);

/**
 * @param[in] key Exact kindKey/U+001F/inner-key string.
 * @param[out] catOut Optional matching category destination.
 * @param[out] innerOut Optional suffix destination, allowed empty.
 * @return True when prefix matches a known kind, false without modifying outputs for missing separator/unknown prefix; later separators remain inside suffix.
 */
bool decodeResultsLegendClassKey(const QString &key, SWMMModelLayer::Category *catOut,
                                 QString *innerOut)
{
    const int sep = key.indexOf(kResultsKindClassSep);
    if (sep < 0)
        return false;
    const QString kk = key.left(sep);
    for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i) {
        const auto c = static_cast<SWMMModelLayer::Category>(i);
        if (SWMMModelLayer::kindKey(c) == kk) {
            if (catOut)
                *catOut = c;
            if (innerOut)
                *innerOut = key.mid(sep + 1);
            return true;
        }
    }
    return false;
}
} // namespace

QList<OpenSWMM::Render::LegendSymbolItem> SWMMResultsLayer::legendSymbolItems()
{
    // The renderer-driven sublayer walk already aggregates per-kind rows
    // (gap A2.3); it is the single source the legend views should read.
    auto rows = sublayerLegendItems();
    for (auto *sub : sublayers())
        if (dynamic_cast<openswmmvis::trace::TraceSublayer *>(sub) && sub->isVisible())
            rows.append(sub->legendSymbolItems());
    return rows;
}

bool SWMMResultsLayer::supportsClassEdit(OpenSWMM::Render::ClassEditKind kind) const
{
    for (size_t i = 0; i < m_kindRenderers.size(); ++i) {
        if (m_kindRenderers[i] && m_kindRenderers[i]->supportsClassEdit(kind))
            return true;
    }
    return false;
}

QColor SWMMResultsLayer::colorForClass(const QString &classKey) const
{
    SWMMModelLayer::Category c;
    QString inner;
    if (!decodeResultsLegendClassKey(classKey, &c, &inner))
        return {};
    auto *r = kindRenderer(c);
    return r ? r->colorForClass(inner) : QColor{};
}

void SWMMResultsLayer::setColorForClass(const QString &classKey, const QColor &color)
{
    SWMMModelLayer::Category c;
    QString inner;
    if (!decodeResultsLegendClassKey(classKey, &c, &inner))
        return;
    auto *r = kindRenderer(c);
    if (!r)
        return;
    r->setColorForClass(inner, color);
    // The renderer is plain C++ — refresh the override cache + repaint so
    // map and legend update together.
    rebuildKindFeatureOverrides(c);
    escalateSceneDirty(SceneDirty::Values);
    emit repaintRequested();
}

qreal SWMMResultsLayer::sizeForClass(const QString &classKey) const
{
    SWMMModelLayer::Category c;
    QString inner;
    if (!decodeResultsLegendClassKey(classKey, &c, &inner))
        return -1.0;
    auto *r = kindRenderer(c);
    return r ? r->sizeForClass(inner) : -1.0;
}

// ---------------------------------------------------------------------------
// Slice OUT.2 — per-feature override cache
// ---------------------------------------------------------------------------

namespace
{

// Stringified SWMMResultVariable enumerator (matches what CTX.1 puts in
// the Graduated tab's Attribute combo, so renderer.classifyAttribute()
// can compare cleanly).
QString variableEnumName(SWMMResultVariable v)
{
    switch (v) {
    case SWMMResultVariable::NodeDepth:
        return QStringLiteral("NodeDepth");
    case SWMMResultVariable::NodeHead:
        return QStringLiteral("NodeHead");
    case SWMMResultVariable::NodeVolume:
        return QStringLiteral("NodeVolume");
    case SWMMResultVariable::NodeInflow:
        return QStringLiteral("NodeInflow");
    case SWMMResultVariable::NodeOverflow:
        return QStringLiteral("NodeOverflow");
    case SWMMResultVariable::NodeLateralInflow:
        return QStringLiteral("NodeLateralInflow");
    case SWMMResultVariable::LinkFlow:
        return QStringLiteral("LinkFlow");
    case SWMMResultVariable::LinkDepth:
        return QStringLiteral("LinkDepth");
    case SWMMResultVariable::LinkVelocity:
        return QStringLiteral("LinkVelocity");
    case SWMMResultVariable::LinkCapacity:
        return QStringLiteral("LinkCapacity");
    case SWMMResultVariable::SubcatchRunoff:
        return QStringLiteral("SubcatchRunoff");
    case SWMMResultVariable::SubcatchInfiltration:
        return QStringLiteral("SubcatchInfiltration");
    case SWMMResultVariable::SubcatchEvaporation:
        return QStringLiteral("SubcatchEvaporation");
    case SWMMResultVariable::SubcatchSnowDepth:
        return QStringLiteral("SubcatchSnowDepth");
    case SWMMResultVariable::SubcatchRainfall:
        return QStringLiteral("SubcatchRainfall");
    case SWMMResultVariable::SubcatchGwFlow:
        return QStringLiteral("SubcatchGwFlow");
    case SWMMResultVariable::SubcatchGwElevation:
        return QStringLiteral("SubcatchGwElevation");
    case SWMMResultVariable::SubcatchSoilMoisture:
        return QStringLiteral("SubcatchSoilMoisture");
    }
    return QString();
}

bool catIsNodeScope(SWMMModelLayer::Category c)
{
    return c == SWMMModelLayer::CatJunctions || c == SWMMModelLayer::CatOutfalls ||
           c == SWMMModelLayer::CatStorage || c == SWMMModelLayer::CatDividers;
}

bool catIsLinkScope(SWMMModelLayer::Category c)
{
    return c == SWMMModelLayer::CatConduits || c == SWMMModelLayer::CatPumps ||
           c == SWMMModelLayer::CatOrifices || c == SWMMModelLayer::CatWeirs ||
           c == SWMMModelLayer::CatOutlets;
}

bool catIsSubcatchScope(SWMMModelLayer::Category c)
{
    return c == SWMMModelLayer::CatSubcatchments;
}

/**
 * @param[in] c Category ordinal.
 * @param[in] v Layer variable/raw-cast ordinal.
 * @return Whether enum-range scope predicates and category scope agree; isSubcatchVar() includes unsupported larger ordinals.
 */
bool catMatchesVariable(SWMMModelLayer::Category c, SWMMResultVariable v)
{
    if (isNodeVar(v))
        return catIsNodeScope(c);
    if (isLinkVar(v))
        return catIsLinkScope(c);
    if (isSubcatchVar(v))
        return catIsSubcatchScope(c);
    return false;
}

// Extract a QColor from a SymbolStyle. Gap A1.2 — delegates to
// SymbolProps::firstColor, which tolerates both encodings AND checks both
// grammar keys ("color" then "fillColor"). The old "color"-only read made
// single-symbol marker base symbols (keyed "fillColor") silently fall back
// to the legacy ramp color.
/**
 * @param[in] s Symbol style read without modification.
 * @param[in] fallback Color used by SymbolProps::firstColor() when no usable prop resolves.
 * @return Invalid color for style.opacity<=zero, otherwise first supported color/fillColor property or fallback. Positive overall opacity is not multiplied into color alpha here.
 */
QColor extractStyleColor(const OpenSWMM::Render::SymbolStyle &s, QColor fallback)
{
    if (s.opacity <= 0)
        return QColor();
    return OpenSWMM::Render::SymbolProps::firstColor(s, fallback);
}

/**
 * @param[in] s Symbol style whose first layer alone is inspected.
 * @return Convertible size property, or minus one for missing layer/property/conversion failure. Logical pixel magnitude, without finite/range enforcement.
 */
double extractStyleSize(const OpenSWMM::Render::SymbolStyle &s)
{
    if (s.layers.isEmpty())
        return -1.0;
    const QVariant v = s.layers.first().props.value(QStringLiteral("size"));
    bool ok = false;
    const double d = v.toDouble(&ok);
    return ok ? d : -1.0;
}

/**
 * @param[in] s Symbol style whose first layer alone is inspected.
 * @return Convertible width property, or minus one for missing layer/property/conversion failure. Logical pixel magnitude, without finite/range enforcement.
 */
double extractStyleWidth(const OpenSWMM::Render::SymbolStyle &s)
{
    if (s.layers.isEmpty())
        return -1.0;
    const QVariant v = s.layers.first().props.value(QStringLiteral("width"));
    bool ok = false;
    const double d = v.toDouble(&ok);
    return ok ? d : -1.0;
}

/**
 * @param[in] s Symbol style whose first layer alone is inspected.
 * @return Convertible shape property, or minus one for missing layer/property/conversion failure. Raw ordinal without enum-range validation; string shape names are not resolved.
 */
int extractStyleShape(const OpenSWMM::Render::SymbolStyle &s)
{
    if (s.layers.isEmpty())
        return -1;
    const QVariant v = s.layers.first().props.value(QStringLiteral("shape"));
    bool ok = false;
    const int i = v.toInt(&ok);
    return ok ? i : -1;
}

/**
 * @param[in] s Symbol style whose first layer alone is inspected.
 * @return Convertible dash property, or minus one for missing layer/property/conversion failure. Raw ordinal without enum-range validation; string shape names are not resolved.
 */
int extractStyleDash(const OpenSWMM::Render::SymbolStyle &s)
{
    if (s.layers.isEmpty())
        return -1;
    const QVariant v = s.layers.first().props.value(QStringLiteral("dash"));
    bool ok = false;
    const int i = v.toInt(&ok);
    return ok ? i : -1;
}

} // namespace

void SWMMResultsLayer::rebuildKindFeatureOverrides(SWMMModelLayer::Category c)
{
    const int idx = static_cast<int>(c);
    if (idx < 0 || idx >= static_cast<int>(SWMMModelLayer::NumCategories))
        return;
    // A range scan that finishes after the project closed arrives here with
    // the model already deleted; there is nothing left to style.
    if (!m_modelLayer)
        return;

    m_kindFeatureColors[idx].clear();
    m_kindFeatureSizes[idx].clear();
    m_kindFeatureWidths[idx].clear();
    m_kindFeatureShapes[idx].clear();
    m_kindFeatureDashes[idx].clear();
    m_kindUsesOverrides[idx] = false;
    m_kindSizeRange[idx] = {};

    if (!m_modelLayer || !m_handle)
        return;

    OpenSWMM::Render::IFeatureRenderer *kr = kindRenderer(c);
    if (!kr)
        return; // no override; paint falls back to ramp

    // Slice S3 — drive the cache off the renderer's own classify attribute
    // instead of the (legacy) layer-wide m_variable. Each kind renderer
    // can target its own attribute (LinkFlow vs LinkDepth vs LinkCapacity)
    // independently of what the layer's primary variable is, so the
    // graduated-Conduits-while-NodeDepth-active case works.
    QString classifyAttr;
    if (auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(kr))
        classifyAttr = g->classifyAttribute();
    else if (auto *cz = dynamic_cast<OpenSWMM::Render::CategorizedRenderer *>(kr))
        classifyAttr = cz->classifyAttribute();
    // SingleSymbolRenderer / RuleBasedRenderer (no classify attr) fall
    // through with an empty classifyAttr; that's fine — symbolFor returns
    // the static symbol and the per-feature cache still gets populated.

    const int count = m_modelLayer->categoryCount(c);
    if (count <= 0)
        return;

    m_kindFeatureColors[idx].resize(count);
    m_kindFeatureSizes[idx].resize(count);
    m_kindFeatureWidths[idx].resize(count);
    m_kindFeatureWidths[idx].fill(-1.0);
    m_kindFeatureShapes[idx].resize(count);
    m_kindFeatureShapes[idx].fill(-1);
    m_kindFeatureDashes[idx].resize(count);
    m_kindFeatureDashes[idx].fill(-1);

    // Choose the right (outputIdxMap, perVarResults) pair for the scope.
    // For each row we look up the feature's output index then pull the
    // value from the per-var cache keyed by the renderer's attribute.
    // Gap A2.2 — `scopeOutCode` is kept so the classification step below
    // can consult the full-run attribute-range cache for FixedOverRun.
    // Species ("qual:<name>") resolve by name, the lookup that fetched the
    // run's data; the hydraulic-only form misses them and paints one bin.
    const QStringList species = speciesNames();
    const QHash<QString, int> *outIdxMap = nullptr;
    const QVector<float> *valuesPtr = nullptr;
    int scopeOutCode = -1;
    if (catIsNodeScope(c)) {
        outIdxMap = &m_nodeOutputIdx;
        scopeOutCode = nodeOutCodeForAttribute(classifyAttr, species);
        const auto it = m_nodeResultsByVar.constFind(scopeOutCode);
        if (it != m_nodeResultsByVar.constEnd())
            valuesPtr = &it.value();
    } else if (catIsLinkScope(c)) {
        outIdxMap = &m_linkOutputIdx;
        scopeOutCode = linkOutCodeForAttribute(classifyAttr, species);
        const auto it = m_linkResultsByVar.constFind(scopeOutCode);
        if (it != m_linkResultsByVar.constEnd())
            valuesPtr = &it.value();
    } else if (catIsSubcatchScope(c)) {
        outIdxMap = &m_subcatchOutputIdx;
        scopeOutCode = subcatchOutCodeForAttribute(classifyAttr, species);
        const auto it = m_subcatchResultsByVar.constFind(scopeOutCode);
        if (it != m_subcatchResultsByVar.constEnd())
            valuesPtr = &it.value();
    } else {
        return;
    }

    // Categorized renderers classify on a *string* attribute pulled from
    // the model's identifyByName map ("tag", "Link type", "shape", …),
    // not from the numeric per-var results cache.  Detect this case so
    // the symbolFor call below can hand the renderer the right value
    // type — without this branch the categorized leg always falls back
    // to fallbackSymbol() and every feature paints the same color.
    const bool useStringAttrLookup =
        (dynamic_cast<OpenSWMM::Render::CategorizedRenderer *>(kr) != nullptr) &&
        !classifyAttr.isEmpty() && valuesPtr == nullptr;

    // Slice X.21 — populate the per-(category, attr) cache once, then
    // every feature row reads from a flat QVector<QString> instead of
    // hitting identifyByName (a linear scan over the cached SoA every
    // call).  Topology is invariant to time, so the cache is safe to
    // keep across animation ticks until the model layer reports a
    // schema change.
    const QString cacheKey = QString::number(idx) + QLatin1Char('/') + classifyAttr;
    const QVector<QString> *stringAttrs = nullptr;
    if (useStringAttrLookup) {
        auto it = m_categoricalAttrCache.find(cacheKey);
        if (it == m_categoricalAttrCache.end() || it.value().size() != count) {
            QVector<QString> values;
            values.reserve(count);
            for (int row = 0; row < count; ++row) {
                const QString name = m_modelLayer->objectNameAt(c, row);
                const QVariantMap byName = m_modelLayer->identifyByName(name);
                values.push_back(byName.value(classifyAttr).toString());
            }
            it = m_categoricalAttrCache.insert(cacheKey, std::move(values));
        }
        stringAttrs = &it.value();
    }

    // Slice S3 — gather samples for autoClassify (graduated renderer
    // needs real data to compute meaningful breaks; the freshly-installed
    // renderer has empty m_lastBreaks and a default [0,1] ramp range, so
    // without this the binner collapses every feature into the same bin).
    QVector<double> values;
    values.reserve(count);
    for (int row = 0; row < count; ++row) {
        const QString name = m_modelLayer->objectNameAt(c, row);
        if (outIdxMap && valuesPtr) {
            const auto it = outIdxMap->constFind(name);
            if (it != outIdxMap->constEnd()) {
                const int outIdx = it.value();
                if (outIdx >= 0 && outIdx < valuesPtr->size()) {
                    const double v = static_cast<double>(valuesPtr->at(outIdx));
                    if (std::isfinite(v))
                        values.push_back(v);
                }
            }
        }
    }
    // F4 — shared classify gate (same isEmpty + non-empty-samples condition as
    // the model layer) so the two rebuild paths cannot drift.
    //
    // Gap A2.2 — classification honors the renderer's RangeMode:
    //   FixedUser          — never auto-classify; the user's range lives in
    //                        the ramp (setRange) and empty breaks fall back
    //                        to the painter's inline equal-interval over it.
    //   FixedOverRun       — "fixed over the RUN", not "fixed at whatever
    //                        frame was showing": extend the current frame's
    //                        samples with the full-run extremes from the
    //                        async attribute-range cache so breaks span the
    //                        whole simulation. While the scan is pending the
    //                        frame samples stand in; the scan-completion
    //                        hook re-classifies (reclassifyKindsForResolvedRange).
    //   PerFrameAutoStretch — classify from this frame's samples;
    //                        rebinDynamicRulesIfNeeded refreshes per tick.
    if (auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(kr)) {
        using OpenSWMM::Render::RangeMode;
        if (g->rangeMode() == RangeMode::FixedOverRun &&
            g->sourceKind() == OpenSWMM::Render::AttributeSourceKind::Dynamic &&
            scopeOutCode >= 0) {
            const QHash<int, QPair<double, double>> *rangeCache = nullptr;
            if (catIsNodeScope(c))
                rangeCache = &m_nodeAttributeRange;
            else if (catIsLinkScope(c))
                rangeCache = &m_linkAttributeRange;
            else if (catIsSubcatchScope(c))
                rangeCache = &m_subcatchAttributeRange;
            if (rangeCache) {
                const auto it = rangeCache->constFind(scopeOutCode);
                if (it != rangeCache->constEnd()) {
                    values.append(it.value().first);
                    values.append(it.value().second);
                } else {
                    // Kick the async scan; completion re-classifies.
                    if (catIsNodeScope(c))
                        ensureNodeAttributeRange(scopeOutCode);
                    else if (catIsLinkScope(c))
                        ensureLinkAttributeRange(scopeOutCode);
                    else if (catIsSubcatchScope(c))
                        ensureSubcatchAttributeRange(scopeOutCode);
                }
            }
            OpenSWMM::Render::GraduatedRenderer::classifyIfNeeded(g, values);
        } else if (g->rangeMode() != RangeMode::FixedUser) {
            OpenSWMM::Render::GraduatedRenderer::classifyIfNeeded(g, values);
        }
    }

    // Independent size attribute (size/width axes driven by a different
    // result variable than the color classification). Resolve its per-var
    // results vector and make sure the renderer has a value range to
    // normalize against — preferring the full-run attribute-range cache,
    // falling back to this frame's extremes while the async scan runs.
    const QVector<float> *sizeValuesPtr = nullptr;
    QString sizeAttr;
    if (auto *g = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(kr)) {
        if (g->sizeAxisIndependent() && (g->outputSizeEnabled() || g->outputWidthEnabled())) {
            sizeAttr = g->sizeAttribute();
            int sizeOutCode = -1;
            const QHash<int, QPair<double, double>> *rangeCache = nullptr;
            if (catIsNodeScope(c)) {
                sizeOutCode = nodeOutCodeForAttribute(sizeAttr, species);
                const auto it = m_nodeResultsByVar.constFind(sizeOutCode);
                if (it != m_nodeResultsByVar.constEnd())
                    sizeValuesPtr = &it.value();
                rangeCache = &m_nodeAttributeRange;
            } else if (catIsLinkScope(c)) {
                sizeOutCode = linkOutCodeForAttribute(sizeAttr, species);
                const auto it = m_linkResultsByVar.constFind(sizeOutCode);
                if (it != m_linkResultsByVar.constEnd())
                    sizeValuesPtr = &it.value();
                rangeCache = &m_linkAttributeRange;
            } else if (catIsSubcatchScope(c)) {
                sizeOutCode = subcatchOutCodeForAttribute(sizeAttr, species);
                const auto it = m_subcatchResultsByVar.constFind(sizeOutCode);
                if (it != m_subcatchResultsByVar.constEnd())
                    sizeValuesPtr = &it.value();
                rangeCache = &m_subcatchAttributeRange;
            }
            if (sizeOutCode >= 0 && rangeCache) {
                const auto it = rangeCache->constFind(sizeOutCode);
                if (it != rangeCache->constEnd()) {
                    if (it.value().second > it.value().first)
                        g->setSizeValueRange(it.value().first, it.value().second);
                } else {
                    // Kick the async full-run scan; meanwhile stand in with
                    // this frame's extremes so sizes render immediately.
                    if (catIsNodeScope(c))
                        ensureNodeAttributeRange(sizeOutCode);
                    else if (catIsLinkScope(c))
                        ensureLinkAttributeRange(sizeOutCode);
                    else if (catIsSubcatchScope(c))
                        ensureSubcatchAttributeRange(sizeOutCode);
                    if (!g->sizeValueRangeValid() && sizeValuesPtr) {
                        double mn = std::numeric_limits<double>::infinity();
                        double mx = -std::numeric_limits<double>::infinity();
                        for (const float fv : *sizeValuesPtr) {
                            const double dv = static_cast<double>(fv);
                            if (!std::isfinite(dv))
                                continue;
                            mn = std::min(mn, dv);
                            mx = std::max(mx, dv);
                        }
                        if (mx > mn)
                            g->setSizeValueRange(mn, mx);
                    }
                }
            }
        }
    }

    for (int row = 0; row < count; ++row) {
        const QString name = m_modelLayer->objectNameAt(c, row);
        double value = std::numeric_limits<double>::quiet_NaN();
        if (outIdxMap && valuesPtr) {
            const auto it = outIdxMap->constFind(name);
            if (it != outIdxMap->constEnd()) {
                const int outIdx = it.value();
                if (outIdx >= 0 && outIdx < valuesPtr->size())
                    value = static_cast<double>(valuesPtr->at(outIdx));
            }
        }

        QVariantMap attrs;
        if (!classifyAttr.isEmpty() && std::isfinite(value))
            attrs.insert(classifyAttr, value);
        if (useStringAttrLookup && stringAttrs) {
            // Slice X.21 — cached lookup, populated once per (category,
            // classifyAttr) at the top of the function.
            attrs.insert(classifyAttr, stringAttrs->value(row));
        }
        // Independent size attribute — hand symbolFor this feature's value
        // for the size/width axes alongside the classify value.
        if (sizeValuesPtr && outIdxMap) {
            const auto it = outIdxMap->constFind(name);
            if (it != outIdxMap->constEnd()) {
                const int outIdx = it.value();
                if (outIdx >= 0 && outIdx < sizeValuesPtr->size()) {
                    const double sv = static_cast<double>(sizeValuesPtr->at(outIdx));
                    if (std::isfinite(sv))
                        attrs.insert(sizeAttr, sv);
                }
            }
        }

        OpenSWMM::Render::FeatureRef ref;
        ref.featureIndex = row;
        ref.categoryHint = SWMMModelLayer::kindKey(c);

        const auto style = kr->symbolFor(ref, attrs);
        // Fallback color when the renderer didn't (or couldn't) classify:
        // sample the layer-level ramp so the canvas still has a sensible
        // color instead of an invalid hole.
        const QColor rampCol = std::isfinite(value) ? m_colorRamp.colorForValue(value) : QColor();
        m_kindFeatureColors[idx][row] = extractStyleColor(style, rampCol);

        // A Graduated renderer drives geometry ONLY through its explicit
        // output axes. Its base symbol is an archetype skeleton (gap A1.3)
        // whose size/width/shape/dash are placeholders, NOT user intent —
        // caching them here would shadow the sublayer style's knobs
        // (markerSizePx / lineWidthPx / shape / dashPattern), which is
        // exactly the "changing conduit thickness does nothing" bug.
        // SingleSymbol / Categorized symbols are user-authored, so their
        // geometry props remain authoritative.
        if (auto *gKr = dynamic_cast<OpenSWMM::Render::GraduatedRenderer *>(kr)) {
            m_kindFeatureSizes[idx][row] =
                gKr->outputSizeEnabled() ? extractStyleSize(style) : -1.0;
            m_kindFeatureWidths[idx][row] =
                gKr->outputWidthEnabled() ? extractStyleWidth(style) : -1.0;
            m_kindFeatureShapes[idx][row] = -1;
            m_kindFeatureDashes[idx][row] = -1;
        } else {
            m_kindFeatureSizes[idx][row] = extractStyleSize(style);
            m_kindFeatureWidths[idx][row] = extractStyleWidth(style);
            m_kindFeatureShapes[idx][row] = extractStyleShape(style);
            m_kindFeatureDashes[idx][row] = extractStyleDash(style);
        }
    }

    applySizeChannel(c);
    m_kindUsesOverrides[idx] = true;
}

void SWMMResultsLayer::migrateGraduatedOutputAxes(SWMMModelLayer::Category c,
                                                  OpenSWMM::Render::GraduatedRenderer &g)
{
    // On results layers the sublayer style's size channel replaces the
    // Graduated "Size / Width by value" axes. Every install path (style file,
    // dialog snapshot, .oswp) reaches here, so a style authored with the axes
    // carries them over once — unless the kind already has a channel — and
    // the renderer's axes are switched off so only one mechanism sizes.
    if (!g.outputSizeEnabled() && !g.outputWidthEnabled())
        return;
    using OpenSWMM::Render::SizeChannel;
    auto seed = [&g](SizeChannel ch, double minPx, double maxPx) {
        ch.enabled = true;
        ch.attribute = g.effectiveSizeAttribute();
        ch.transform = SizeChannel::Transform::Linear;
        // The axes mapped the full run's extremes (sizeValueMin/Max are
        // sampled from the run, not entered by the user) onto min..max px.
        ch.rangeMode = OpenSWMM::Render::RangeMode::FixedOverRun;
        ch.zeroBased = false;
        ch.minPx = minPx;
        ch.maxPx = maxPx;
        return ch;
    };
    auto *sub = featureSublayer(c);
    if (auto *ps = sub ? sub->pointStyle() : nullptr) {
        if (g.outputSizeEnabled() && !ps->sizeChannel().enabled) {
            ps->setSizeChannel(seed(ps->sizeChannel(), g.outputSizeMin(), g.outputSizeMax()));
            qCDebug(lcLoadResults)
                << "migrated Graduated size axis to size channel for" << SWMMModelLayer::kindKey(c);
        }
    } else if (auto *ls = sub ? sub->lineStyle() : nullptr) {
        if (!ls->widthChannel().enabled) {
            const bool w = g.outputWidthEnabled();
            ls->setWidthChannel(seed(ls->widthChannel(), w ? g.outputWidthMin() : g.outputSizeMin(),
                                     w ? g.outputWidthMax() : g.outputSizeMax()));
            qCDebug(lcLoadResults) << "migrated Graduated width axis to width channel for"
                                   << SWMMModelLayer::kindKey(c);
        }
    }
    g.setOutputSizeEnabled(false);
    g.setOutputWidthEnabled(false);
}

void SWMMResultsLayer::applySizeChannel(SWMMModelLayer::Category c)
{
    // Size channel — the sublayer style drives marker size / stroke width
    // from its own result variable, whatever renderer colored the kind.
    // Runs after the renderer pass, so it takes precedence over any size
    // the renderer wrote.
    const int idx = static_cast<int>(c);
    m_kindSizeRange[idx] = {};
    const OpenSWMM::Render::SizeChannel *ch = sublayerSizeChannel(featureSublayer(c));
    if (!ch || !ch->enabled || ch->attribute.isEmpty())
        return;

    const bool point = catIsNodeScope(c);
    const QStringList species = speciesNames();
    const int outCode = point ? nodeOutCodeForAttribute(ch->attribute, species)
                              : linkOutCodeForAttribute(ch->attribute, species);
    const auto &byVar = point ? m_nodeResultsByVar : m_linkResultsByVar;
    const auto vit = byVar.constFind(outCode);
    if (outCode < 0 || vit == byVar.constEnd())
        return;
    const QVector<float> &values = vit.value();
    const QHash<QString, int> &outIdx = point ? m_nodeOutputIdx : m_linkOutputIdx;

    double lo = std::numeric_limits<double>::infinity();
    double hi = -lo;
    using OpenSWMM::Render::RangeMode;
    if (ch->rangeMode == RangeMode::FixedUser) {
        lo = ch->userMin;
        hi = ch->userMax;
    } else {
        bool haveRun = false;
        if (ch->rangeMode == RangeMode::FixedOverRun) {
            const auto &cache = point ? m_nodeAttributeRange : m_linkAttributeRange;
            const auto it = cache.constFind(outCode);
            if (it != cache.constEnd()) {
                lo = it.value().first;
                hi = it.value().second;
                haveRun = true;
            } else if (point) {
                ensureNodeAttributeRange(outCode); // completion rebuilds
            } else {
                ensureLinkAttributeRange(outCode);
            }
        }
        // Each frame — or the whole run while its scan is still pending.
        if (!haveRun) {
            for (const float fv : values) {
                const double dv = static_cast<double>(fv);
                if (!std::isfinite(dv))
                    continue;
                lo = std::min(lo, dv);
                hi = std::max(hi, dv);
            }
        }
    }
    if (!(hi >= lo))
        return;
    m_kindSizeRange[idx] = {ch->effectiveLow(lo), hi};

    QVector<double> &sizes = point ? m_kindFeatureSizes[idx] : m_kindFeatureWidths[idx];
    const int count = m_modelLayer->categoryCount(c);
    sizes.resize(count);
    for (int row = 0; row < count; ++row) {
        double px = -1.0;
        const auto it = outIdx.constFind(m_modelLayer->objectNameAt(c, row));
        if (it != outIdx.constEnd() && it.value() >= 0 && it.value() < values.size()) {
            const double v = ch->pixels(static_cast<double>(values.at(it.value())), lo, hi);
            // Paint reads <= 0 as "no override"; a 0 px minimum still overrides
            // (the painters clamp to their own floor).
            if (std::isfinite(v))
                px = std::max(v, 1e-3);
        }
        sizes[row] = px;
    }
}

void SWMMResultsLayer::rebuildAllActiveKindFeatureOverrides()
{
    // Slice S3 — drop the scope-match gating. rebuildKindFeatureOverrides
    // is now variable-agnostic (drives off the renderer's classifyAttribute)
    // so we can rebuild every category unconditionally; the function self-
    // exits when no renderer is installed for the kind.
    for (int i = 0; i < static_cast<int>(SWMMModelLayer::NumCategories); ++i)
        rebuildKindFeatureOverrides(static_cast<SWMMModelLayer::Category>(i));
}

void SWMMResultsLayer::autoStretchColorRamp()
{
    // Lazy: dispatch the full-period scan to a background thread so
    // callers (project open / post-sim auto-load / manual add) never
    // block the UI. On large outputs (West Whiteland's 427 MB .out)
    // the synchronous version cost several seconds of frozen UI.
    if (!m_handle || m_totalSteps <= 0)
        return;

    RangeKind kind;
    int outCode = -1;
    if (isNodeVar(m_variable)) {
        kind = RangeKind::Node;
        outCode = nodeVar(m_variable);
    } else if (isLinkVar(m_variable)) {
        kind = RangeKind::Link;
        outCode = linkVar(m_variable);
    } else if (isSubcatchVar(m_variable)) {
        kind = RangeKind::Subcatch;
        outCode = subcatchVar(m_variable);
    } else
        return;
    if (outCode < 0)
        return;

    const QString path = m_resultsFilePath;
    const int totalSteps = m_totalSteps;
    QPointer<SWMMResultsLayer> self(this);
    QtConcurrent::run([self, path, kind, outCode, totalSteps]() {
        const auto range = scanRangeBlocking(path, kind, outCode, totalSteps);
        QMetaObject::invokeMethod(
            qApp,
            [self, range]() {
                if (!self)
                    return;
                self->m_colorRamp.minValue = range.first;
                self->m_colorRamp.maxValue = range.second;
                emit self->repaintRequested();
            },
            Qt::QueuedConnection);
    });
}

// ---------------------------------------------------------------------------
// Legend
// ---------------------------------------------------------------------------

bool SWMMResultsLayer::showLegend() const
{
    return m_showLegend;
}

void SWMMResultsLayer::setShowLegend(bool show)
{
    if (m_showLegend == show)
        return;
    m_showLegend = show;
    emit showLegendChanged(m_showLegend);
    emit repaintRequested();
}

// ---------------------------------------------------------------------------
// OpenSWMMVisLayer interface
// ---------------------------------------------------------------------------

void SWMMResultsLayer::onCanvasCRSChanged(const SpatialReferenceSystem *newCanvasSRS)
{
    if (m_transform) {
        OCTDestroyCoordinateTransformation(
            reinterpret_cast<OGRCoordinateTransformationH>(m_transform));
        m_transform = nullptr;
    }

    if (!srs() || !newCanvasSRS)
        return;

    OGRSpatialReference *srcRef = srs()->ogrSpatialReference();
    OGRSpatialReference *dstRef = newCanvasSRS->ogrSpatialReference();

    if (!srcRef || !dstRef || srcRef->IsSame(dstRef))
        return;

    m_transform = OGRCreateCoordinateTransformation(srcRef, dstRef);

    // Slice §Y.2 — canvas CRS change invalidates every cached scene
    // coordinate; force a structural rebuild on the next refreshScene.
    escalateSceneDirty(SceneDirty::Structural);
}

void SWMMResultsLayer::populateScene(QGraphicsScene *scene, const MapExtent &canvasExtent,
                                     const SpatialReferenceSystem *canvasSRS)
{
    // Y2a — resolved once per call: species attributes ("qual:<name>")
    // map to POLLUT_BASE + index against THIS run's species list.
    const QStringList species = speciesNames();
    Q_UNUSED(canvasExtent)
    Q_UNUSED(canvasSRS)

    if (!isVisible() || !m_modelLayer || opacity() <= 0.0)
        return;

    for (auto *sub : sublayers())
        if (auto *trace = dynamic_cast<openswmmvis::trace::TraceSublayer *>(sub)) {
            trace->layer()->setLayerZValue(resultSublayerZ(this, trace));
            trace->layer()->populateScene(scene, canvasExtent, canvasSRS);
        }
    if (!m_handle || m_totalSteps <= 0)
        return;

    // Slice §Y.2 — entering a structural rebuild: invalidate every cached
    // item handle. Each paint helper resizes its slot to categoryCount and
    // overwrites entries as it adds items to the scene; rows that the
    // helper skips (NaN, missing geometry) stay null and restyleScene
    // will quietly skip them.
    for (int k = 0; k < SWMMModelLayer::NumCategories; ++k)
        m_itemByFeature[k].clear();

    // Tag value used by depopulateScene to identify this layer's items.
    const quintptr ownerTag = reinterpret_cast<quintptr>(this);

    double sublayerZ = layerZValue();
    auto tag = [ownerTag, &sublayerZ](QGraphicsItem *item) {
        item->setData(0, QVariant::fromValue<quintptr>(ownerTag));
        item->setZValue(sublayerZ);
    };

    // Slice U-0 — granular per-Category paint dispatch. The legacy
    // four-block paint (node markers / conduit overlay / arrows / subcatch
    // fill) is replaced by a single loop over m_featureSublayers[]. Each
    // sublayer carries its own archetype-appropriate style bag and the
    // dispatcher below picks paintPoint / paintLine / paintPolygon based
    // on the sublayer's archetype. Per-feature override colors from
    // m_kindFeatureColors / m_kindUsesOverrides (Slice OUT.2) still win
    // over the ramp lookup so kind-level Categorized / Graduated renderers
    // continue to work.

    using OpenSWMM::Render::FeatureSublayer;
    using OpenSWMM::Render::PointFeatureSublayerStyle;
    using OpenSWMM::Render::LineFeatureSublayerStyle;
    using OpenSWMM::Render::PolygonFeatureSublayerStyle;

    // PF9: a line row's caps and custom pattern, as the 3D view draws them.
    auto makeCosmeticPen = [](const QColor &c, double widthPx, Qt::PenStyle dash,
                              const LineFeatureSublayerStyle &row) {
        QPen p(c);
        p.setCosmetic(true);
        p.setWidthF(widthPx);
        OpenSWMM::Render::applyLinkStroke(p, dash, row.capStyle(), row.customDash());
        return p;
    };

    auto makeShapePolygon = [](PointFeatureSublayerStyle::MarkerShape s, double rPx) -> QPolygonF {
        QPolygonF p;
        switch (s) {
        case PointFeatureSublayerStyle::Square:
            p << QPointF(-rPx, -rPx) << QPointF(rPx, -rPx) << QPointF(rPx, rPx)
              << QPointF(-rPx, rPx);
            break;
        case PointFeatureSublayerStyle::Triangle:
            p << QPointF(0.0, -rPx) << QPointF(rPx, rPx) << QPointF(-rPx, rPx);
            break;
        case PointFeatureSublayerStyle::Diamond:
            p << QPointF(0.0, -rPx) << QPointF(rPx, 0.0) << QPointF(0.0, rPx) << QPointF(-rPx, 0.0);
            break;
        case PointFeatureSublayerStyle::Star: {
            const double inner = rPx * 0.45;
            for (int k = 0; k < 10; ++k) {
                const double r = (k & 1) ? inner : rPx;
                const double a = -swmmunits::kPiExact / 2.0 + k * (swmmunits::kPiExact / 5.0);
                p << QPointF(r * std::cos(a), r * std::sin(a));
            }
            break;
        }
        case PointFeatureSublayerStyle::Circle:
        default:
            break;
        }
        return p;
    };

    // ── Point-archetype paint ───────────────────────────────────────────
    auto paintPoint = [&](FeatureSublayer *sub) {
        auto *st = sub->pointStyle();
        if (!st)
            return;

        const SWMMModelLayer::Category cat = sub->category();
        const int count = m_modelLayer->categoryCount(cat);
        if (count <= 0)
            return;

        const int catIdx = static_cast<int>(cat);
        // Slice §Y.2 — pre-size the cache slot to categoryCount; entries
        // start null and get overwritten as items are added.
        m_itemByFeature[catIdx].fill(nullptr, count);
        const bool useOverride =
            m_kindUsesOverrides[catIdx] && m_kindFeatureColors[catIdx].size() == count;

        const QString attr = st->attribute();
        const int outCode = nodeOutCodeForAttribute(attr, species);
        const QVector<float> results = (!attr.isEmpty() && outCode >= 0)
                                           ? m_nodeResultsByVar.value(outCode)
                                           : QVector<float>{};
        const bool haveResults = !results.isEmpty();

        RasterColorRamp ramp = m_colorRamp;
        if (haveResults) {
            const auto r = ensureNodeAttributeRange(outCode);
            ramp.minValue = r.first;
            ramp.maxValue = r.second;
        }

        const double diameterPxDefault = std::max(2.0, st->markerSizePx());
        const auto shapeDefault = st->shape();
        const qreal opMul = sub->opacity();
        const bool useRamp = st->useColorRamp();
        const QColor singleCol = st->color();

        for (int row = 0; row < count; ++row) {
            const QString name = m_modelLayer->objectNameAt(cat, row);

            QColor col = singleCol;
            if (useOverride) {
                col = m_kindFeatureColors[catIdx][row];
            } else if (useRamp && haveResults) {
                const int outIdx = nodeOutputIndex(name);
                if (outIdx < 0 || outIdx >= results.size())
                    continue;
                const float val = results[outIdx];
                if (!std::isfinite(val))
                    continue;
                col = ramp.colorForValue(static_cast<double>(val));
                if (col.alpha() == 0)
                    continue;
            }
            if (!col.isValid())
                continue;

            double mx = 0.0, my = 0.0;
            // Resolve geometry by category as well as name: rain gages
            // and catchments may share IDs, and gage indices are not nodes.
            const int soaIndex = m_modelLayer->soaIndexAt(cat, row);
            const bool positioned = cat == SWMMModelLayer::CatRainGages
                                        ? m_modelLayer->cachedGageCoord(soaIndex, &mx, &my)
                                        : m_modelLayer->cachedNodeCoord(soaIndex, &mx, &my);
            if (!positioned)
                continue;

            // Per-class override surfaces from the override cache (size /
            // shape come from extractStyleSize/Shape in
            // rebuildKindFeatureOverrides). Negative / -1 sentinels fall
            // back to the sublayer's archetype defaults.
            double diameterPx = diameterPxDefault;
            PointFeatureSublayerStyle::MarkerShape shape = shapeDefault;
            if (useOverride) {
                if (m_kindFeatureSizes[catIdx].value(row, -1.0) > 0.0)
                    diameterPx = std::max(2.0, m_kindFeatureSizes[catIdx][row]);
                if (m_kindFeatureShapes[catIdx].value(row, -1) >= 0)
                    shape = static_cast<PointFeatureSublayerStyle::MarkerShape>(
                        m_kindFeatureShapes[catIdx][row]);
            }
            const double rPx = diameterPx * 0.5;
            const QPolygonF poly = (shape == PointFeatureSublayerStyle::Circle)
                                       ? QPolygonF{}
                                       : makeShapePolygon(shape, rPx);

            QColor outline = col.darker(130);
            if (opMul < 1.0) {
                col.setAlphaF(std::clamp(col.alphaF() * opMul, 0.0, 1.0));
                outline.setAlphaF(std::clamp(outline.alphaF() * opMul, 0.0, 1.0));
            }

            const QPointF centre = toScene(mx, my);
            QGraphicsItem *item = nullptr;
            if (shape == PointFeatureSublayerStyle::Circle) {
                auto *e = new QGraphicsEllipseItem(-rPx, -rPx, 2.0 * rPx, 2.0 * rPx);
                e->setPen(QPen(outline, 0.5));
                e->setBrush(QBrush(col));
                item = e;
            } else {
                auto *p = new QGraphicsPolygonItem(poly);
                p->setPen(QPen(outline, 0.5));
                p->setBrush(QBrush(col));
                item = p;
            }
            item->setPos(centre);
            item->setFlag(QGraphicsItem::ItemIgnoresTransformations);
            scene->addItem(item);
            tag(item);
            // Slice §Y.2 — cache the per-row item handle so restyleScene
            // can recolor without destroying and recreating the scene.
            m_itemByFeature[catIdx][row] = item;
        }
    };

    // ── Line-archetype paint ────────────────────────────────────────────
    auto paintLine = [&](FeatureSublayer *sub) {
        auto *st = sub->lineStyle();
        if (!st)
            return;

        const SWMMModelLayer::Category cat = sub->category();
        const int count = m_modelLayer->categoryCount(cat);
        if (count <= 0)
            return;

        const int catIdx = static_cast<int>(cat);
        // Slice §Y.2 — pre-size the cache slot to categoryCount.
        m_itemByFeature[catIdx].fill(nullptr, count);
        const bool useOverride =
            m_kindUsesOverrides[catIdx] && m_kindFeatureColors[catIdx].size() == count;

        const QString attr = st->attribute();
        const int outCode = linkOutCodeForAttribute(attr, species);
        const QVector<float> results = (!attr.isEmpty() && outCode >= 0)
                                           ? m_linkResultsByVar.value(outCode)
                                           : QVector<float>{};
        const bool haveResults = !results.isEmpty();

        RasterColorRamp ramp = m_colorRamp;
        if (haveResults) {
            const auto r = ensureLinkAttributeRange(outCode);
            ramp.minValue = r.first;
            ramp.maxValue = r.second;
        }

        const bool showArrows = st->showFlowArrows();
        const QVector<float> flowResults =
            showArrows ? m_linkResultsByVar.value(SWMM_OUT_LINK_FLOW) : QVector<float>{};
        const auto flowRange = showArrows ? ensureLinkAttributeRange(SWMM_OUT_LINK_FLOW)
                                          : QPair<double, double>{0.0, 1.0};
        const double magDenom =
            std::max(1e-12, std::max(std::abs(flowRange.first), std::abs(flowRange.second)));

        const double lineWidthPxDefault = std::max(0.5, st->lineWidthPx());
        const Qt::PenStyle dashDefault = st->dashPattern();
        const bool renderAsLine = st->renderAsLine();
        const double dotRpx = std::max(2.0, lineWidthPxDefault * 2.0) * 0.5;
        const qreal opMul = sub->opacity();
        const bool useRamp = st->useColorRamp();
        const QColor singleCol = st->color();

        const double arrowLenPx = std::max(2.0, st->arrowLengthPx());
        // arrowWidthPx is the FULL base width, as it is on the model layer
        // (drawFlowArrow / appendFlowArrowColored both halve it). Consuming it
        // as a half-width here drew every results arrow twice as wide as the
        // same style draws on the map — a flat wedge rather than an arrowhead.
        const double arrowHalfWPx = std::max(1.0, st->arrowWidthPx()) * 0.5;
        const QColor arrowCol = st->arrowColor();

        for (int row = 0; row < count; ++row) {
            const QString name = m_modelLayer->objectNameAt(cat, row);
            const int linkIdx = m_modelLayer->linkIndex(name);
            if (linkIdx < 0)
                continue;

            QColor col = singleCol;
            if (useOverride) {
                col = m_kindFeatureColors[catIdx][row];
            } else if (useRamp && haveResults) {
                const int outIdx = linkOutputIndex(name);
                if (outIdx < 0 || outIdx >= results.size())
                    continue;
                const float val = results[outIdx];
                if (!std::isfinite(val))
                    continue;
                col = ramp.colorForValue(static_cast<double>(val));
                if (col.alpha() == 0)
                    continue;
            }
            if (!col.isValid())
                continue;
            if (opMul < 1.0)
                col.setAlphaF(std::clamp(col.alphaF() * opMul, 0.0, 1.0));

            double lineWidthPx = lineWidthPxDefault;
            Qt::PenStyle dash = dashDefault;
            if (useOverride) {
                if (m_kindFeatureWidths[catIdx].value(row, -1.0) > 0.0)
                    lineWidthPx = std::max(0.5, m_kindFeatureWidths[catIdx][row]);
                if (m_kindFeatureDashes[catIdx].value(row, -1) >= 0)
                    dash = static_cast<Qt::PenStyle>(m_kindFeatureDashes[catIdx][row]);
            }

            if (renderAsLine) {
                const QVector<QPointF> polyMap = m_modelLayer->cachedLinkPolyline(linkIdx);
                if (polyMap.size() < 2)
                    continue;
                QPainterPath path;
                path.moveTo(toScene(polyMap[0].x(), polyMap[0].y()));
                for (int p = 1; p < polyMap.size(); ++p)
                    path.lineTo(toScene(polyMap[p].x(), polyMap[p].y()));
                auto *item = new QGraphicsPathItem(path);
                item->setPen(makeCosmeticPen(col, lineWidthPx, dash, *st));
                item->setBrush(Qt::NoBrush);
                scene->addItem(item);
                tag(item);
                // Slice §Y.2 — cache the path so restyleScene can re-pen
                // it without rebuilding the QPainterPath.
                m_itemByFeature[catIdx][row] = item;
            } else {
                double mx = 0.0, my = 0.0;
                if (!m_modelLayer->elementPosition(name, &mx, &my))
                    continue;
                const QPointF mid = toScene(mx, my);
                auto *dot = new QGraphicsEllipseItem(-dotRpx, -dotRpx, 2.0 * dotRpx, 2.0 * dotRpx);
                dot->setPen(QPen(Qt::NoPen));
                dot->setBrush(QBrush(col));
                dot->setPos(mid);
                dot->setFlag(QGraphicsItem::ItemIgnoresTransformations);
                scene->addItem(dot);
                tag(dot);
                m_itemByFeature[catIdx][row] = dot;
            }

            if (showArrows && !flowResults.isEmpty()) {
                const int outIdx = linkOutputIndex(name);
                if (outIdx < 0 || outIdx >= flowResults.size())
                    continue;
                const float flow = flowResults[outIdx];
                if (!std::isfinite(flow) || std::abs(flow) < 1e-9f)
                    continue;

                const QVector<QPointF> polyMap = m_modelLayer->cachedLinkPolyline(linkIdx);
                if (polyMap.size() < 2)
                    continue;

                QVector<QPointF> polyScene;
                polyScene.reserve(polyMap.size());
                for (const QPointF &p : polyMap)
                    polyScene.append(toScene(p.x(), p.y()));

                double total = 0.0;
                std::vector<double> segLens;
                segLens.reserve(polyScene.size() - 1);
                for (int i = 1; i < polyScene.size(); ++i) {
                    const QPointF d = polyScene[i] - polyScene[i - 1];
                    segLens.push_back(std::hypot(d.x(), d.y()));
                    total += segLens.back();
                }
                if (total <= 0.0)
                    continue;
                const double target = total * 0.5;
                double acc = 0.0;
                int segIdx = 0;
                for (segIdx = 0; segIdx < int(segLens.size()) - 1; ++segIdx) {
                    if (acc + segLens[segIdx] >= target)
                        break;
                    acc += segLens[segIdx];
                }
                const double t = (segLens[segIdx] > 0.0) ? (target - acc) / segLens[segIdx] : 0.0;
                const QPointF a = polyScene[segIdx];
                const QPointF b = polyScene[segIdx + 1];
                const QPointF mid = a + (b - a) * t;

                QPointF dir = b - a;
                const double dlen = std::hypot(dir.x(), dir.y());
                if (dlen <= 0.0)
                    continue;
                dir /= dlen;
                double angleRad = std::atan2(dir.y(), dir.x());
                if (flow < 0.0f)
                    angleRad += swmmunits::kPiExact;
                const double angleDeg = angleRad * 180.0 / swmmunits::kPiExact;

                const double magNorm = std::min(1.0, std::abs(flow) / magDenom);
                const double arrLen = arrowLenPx * (0.25 + 0.75 * magNorm);

                QPolygonF head;
                head << QPointF(arrLen, 0.0) << QPointF(0.0, arrowHalfWPx)
                     << QPointF(0.0, -arrowHalfWPx);

                QColor fillColor = arrowCol;
                if (opMul < 1.0)
                    fillColor.setAlphaF(std::clamp(fillColor.alphaF() * opMul, 0.0, 1.0));

                auto *arrow = new QGraphicsPolygonItem(head);
                arrow->setPen(QPen(fillColor.darker(140), 0.5));
                arrow->setBrush(QBrush(fillColor));
                arrow->setPos(mid);
                arrow->setRotation(angleDeg);
                arrow->setFlag(QGraphicsItem::ItemIgnoresTransformations);
                scene->addItem(arrow);
                tag(arrow);
            }
        }
    };

    // ── Polygon-archetype paint ─────────────────────────────────────────
    auto paintPolygon = [&](FeatureSublayer *sub) {
        auto *st = sub->polygonStyle();
        if (!st)
            return;

        const SWMMModelLayer::Category cat = sub->category();
        const int count = m_modelLayer->categoryCount(cat);
        if (count <= 0)
            return;

        const int catIdx = static_cast<int>(cat);
        // Slice §Y.2 — pre-size the cache slot to categoryCount.
        m_itemByFeature[catIdx].fill(nullptr, count);
        const bool useOverride =
            m_kindUsesOverrides[catIdx] && m_kindFeatureColors[catIdx].size() == count;

        const QString attr = st->attribute();
        const int outCode = subcatchOutCodeForAttribute(attr, species);
        const QVector<float> results = (!attr.isEmpty() && outCode >= 0)
                                           ? m_subcatchResultsByVar.value(outCode)
                                           : QVector<float>{};
        const bool haveResults = !results.isEmpty();

        RasterColorRamp ramp = m_colorRamp;
        if (haveResults) {
            const auto r = ensureSubcatchAttributeRange(outCode);
            ramp.minValue = r.first;
            ramp.maxValue = r.second;
        }

        const QColor outlineCol = st->outlineColor();
        const double outlineWPxDefault = st->outlineWidthPx();
        const double fillAlphaMul = std::clamp(st->fillOpacity(), 0.0, 1.0);
        const qreal opMul = sub->opacity();
        const bool useRamp = st->useColorRamp();
        const QColor singleCol = st->color();

        auto buildOutlinePen = [&](double widthPx, Qt::PenStyle dash) -> QPen {
            QPen p(Qt::NoPen);
            if (widthPx > 0.0 && outlineCol.isValid() && outlineCol.alpha() > 0) {
                p = QPen(outlineCol);
                p.setCosmetic(true);
                p.setWidthF(widthPx);
                p.setJoinStyle(Qt::RoundJoin);
                if (dash >= 0)
                    p.setStyle(dash);
            }
            return p;
        };
        const QPen defaultOutlinePen = buildOutlinePen(outlineWPxDefault, Qt::SolidLine);

        for (int row = 0; row < count; ++row) {
            const QString name = m_modelLayer->objectNameAt(cat, row);

            QColor col = singleCol;
            if (useOverride) {
                col = m_kindFeatureColors[catIdx][row];
            } else if (useRamp && haveResults) {
                const int outIdx = subcatchOutputIndex(name);
                if (outIdx < 0 || outIdx >= results.size())
                    continue;
                const float val = results[outIdx];
                if (!std::isfinite(val))
                    continue;
                col = ramp.colorForValue(static_cast<double>(val));
                if (col.alpha() == 0)
                    continue;
            }
            if (!col.isValid())
                continue;

            const int alpha = std::clamp(int(255.0 * fillAlphaMul * opMul), 0, 255);
            const QColor fill(col.red(), col.green(), col.blue(), alpha);

            // Slice X.20 — per-category outline width/dash overrides
            // surface from the override caches (X.15 widths/dashes
            // populated by rebuildKindFeatureOverrides).  Negative
            // sentinels fall back to the sublayer default.
            QPen outlinePen = defaultOutlinePen;
            if (useOverride) {
                const double w = m_kindFeatureWidths[catIdx].value(row, -1.0);
                const int ds = m_kindFeatureDashes[catIdx].value(row, -1);
                if (w > 0.0 || ds >= 0)
                    outlinePen =
                        buildOutlinePen(w > 0.0 ? w : outlineWPxDefault,
                                        ds >= 0 ? static_cast<Qt::PenStyle>(ds) : Qt::SolidLine);
            }

            const QVector<QPointF> verts =
                m_modelLayer->cachedSubcatchVertices(m_modelLayer->soaIndexAt(cat, row));
            if (verts.size() >= 3) {
                QPolygonF poly;
                poly.reserve(verts.size());
                for (const QPointF &p : verts)
                    poly << toScene(p.x(), p.y());
                auto *item = new QGraphicsPolygonItem(poly);
                item->setPen(outlinePen);
                // VS.2b — compose the fill brush through the FillSymbolLayerSpec
                // primitive so the polygon honors the style's fill pattern
                // (solid / hatch / cross-hatch) rather than always solid.
                OpenSWMM::Render::FillSymbolLayerSpec fillSpec;
                fillSpec.fillColor = fill;
                fillSpec.fillStyle = static_cast<Qt::BrushStyle>(st->fillStyle());
                item->setBrush(fillSpec.toQBrush());
                scene->addItem(item);
                tag(item);
                // Slice §Y.2 — cache for restyle.
                m_itemByFeature[catIdx][row] = item;
            } else {
                const MapExtent ext = m_modelLayer->objectExtent(name);
                if (!std::isfinite(ext.xMin()))
                    continue;
                const double x1 = ext.xMin(), y1 = ext.yMin();
                Q_UNUSED(y1);
                const double x2 = ext.xMax(), y2 = ext.yMax();
                auto *rect = scene->addRect(x1, -y2, x2 - x1, y2 - y1, outlinePen, QBrush(fill));
                tag(rect);
                m_itemByFeature[catIdx][row] = rect;
            }
        }
    };

    // Dispatch — iterate sublayers in paint order from sublayers() and
    // route each through the matching archetype paint helper.
    for (auto *base : sublayers()) {
        auto *sub = qobject_cast<FeatureSublayer *>(base);
        if (!sub)
            continue;
        if (!sub->isVisible() || sub->opacity() <= 0.0)
            continue;
        sublayerZ = resultSublayerZ(this, sub);
        switch (sub->archetype()) {
        case FeatureSublayer::Archetype::Point:
            paintPoint(sub);
            break;
        case FeatureSublayer::Archetype::Line:
            paintLine(sub);
            break;
        case FeatureSublayer::Archetype::Polygon:
            paintPolygon(sub);
            break;
        }
    }

    applySelectionStyles();

    // L-1 — build labels after the feature items exist (positions anchor off
    // m_itemByFeature). No-op when labelConfig().enabled is false.
    refreshLabels(scene);
}

void SWMMResultsLayer::depopulateScene(QGraphicsScene *scene)
{
    for (auto *sub : sublayers())
        if (auto *trace = dynamic_cast<openswmmvis::trace::TraceSublayer *>(sub))
            trace->layer()->depopulateScene(scene);
    OpenSWMMVisLayer::depopulateScene(scene);
    // Slice §Y.2 — base class destroyed every item we cached, so the
    // pointers are now dangling. Drop them; the next populateScene
    // refills the slots. L-1 — label items are tagged with the same owner
    // tag, so the base destroyed them too; drop the dangling handles.
    for (int k = 0; k < SWMMModelLayer::NumCategories; ++k) {
        m_itemByFeature[k].clear();
        m_labelByFeature[k].clear();
    }
}

// ---------------------------------------------------------------------------
// Slice §Y.2 — incremental refresh path
//
// refreshScene branches on m_sceneDirty:
//   • Clean      → no work.
//   • Values     → walk m_itemByFeature and apply setBrush / setPen in place
//                  (no QGraphicsItem allocation, no scene mutation).
//                  Falls back to Structural when any visible line sublayer
//                  has flow arrows on — arrow geometry depends on the live
//                  flow value, which restyle can't update without rebuilding.
//   • Structural → fall through to base class depopulate + populate.
//
// Restyle must stay in lockstep with populateScene's per-archetype color
// logic.  The lookup sequence (override → ramp → singleColor, with NaN /
// invalid skips) is duplicated here intentionally; factoring it out would
// touch the populate helpers heavily and isn't worth the churn for v1.
// ---------------------------------------------------------------------------

bool SWMMResultsLayer::requiresStructuralRebuildForRestyle() const
{
    using OpenSWMM::Render::FeatureSublayer;
    for (auto *base : sublayers()) {
        auto *sub = qobject_cast<FeatureSublayer *>(base);
        if (!sub || !sub->isVisible() || sub->opacity() <= 0.0)
            continue;
        if (sub->archetype() != FeatureSublayer::Archetype::Line)
            continue;
        auto *st = sub->lineStyle();
        if (st && st->showFlowArrows())
            return true;
    }
    return false;
}

void SWMMResultsLayer::refreshScene(QGraphicsScene *scene, const MapExtent &canvasExtent,
                                    const SpatialReferenceSystem *canvasSRS)
{
    if (m_sceneDirty == SceneDirty::Clean)
        return;

    if (m_sceneDirty == SceneDirty::Values && !requiresStructuralRebuildForRestyle()) {
        restyleScene(scene);
        m_sceneDirty = SceneDirty::Clean;
        return;
    }

    // Structural — or values dirty plus arrows present.
    OpenSWMMVisLayer::refreshScene(scene, canvasExtent, canvasSRS);
    m_sceneDirty = SceneDirty::Clean;
}

QVector<QColor> SWMMResultsLayer::displayedColors(SWMMModelLayer::Category c)
{
    // restyleScene()'s resolution, for one kind and without its items.
    using OpenSWMM::Render::FeatureSublayer;
    const QStringList species = speciesNames();
    if (!isVisible() || !m_modelLayer || opacity() <= 0.0 || !m_handle || m_totalSteps <= 0)
        return {};
    FeatureSublayer *sub = featureSublayer(c);
    if (!sub || !sub->isVisible() || sub->opacity() <= 0.0)
        return {};
    const int catIdx = static_cast<int>(c);
    const int count = m_modelLayer->categoryCount(c);
    if (count <= 0)
        return {};

    QColor singleCol;
    bool useRamp = false;
    double fillAlphaMul = -1.0; // Polygons: the fill's opacity; others keep the color's alpha.
    QVector<float> results;
    RasterColorRamp ramp = m_colorRamp;
    int (SWMMResultsLayer::*outputIndex)(const QString &) const = nullptr;
    switch (sub->archetype()) {
    case FeatureSublayer::Archetype::Point: {
        const auto *st = sub->pointStyle();
        if (!st)
            return {};
        singleCol = st->color();
        useRamp = st->useColorRamp();
        const int outCode = nodeOutCodeForAttribute(st->attribute(), species);
        if (!st->attribute().isEmpty() && outCode >= 0)
            results = m_nodeResultsByVar.value(outCode);
        if (!results.isEmpty()) {
            const auto r = ensureNodeAttributeRange(outCode);
            ramp.minValue = r.first;
            ramp.maxValue = r.second;
        }
        outputIndex = &SWMMResultsLayer::nodeOutputIndex;
        break;
    }
    case FeatureSublayer::Archetype::Line: {
        const auto *st = sub->lineStyle();
        if (!st)
            return {};
        singleCol = st->color();
        useRamp = st->useColorRamp();
        const int outCode = linkOutCodeForAttribute(st->attribute(), species);
        if (!st->attribute().isEmpty() && outCode >= 0)
            results = m_linkResultsByVar.value(outCode);
        if (!results.isEmpty()) {
            const auto r = ensureLinkAttributeRange(outCode);
            ramp.minValue = r.first;
            ramp.maxValue = r.second;
        }
        outputIndex = &SWMMResultsLayer::linkOutputIndex;
        break;
    }
    case FeatureSublayer::Archetype::Polygon: {
        const auto *st = sub->polygonStyle();
        if (!st)
            return {};
        singleCol = st->color();
        useRamp = st->useColorRamp();
        fillAlphaMul = std::clamp(st->fillOpacity(), 0.0, 1.0);
        const int outCode = subcatchOutCodeForAttribute(st->attribute(), species);
        if (!st->attribute().isEmpty() && outCode >= 0)
            results = m_subcatchResultsByVar.value(outCode);
        if (!results.isEmpty()) {
            const auto r = ensureSubcatchAttributeRange(outCode);
            ramp.minValue = r.first;
            ramp.maxValue = r.second;
        }
        outputIndex = &SWMMResultsLayer::subcatchOutputIndex;
        break;
    }
    }

    const bool useOverride =
        m_kindUsesOverrides[catIdx] && m_kindFeatureColors[catIdx].size() == count;
    const qreal opMul = sub->opacity();
    QVector<QColor> colors(count);
    for (int row = 0; row < count; ++row) {
        QColor col = singleCol;
        if (useOverride) {
            col = m_kindFeatureColors[catIdx][row];
        } else if (useRamp && !results.isEmpty()) {
            const int outIdx = (this->*outputIndex)(m_modelLayer->objectNameAt(c, row));
            if (outIdx < 0 || outIdx >= results.size() || !std::isfinite(results[outIdx]))
                continue;
            col = ramp.colorForValue(static_cast<double>(results[outIdx]));
            if (col.alpha() == 0)
                continue;
        }
        if (!col.isValid())
            continue;
        if (fillAlphaMul >= 0.0)
            col.setAlpha(std::clamp(int(255.0 * fillAlphaMul * opMul), 0, 255));
        else if (opMul < 1.0)
            col.setAlphaF(std::clamp(col.alphaF() * opMul, 0.0, 1.0));
        colors[row] = col;
    }
    return colors;
}

void SWMMResultsLayer::restyleScene(QGraphicsScene *scene)
{
    // Y2a — resolved once per call: species attributes ("qual:<name>")
    // map to POLLUT_BASE + index against THIS run's species list.
    const QStringList species = speciesNames();
    if (!isVisible() || !m_modelLayer || opacity() <= 0.0)
        return;
    if (!m_handle || m_totalSteps <= 0)
        return;

    using OpenSWMM::Render::FeatureSublayer;
    using OpenSWMM::Render::PointFeatureSublayerStyle;

    for (auto *base : sublayers()) {
        auto *sub = qobject_cast<FeatureSublayer *>(base);
        if (!sub)
            continue;
        if (!sub->isVisible() || sub->opacity() <= 0.0)
            continue;

        const SWMMModelLayer::Category cat = sub->category();
        const int catIdx = static_cast<int>(cat);
        const int count = m_modelLayer->categoryCount(cat);
        if (count <= 0)
            continue;
        // Defensive: a mid-session topology edit could have grown the
        // category since the last populateScene. Bail out — the next
        // structural refresh will rebuild correctly.
        if (m_itemByFeature[catIdx].size() != count)
            continue;

        switch (sub->archetype()) {
        case FeatureSublayer::Archetype::Point: {
            auto *st = sub->pointStyle();
            if (!st)
                break;

            const bool useOverride =
                m_kindUsesOverrides[catIdx] && m_kindFeatureColors[catIdx].size() == count;
            const QString attr = st->attribute();
            const int outCode = nodeOutCodeForAttribute(attr, species);
            const QVector<float> results = (!attr.isEmpty() && outCode >= 0)
                                               ? m_nodeResultsByVar.value(outCode)
                                               : QVector<float>{};
            const bool haveResults = !results.isEmpty();

            RasterColorRamp ramp = m_colorRamp;
            if (haveResults) {
                const auto r = ensureNodeAttributeRange(outCode);
                ramp.minValue = r.first;
                ramp.maxValue = r.second;
            }

            const qreal opMul = sub->opacity();
            const bool useRamp = st->useColorRamp();
            const QColor singleCol = st->color();

            for (int row = 0; row < count; ++row) {
                QGraphicsItem *item = m_itemByFeature[catIdx][row];
                if (!item)
                    continue;

                QColor col = singleCol;
                bool drop = false;
                if (useOverride) {
                    col = m_kindFeatureColors[catIdx][row];
                } else if (useRamp && haveResults) {
                    const QString name = m_modelLayer->objectNameAt(cat, row);
                    const int outIdx = nodeOutputIndex(name);
                    if (outIdx < 0 || outIdx >= results.size()) {
                        drop = true;
                    } else {
                        const float val = results[outIdx];
                        if (!std::isfinite(val))
                            drop = true;
                        else {
                            col = ramp.colorForValue(static_cast<double>(val));
                            drop = col.alpha() == 0;
                        }
                    }
                }
                if (drop || !col.isValid()) {
                    item->setVisible(false);
                    continue;
                }
                QColor outline = col.darker(130);
                if (opMul < 1.0) {
                    col.setAlphaF(std::clamp(col.alphaF() * opMul, 0.0, 1.0));
                    outline.setAlphaF(std::clamp(outline.alphaF() * opMul, 0.0, 1.0));
                }
                item->setVisible(true);
                if (auto *e = qgraphicsitem_cast<QGraphicsEllipseItem *>(item)) {
                    e->setPen(QPen(outline, 0.5));
                    e->setBrush(QBrush(col));
                } else if (auto *p = qgraphicsitem_cast<QGraphicsPolygonItem *>(item)) {
                    p->setPen(QPen(outline, 0.5));
                    p->setBrush(QBrush(col));
                }
            }
            break;
        }

        case FeatureSublayer::Archetype::Line: {
            auto *st = sub->lineStyle();
            if (!st)
                break;
            // requiresStructuralRebuildForRestyle() guarantees no arrows.

            const bool useOverride =
                m_kindUsesOverrides[catIdx] && m_kindFeatureColors[catIdx].size() == count;
            const QString attr = st->attribute();
            const int outCode = linkOutCodeForAttribute(attr, species);
            const QVector<float> results = (!attr.isEmpty() && outCode >= 0)
                                               ? m_linkResultsByVar.value(outCode)
                                               : QVector<float>{};
            const bool haveResults = !results.isEmpty();

            RasterColorRamp ramp = m_colorRamp;
            if (haveResults) {
                const auto r = ensureLinkAttributeRange(outCode);
                ramp.minValue = r.first;
                ramp.maxValue = r.second;
            }

            const double lineWidthPxDefault = std::max(0.5, st->lineWidthPx());
            const Qt::PenStyle dashDefault = st->dashPattern();
            const bool renderAsLine = st->renderAsLine();
            const qreal opMul = sub->opacity();
            const bool useRamp = st->useColorRamp();
            const QColor singleCol = st->color();

            for (int row = 0; row < count; ++row) {
                QGraphicsItem *item = m_itemByFeature[catIdx][row];
                if (!item)
                    continue;

                QColor col = singleCol;
                bool drop = false;
                if (useOverride) {
                    col = m_kindFeatureColors[catIdx][row];
                } else if (useRamp && haveResults) {
                    const QString name = m_modelLayer->objectNameAt(cat, row);
                    const int outIdx = linkOutputIndex(name);
                    if (outIdx < 0 || outIdx >= results.size()) {
                        drop = true;
                    } else {
                        const float val = results[outIdx];
                        if (!std::isfinite(val))
                            drop = true;
                        else {
                            col = ramp.colorForValue(static_cast<double>(val));
                            drop = col.alpha() == 0;
                        }
                    }
                }
                if (drop || !col.isValid()) {
                    item->setVisible(false);
                    continue;
                }
                if (opMul < 1.0)
                    col.setAlphaF(std::clamp(col.alphaF() * opMul, 0.0, 1.0));
                item->setVisible(true);

                double lineWidthPx = lineWidthPxDefault;
                Qt::PenStyle dash = dashDefault;
                if (useOverride) {
                    if (m_kindFeatureWidths[catIdx].value(row, -1.0) > 0.0)
                        lineWidthPx = std::max(0.5, m_kindFeatureWidths[catIdx][row]);
                    if (m_kindFeatureDashes[catIdx].value(row, -1) >= 0)
                        dash = static_cast<Qt::PenStyle>(m_kindFeatureDashes[catIdx][row]);
                }

                if (renderAsLine) {
                    if (auto *p = qgraphicsitem_cast<QGraphicsPathItem *>(item)) {
                        QPen pen(col);
                        pen.setCosmetic(true);
                        pen.setWidthF(lineWidthPx);
                        // PF9: the row's caps and custom pattern, as the build path pens it.
                        OpenSWMM::Render::applyLinkStroke(pen, dash, st->capStyle(),
                                                          st->customDash());
                        p->setPen(pen);
                    }
                } else {
                    if (auto *e = qgraphicsitem_cast<QGraphicsEllipseItem *>(item)) {
                        e->setPen(QPen(Qt::NoPen));
                        e->setBrush(QBrush(col));
                    }
                }
            }
            break;
        }

        case FeatureSublayer::Archetype::Polygon: {
            auto *st = sub->polygonStyle();
            if (!st)
                break;

            const bool useOverride =
                m_kindUsesOverrides[catIdx] && m_kindFeatureColors[catIdx].size() == count;
            const QString attr = st->attribute();
            const int outCode = subcatchOutCodeForAttribute(attr, species);
            const QVector<float> results = (!attr.isEmpty() && outCode >= 0)
                                               ? m_subcatchResultsByVar.value(outCode)
                                               : QVector<float>{};
            const bool haveResults = !results.isEmpty();

            RasterColorRamp ramp = m_colorRamp;
            if (haveResults) {
                const auto r = ensureSubcatchAttributeRange(outCode);
                ramp.minValue = r.first;
                ramp.maxValue = r.second;
            }

            const QColor outlineCol = st->outlineColor();
            const double outlineWPxDefault = st->outlineWidthPx();
            const double fillAlphaMul = std::clamp(st->fillOpacity(), 0.0, 1.0);
            const qreal opMul = sub->opacity();
            const bool useRamp = st->useColorRamp();
            const QColor singleCol = st->color();

            auto buildOutlinePen = [&](double widthPx, Qt::PenStyle dash) -> QPen {
                QPen p(Qt::NoPen);
                if (widthPx > 0.0 && outlineCol.isValid() && outlineCol.alpha() > 0) {
                    p = QPen(outlineCol);
                    p.setCosmetic(true);
                    p.setWidthF(widthPx);
                    p.setJoinStyle(Qt::RoundJoin);
                    if (dash >= 0)
                        p.setStyle(dash);
                }
                return p;
            };
            const QPen defaultOutlinePen = buildOutlinePen(outlineWPxDefault, Qt::SolidLine);

            for (int row = 0; row < count; ++row) {
                QGraphicsItem *item = m_itemByFeature[catIdx][row];
                if (!item)
                    continue;

                QColor col = singleCol;
                bool drop = false;
                if (useOverride) {
                    col = m_kindFeatureColors[catIdx][row];
                } else if (useRamp && haveResults) {
                    const QString name = m_modelLayer->objectNameAt(cat, row);
                    const int outIdx = subcatchOutputIndex(name);
                    if (outIdx < 0 || outIdx >= results.size()) {
                        drop = true;
                    } else {
                        const float val = results[outIdx];
                        if (!std::isfinite(val))
                            drop = true;
                        else {
                            col = ramp.colorForValue(static_cast<double>(val));
                            drop = col.alpha() == 0;
                        }
                    }
                }
                if (drop || !col.isValid()) {
                    item->setVisible(false);
                    continue;
                }
                item->setVisible(true);

                const int alpha = std::clamp(int(255.0 * fillAlphaMul * opMul), 0, 255);
                const QColor fill(col.red(), col.green(), col.blue(), alpha);

                QPen outlinePen = defaultOutlinePen;
                if (useOverride) {
                    const double w = m_kindFeatureWidths[catIdx].value(row, -1.0);
                    const int ds = m_kindFeatureDashes[catIdx].value(row, -1);
                    if (w > 0.0 || ds >= 0)
                        outlinePen = buildOutlinePen(w > 0.0 ? w : outlineWPxDefault,
                                                     ds >= 0 ? static_cast<Qt::PenStyle>(ds)
                                                             : Qt::SolidLine);
                }

                if (auto *p = qgraphicsitem_cast<QGraphicsPolygonItem *>(item)) {
                    p->setPen(outlinePen);
                    p->setBrush(QBrush(fill));
                } else if (auto *r = qgraphicsitem_cast<QGraphicsRectItem *>(item)) {
                    r->setPen(outlinePen);
                    r->setBrush(QBrush(fill));
                }
            }
            break;
        }
        }
    }

    applySelectionStyles();

    // L-1 — refresh per-feature labels with the new frame's values.
    refreshLabels(scene);
}

void SWMMResultsLayer::applySelectionStyles()
{
    if (!m_modelLayer || m_modelLayer->selectedElements().isEmpty())
        return;

    QHash<QString, quint8> selected;
    for (const auto &entry : m_modelLayer->selectedElements())
        selected[entry.name] |= entry.kinds;

    auto *prefs = PreferencesManager::instance();
    using OpenSWMM::Render::FeatureSublayer;
    for (auto *base : sublayers()) {
        auto *sub = qobject_cast<FeatureSublayer *>(base);
        if (!sub || !sub->isVisible() || sub->opacity() <= 0.0)
            continue;
        const auto cat = sub->category();
        const auto kind = SWMMModelLayer::kindBitForCategory(cat);
        const QString key = catIsLinkScope(cat)                   ? QStringLiteral("link")
                            : catIsSubcatchScope(cat)             ? QStringLiteral("subcatchment")
                            : cat == SWMMModelLayer::CatRainGages ? QStringLiteral("gage")
                                                                  : QStringLiteral("node");
        QPen pen = prefs->selectionPen(key);
        pen.setCosmetic(true);
        QBrush brush = prefs->selectionBrush(key);
        auto fade = [sub](QColor color) {
            color.setAlphaF(std::clamp(color.alphaF() * sub->opacity(), 0.0, 1.0));
            return color;
        };
        pen.setColor(fade(pen.color()));
        brush.setColor(fade(brush.color()));
        const auto &items = m_itemByFeature[static_cast<int>(cat)];
        for (int row = 0; row < items.size(); ++row) {
            auto *item = dynamic_cast<QAbstractGraphicsShapeItem *>(items[row]);
            if (!item || !item->isVisible() ||
                !(selected.value(m_modelLayer->objectNameAt(cat, row)) & kind))
                continue;
            if (catIsLinkScope(cat)) {
                // Match model selection: the configured width adds a halo
                // to the output's own (possibly data-driven) stroke width.
                QPen halo = item->pen();
                halo.setColor(pen.color());
                halo.setWidthF(halo.widthF() + pen.widthF());
                if (pen.style() != Qt::SolidLine)
                    halo.setStyle(pen.style());
                halo.setCosmetic(true);
                item->setPen(halo);
                // Links may also be rendered as midpoint markers.
                if (sub->lineStyle() && !sub->lineStyle()->renderAsLine())
                    item->setBrush(QBrush(pen.color()));
            } else {
                item->setPen(pen);
                item->setBrush(brush);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// L-1 — per-feature "name: value" labels for animated results
// ---------------------------------------------------------------------------

void SWMMResultsLayer::clearLabels()
{
    // Called when labels are disabled (no depopulate has run, so the cached
    // pointers are still live). Proactively remove + delete so the disable
    // takes effect on the next paint.
    for (int k = 0; k < SWMMModelLayer::NumCategories; ++k) {
        for (QGraphicsSimpleTextItem *lbl : m_labelByFeature[k]) {
            if (!lbl)
                continue;
            if (QGraphicsScene *sc = lbl->scene())
                sc->removeItem(lbl);
            delete lbl;
        }
        m_labelByFeature[k].clear();
    }
}

void SWMMResultsLayer::setLabelConfig(const OpenSWMM::Render::LabelConfig &cfg)
{
    const auto previous = labelConfig();
    const bool needsFields =
        cfg.enabled && (!previous.enabled || previous.fieldName != cfg.fieldName ||
                        previous.expression != cfg.expression);
    OpenSWMMVisLayer::setLabelConfig(cfg); // store + emit labelConfigChanged/repaint
    if (m_handle && needsFields)
        fetchResultsForStep(m_currentStep);
    // A label-only change leaves the scene "Clean"; escalate so the next
    // refresh runs restyleScene → refreshLabels and the change is applied.
    escalateSceneDirty(SceneDirty::Values);
}

const QVector<float> *SWMMResultsLayer::frameValues(int scope, const QString &field,
                                                    const QStringList &species) const
{
    const int oc = scope == 0   ? nodeOutCodeForAttribute(field, species)
                   : scope == 1 ? linkOutCodeForAttribute(field, species)
                                : subcatchOutCodeForAttribute(field, species);
    if (oc < 0)
        return nullptr;
    const QHash<int, QVector<float>> &byVar = scope == 0   ? m_nodeResultsByVar
                                              : scope == 1 ? m_linkResultsByVar
                                                           : m_subcatchResultsByVar;
    const auto it = byVar.constFind(oc);
    return it != byVar.constEnd() ? &it.value() : nullptr;
}

QString SWMMResultsLayer::fieldValueString(int scope, const QString &field, const QString &name,
                                           int decimals, const QStringList &species) const
{
    const QVector<float> *vec = frameValues(scope, field, species);
    if (!vec)
        return QString();
    const int oi = (scope == 0)   ? nodeOutputIndex(name)
                   : (scope == 1) ? linkOutputIndex(name)
                                  : subcatchOutputIndex(name);
    if (oi < 0 || oi >= vec->size())
        return QString();
    return OpenSWMM::Render::LabelConfig::formatValue(double((*vec)[oi]), decimals);
}

QString SWMMResultsLayer::labelExpressionText(const QString &expr, int scope, const QString &name,
                                              int decimals, const QStringList &species) const
{
    QString out;
    int i = 0;
    while (i < expr.size()) {
        if (expr.at(i) == QLatin1Char('{')) {
            const int j = expr.indexOf(QLatin1Char('}'), i + 1);
            if (j < 0) {
                out += expr.mid(i);
                break;
            }
            const QString tok = expr.mid(i + 1, j - i - 1).trimmed();
            if (tok.compare(QLatin1String("name"), Qt::CaseInsensitive) == 0)
                out += name;
            else
                out += fieldValueString(scope, tok, name, decimals, species);
            i = j + 1;
        } else {
            out += expr.at(i);
            ++i;
        }
    }
    return out;
}

double SWMMResultsLayer::displayedValue(SWMMModelLayer::Category cat, const QString &name) const
{
    using OpenSWMM::Render::FeatureSublayer;
    const FeatureSublayer *sub = featureSublayer(cat);
    if (!sub || !sub->featureStyle())
        return qQNaN();
    const int scope = sub->archetype() == FeatureSublayer::Archetype::Point  ? 0
                      : sub->archetype() == FeatureSublayer::Archetype::Line ? 1
                                                                             : 2;
    const std::optional<double> v = stepValue(scope, sub->featureStyle()->attribute(), name);
    return v ? *v : qQNaN();
}

std::optional<double> SWMMResultsLayer::stepValue(int scope, const QString &field,
                                                  const QString &name) const
{
    const int oi = scope == 0   ? nodeOutputIndex(name)
                   : scope == 1 ? linkOutputIndex(name)
                                : subcatchOutputIndex(name);
    if (oi < 0)
        return std::nullopt;
    const QStringList species = speciesNames();
    if (const QVector<float> *vec = frameValues(scope, field, species))
        return oi < vec->size() ? std::optional<double>(double((*vec)[oi])) : std::nullopt;
    // Not fetched for this frame (fetchResultsForStep keeps the shown rows' attributes and the
    // labels' fields): the step's vector read from the file, as the fetch reads it.
    if (!m_handle || m_currentStep < 0 || m_currentStep >= m_totalSteps)
        return std::nullopt;
    const int oc = scope == 0   ? nodeOutCodeForAttribute(field, species)
                   : scope == 1 ? linkOutCodeForAttribute(field, species)
                                : subcatchOutCodeForAttribute(field, species);
    const int count = scope == 0   ? swmm_output_get_node_count(m_handle)
                      : scope == 1 ? swmm_output_get_link_count(m_handle)
                                   : swmm_output_get_subcatch_count(m_handle);
    if (oc < 0 || oi >= count)
        return std::nullopt;
    QVector<float> buf(count);
    if (scope == 0)
        swmm_output_get_node_result(m_handle, m_currentStep, oc, buf.data());
    else if (scope == 1)
        swmm_output_get_link_result(m_handle, m_currentStep, oc, buf.data());
    else
        swmm_output_get_subcatch_result(m_handle, m_currentStep, oc, buf.data());
    return double(buf[oi]);
}

QVariantMap SWMMResultsLayer::identifyByName(const QString &name, quint8 kindMask) const
{
    QVariantMap out;
    SWMMModelLayer::Category cat = SWMMModelLayer::NumCategories;
    int row = -1;
    if (!m_modelLayer || !m_modelLayer->findObjectLocation(name, &cat, &row) ||
        !(SWMMModelLayer::kindBitForCategory(cat) & kindMask))
        return out;
    // The categories' scopes, as the plot pick reads them (networkplotpick.h); a gage has none.
    const int scope = cat <= SWMMModelLayer::CatDividers        ? 0
                      : cat <= SWMMModelLayer::CatOutlets       ? 1
                      : cat == SWMMModelLayer::CatSubcatchments ? 2
                                                                : -1;
    if (scope < 0)
        return out;
    out.insert(QStringLiteral("Type"), scope == 0   ? QStringLiteral("Node result")
                                       : scope == 1 ? QStringLiteral("Link result")
                                                    : QStringLiteral("Subcatchment result"));
    out.insert(QStringLiteral("Name"), name);
    out.insert(QStringLiteral("Run"), this->name());
    out.insert(QStringLiteral("Time step"), currentTimeStep());
    out.insert(QStringLiteral("Time"),
               currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    for (const auto &field : availableAttributes(cat))
        if (const std::optional<double> v = stepValue(scope, field.name, name))
            out.insert(field.displayName, *v);
    return out;
}

std::optional<SWMMResultsLayer::RowLabels>
SWMMResultsLayer::rowLabels(SWMMModelLayer::Category cat) const
{
    using OpenSWMM::Render::FeatureSublayer;
    const FeatureSublayer *sub = featureSublayer(cat);
    if (!sub || !sub->isVisible() || sub->opacity() <= 0.0 || !sub->featureStyle())
        return std::nullopt;
    // The row's own config when it is on, else the layer's (refreshLabels' rule).
    const OpenSWMM::Render::LabelConfig &rowConfig = sub->featureStyle()->labelConfig();
    const OpenSWMM::Render::LabelConfig &config = rowConfig.enabled ? rowConfig : labelConfig();
    if (!config.enabled)
        return std::nullopt;
    RowLabels row;
    row.config = config;
    row.scope = 2;
    if (sub->archetype() == FeatureSublayer::Archetype::Point)
        row.scope = 0;
    else if (sub->archetype() == FeatureSublayer::Archetype::Line)
        row.scope = 1;
    row.attribute =
        config.fieldName.isEmpty() ? sub->featureStyle()->attribute() : config.fieldName;
    if (config.expression.isEmpty())
        for (const auto &field : availableAttributes(cat))
            if (field.name == row.attribute) {
                row.unit = field.unit;
                break;
            }
    row.species = speciesNames();
    return row;
}

QString SWMMResultsLayer::rowLabelText(const RowLabels &row, const QString &name) const
{
    const OpenSWMM::Render::LabelConfig &config = row.config;
    if (!config.expression.isEmpty())
        return labelExpressionText(config.expression, row.scope, name, config.decimals,
                                   row.species);
    const QString value =
        fieldValueString(row.scope, row.attribute, name, config.decimals, row.species);
    if (!config.fieldName.isEmpty())
        return config.fieldName == QLatin1String("name") ? name : value;
    QString text = name;
    if (!value.isEmpty()) {
        text += QStringLiteral(": ") + value;
        if (!row.unit.isEmpty())
            text += QChar(' ') + row.unit;
    }
    return text;
}

void SWMMResultsLayer::refreshLabels(QGraphicsScene *scene)
{
    // L-1 — per-sublayer labels. Each FeatureSublayer carries its own
    // LabelConfig (enable / expression / color / placement), so the user can
    // label, say, Junctions with "{name}: {depth} m" and Conduits with
    // "{flow} m³/s" independently. The label text is an expression template:
    // {name} → element name, {field} → that feature's current value for the
    // named result variable; literal text is kept verbatim.
    if (!scene || !m_modelLayer) {
        clearLabels();
        return;
    }

    using OpenSWMM::Render::FeatureSublayer;
    const quintptr ownerTag = reinterpret_cast<quintptr>(this);
    const qreal opMul = opacity();

    const QStringList species = speciesNames();
    // Resolve any result field's current value for one feature in a scope
    // (0=node, 1=link, 2=subcatch). Empty when no data / non-finite.
    // Feedback C4 — \p decimals is the effective LabelConfig's setting
    // (-1 = 6 significant digits).
    auto fieldValueStr = [&](int scope, const QString &field, const QString &name,
                             int decimals) -> QString {
        return fieldValueString(scope, field, name, decimals, species);
    };

    // Substitute {token} placeholders in an expression.
    auto evalExpr = [&](const QString &expr, int scope, const QString &name,
                        int decimals) -> QString {
        return labelExpressionText(expr, scope, name, decimals, species);
    };

    auto offsetFor = [](OpenSWMM::Render::LabelConfig::Placement pl, qreal w, qreal h) -> QPointF {
        using LC = OpenSWMM::Render::LabelConfig;
        switch (pl) {
        case LC::Above:
            return {-w * 0.5, -h - 2.0};
        case LC::Below:
            return {-w * 0.5, 4.0};
        case LC::Left:
            return {-w - 6.0, -h * 0.5};
        case LC::Right:
            return {6.0, -h * 0.5};
        case LC::Centre:
            return {-w * 0.5, -h * 0.5};
        case LC::AutoPlacement:
        default:
            return {6.0, -h - 2.0};
        }
    };

    bool labelled[SWMMModelLayer::NumCategories] = {false};

    // Scale-window gate — resolve the owning canvas' scale denominator via
    // the scene's views (labels re-evaluate on the next refresh after zoom).
    double scaleDen = 0.0;
    const auto sceneViews = scene->views();
    for (QGraphicsView *v : sceneViews) {
        for (QWidget *w = v; w; w = w->parentWidget()) {
            if (auto *canvas = qobject_cast<MapCanvas *>(w)) {
                scaleDen = canvas->scaleDenominator();
                break;
            }
        }
        if (scaleDen > 0.0)
            break;
    }

    for (auto *base : sublayers()) {
        auto *sub = qobject_cast<FeatureSublayer *>(base);
        if (!sub || !sub->isVisible() || sub->opacity() <= 0.0)
            continue;

        auto *stylePtr = sub->featureStyle();
        if (!stylePtr)
            continue;
        // Effective config — the sublayer's own when enabled, else the
        // layer-level Labels-tab config. (Previously the layer-level config
        // was never read here, which made the Labels tab a no-op for 1D
        // results layers.)
        const OpenSWMM::Render::LabelConfig &subLc = stylePtr->labelConfig();
        const OpenSWMM::Render::LabelConfig &lc = subLc.enabled ? subLc : labelConfig();
        if (!lc.enabled)
            continue; // neither sublayer nor layer labels on
        // Honor the config's min/max scale visibility window.
        if (!OpenSWMM::Render::LabelPainter::scaleVisible(lc, scaleDen))
            continue;

        const SWMMModelLayer::Category cat = sub->category();
        const int catIdx = static_cast<int>(cat);
        const int count = m_modelLayer->categoryCount(cat);
        if (count <= 0 || m_itemByFeature[catIdx].size() != count)
            continue;

        const int scope = (sub->archetype() == FeatureSublayer::Archetype::Point)  ? 0
                          : (sub->archetype() == FeatureSublayer::Archetype::Line) ? 1
                                                                                   : 2;
        const QString attr = lc.fieldName.isEmpty() ? stylePtr->attribute() : lc.fieldName;
        QString unit;
        if (lc.expression.isEmpty())
            for (const auto &f : availableAttributes(cat))
                if (f.name == attr) {
                    unit = f.unit;
                    break;
                }

        const QFont font = lc.effectiveFont();
        const QBrush textBrush(lc.color);

        if (m_labelByFeature[catIdx].size() != count) {
            for (QGraphicsSimpleTextItem *l : m_labelByFeature[catIdx]) {
                if (!l)
                    continue;
                if (QGraphicsScene *sc = l->scene())
                    sc->removeItem(l);
                delete l;
            }
            m_labelByFeature[catIdx] = QVector<QGraphicsSimpleTextItem *>(count, nullptr);
        }
        labelled[catIdx] = true;

        for (int row = 0; row < count; ++row) {
            QGraphicsItem *fi = m_itemByFeature[catIdx][row];
            QGraphicsSimpleTextItem *&lbl = m_labelByFeature[catIdx][row];
            if (!fi || !fi->isVisible()) {
                if (lbl)
                    lbl->setVisible(false);
                continue;
            }

            const QString name = m_modelLayer->objectNameAt(cat, row);
            QString text;
            if (!lc.expression.isEmpty()) {
                text = evalExpr(lc.expression, scope, name, lc.decimals);
            } else {
                // An explicit field displays its value. With no field,
                // retain the default "name: themed value unit" text.
                const QString v = fieldValueStr(scope, attr, name, lc.decimals);
                if (!lc.fieldName.isEmpty()) {
                    text = lc.fieldName == QLatin1String("name") ? name : v;
                } else {
                    text = name;
                    if (!v.isEmpty()) {
                        text += QStringLiteral(": ") + v;
                        if (!unit.isEmpty())
                            text += QChar(' ') + unit;
                    }
                }
            }
            if (text.isEmpty()) {
                if (lbl)
                    lbl->setVisible(false);
                continue;
            }

            if (!lbl) {
                lbl = new QGraphicsSimpleTextItem();
                lbl->setData(0, QVariant::fromValue<quintptr>(ownerTag));
                lbl->setFlag(QGraphicsItem::ItemIsSelectable, false);
                lbl->setAcceptedMouseButtons(Qt::NoButton);
                scene->addItem(lbl);
            }
            lbl->setZValue(resultSublayerZ(this, sub, true));
            lbl->setText(text);
            lbl->setFont(font);
            lbl->setBrush(textBrush);
            // Halo approximation — stroke the glyph outlines in the halo
            // color (QGraphicsSimpleTextItem has no true halo pass).
            // Cosmetic pen so the stroke width stays constant across zoom.
            if (lc.haloEnabled && lc.haloRadiusPx > 0.0) {
                QPen haloPen(lc.haloColor, lc.haloRadiusPx * 0.5);
                haloPen.setCosmetic(true);
                lbl->setPen(haloPen);
            } else {
                lbl->setPen(QPen(Qt::NoPen));
            }
            lbl->setOpacity(opMul);
            const QPointF anchor = fi->sceneBoundingRect().center();
            const QRectF br = lbl->boundingRect();
            lbl->setPos(anchor + offsetFor(lc.placement, br.width(), br.height()));
            lbl->setVisible(true);
        }
    }

    // Drop labels for categories not labeled this pass (sublayer disabled /
    // hidden / removed).
    for (int k = 0; k < SWMMModelLayer::NumCategories; ++k) {
        if (labelled[k])
            continue;
        for (QGraphicsSimpleTextItem *l : m_labelByFeature[k]) {
            if (!l)
                continue;
            if (QGraphicsScene *sc = l->scene())
                sc->removeItem(l);
            delete l;
        }
        m_labelByFeature[k].clear();
    }
}
