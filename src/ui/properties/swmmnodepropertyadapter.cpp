/**
 * @file      swmmnodepropertyadapter.cpp
 * @brief     Slice Z.5.3 / AG.3 — Property-tree adapter for SWMM nodes.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/properties/swmmnodepropertyadapter.h"

#include "core/unitsystem.h"
#include "layers/gwsourcesummary.h" // G5 — groundwaterSourcesRef()
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"    // Slice QA.2 — stats dispatch
#include "output/outputstatsregistry.h" // Slice QA.2

#include "ui/linkoffsetdisplay.h"         // writeNodeInvert (D4)
#include "ui/properties/xsectshapegeom.h" // kXsectStreetId (approachStreet)

#include <algorithm>
#include <cmath>

#include <openswmm/engine/openswmm_inflows.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_pollutants.h>
#include <openswmm/engine/openswmm_quality.h>
#include <openswmm/engine/openswmm_spatial.h>
#include <openswmm/engine/openswmm_tables.h>

SWMMNodePropertyAdapter::SWMMNodePropertyAdapter(SWMM_Engine engine, QString name, QObject *parent)
    : QObject(parent), m_engine(engine), m_name(std::move(name))
{
    // Forward UnitSystem switches so the Property Browser can repaint
    // length / area / rate suffixes ("(ft)" ↔ "(m)") in place.
    if (auto *u = UnitSystem::instance()) {
        connect(u, &UnitSystem::unitsChanged, this, [this] { emit displayLabelsChanged(); });
    }
}

void SWMMNodePropertyAdapter::setModelLayer(SWMMModelLayer *layer)
{
    disconnect(m_modelClose);
    disconnect(m_modelDestroyed);
    m_layer = layer;
    if (!layer)
        return;
    const auto closed = [this, layer] {
        if (m_layer == layer) {
            m_engine = nullptr;
            m_layer = nullptr;
        }
    };
    m_modelClose = connect(layer, SIGNAL(engineAboutToClose()), this, SLOT(onModelClosed()));
    m_modelDestroyed = connect(layer, &QObject::destroyed, this, closed);
}

void SWMMNodePropertyAdapter::onModelClosed()
{
    m_engine = nullptr;
    m_layer = nullptr;
}

QString SWMMNodePropertyAdapter::displayLabelFor(const QString &property) const
{
    auto *u = UnitSystem::instance();
    const QString L = u ? u->lengthLabel() : QStringLiteral("ft");
    const QString L2 = L + QStringLiteral("²"); // ft² / m²
    const QString R = (u && u->isSI()) ? QStringLiteral("mm/hr") : QStringLiteral("in/hr");

    if (property == QLatin1String("lidBottomConnection"))
        return tr("Bottom Connection");
    if (property == QLatin1String("lidBottomOwnership"))
        return tr("LID Bottom Ownership");
    if (property == QLatin1String("lidControl"))
        return tr("LID Control");
    if (property == QLatin1String("lidInitialSaturation"))
        return tr("LID Initial Saturation (%)");
    // Base — common to every node type.
    if (property == QLatin1String("name"))
        return tr("Name");
    if (property == QLatin1String("nodeKind"))
        return tr("Node Type");
    if (property == QLatin1String("invertElev"))
        return tr("Invert Elev. (%1)").arg(L);

    // Junction / Storage / Divider depth columns.
    if (property == QLatin1String("maxDepth"))
        return tr("Max Depth (%1)").arg(L);
    // Virtual junctions: the solver's max depth is the derived pipe crown, so
    // the editable depth here is the ground surface used for drawing only.
    // The property browser has no per-row tooltip, so the label says it.
    // …and on an inlet junction the same field is the street's flood
    // threshold (the optional [INLET_JUNCTIONS] MaxDepth), so it gets the
    // name a street-drainage modeler expects.
    if (property == QLatin1String("rimDepth"))
        return (nodeKind() == InletJunction) ? tr("Street Max Depth (%1)").arg(L)
                                             : tr("Max Depth, Display (%1)").arg(L);
    if (property == QLatin1String("initialDepth"))
        return tr("Initial Depth (%1)").arg(L);
    if (property == QLatin1String("surchargeDepth"))
        return tr("Surcharge Depth (%1)").arg(L);
    if (property == QLatin1String("storageArea"))
        return tr("Storage Area (%1)").arg(L2);
    if (property == QLatin1String("pondedArea"))
        return tr("Ponded Area (%1)").arg(L2);
    if (property == QLatin1String("seepRate"))
        return tr("Seepage Rate (%1)").arg(R);

    // Coordinates (Slice DB).
    if (property == QLatin1String("xCoord"))
        return tr("X Coordinate");
    if (property == QLatin1String("yCoord"))
        return tr("Y Coordinate");

    // [TAGS] free-form label.
    if (property == QLatin1String("tag"))
        return tr("Tag");

    // Read-only summary block (Slice DB).
    if (property == QLatin1String("crownElev"))
        return tr("Crown Elev. (%1)").arg(L);
    if (property == QLatin1String("fullVolume"))
        return tr("Full Volume (%1³)").arg(L);
    if (property == QLatin1String("degree"))
        return tr("Connected Links");
    if (property == QLatin1String("statMaxDepth"))
        return tr("Max Depth, Sim. (%1)").arg(L);
    if (property == QLatin1String("statMaxOverflow"))
        return tr("Max Overflow (%1)").arg(u ? u->flowUnitLabel() : QStringLiteral("CFS"));
    if (property == QLatin1String("statVolFlooded"))
        return tr("Vol. Flooded (%1³)").arg(L);
    if (property == QLatin1String("statTimeFlooded"))
        return tr("Time Flooded (hr)");

    // Outfall.
    if (property == QLatin1String("outfallType"))
        return tr("Outfall Type");
    if (property == QLatin1String("outfallFlapGate"))
        return tr("Flap Gate");
    // Slice DA.4.3 — outfall stage-data rows.
    if (property == QLatin1String("outfallStage"))
        return tr("Stage Elev. (%1)").arg(L);
    if (property == QLatin1String("outfallTidalCurve"))
        return tr("Tidal Curve");
    if (property == QLatin1String("outfallTimeseries"))
        return tr("Stage Time Series");

    // Slice AG.4 — storage geometry rows.
    if (property == QLatin1String("storageShape"))
        return tr("Storage Shape");
    if (property == QLatin1String("storageCurve"))
        return tr("Storage Curve");
    if (property == QLatin1String("storageCoeffA"))
        return tr("Functional Coeff. (A)");
    if (property == QLatin1String("storageExpB"))
        return tr("Functional Exponent (B)");
    if (property == QLatin1String("storageConstC"))
        return tr("Functional Constant (C) (%1)").arg(L2);
    // The three raw dimensions mean different things per shape ("Major Axis Length"
    // for a cone, "Base Length" for a pyramid, …), but these labels must stay STABLE:
    // PropertiesPanel::setRowEditable finds a row by matching this string against the
    // tree's DisplayRole, and the tree is only rebuilt on setData(). A label that
    // changed with the shape would leave the lookup unable to find its own row the
    // moment the user switched shapes. The shape-specific name is surfaced as the
    // tooltip instead (openswmmvis::storageGeomLabel) — same compromise the link
    // xsect rows make for geom1..geom4.
    if (property == QLatin1String("storageParam1"))
        return tr("Shape Param 1 (%1)").arg(L);
    if (property == QLatin1String("storageParam2"))
        return tr("Shape Param 2 (%1)").arg(L);
    if (property == QLatin1String("storageParam3"))
        return tr("Shape Param 3");

    // Divider.
    if (property == QLatin1String("dividerType"))
        return tr("Divider Type");

    // 1D↔2D coupling ([2D_NODE_COUPLING]); blank text rows = the default. The
    // parameter labels come from the table shared with the attribute table.
    if (property == QLatin1String("coupleable"))
        return tr("2D Coupleable");
    if (property == QLatin1String("couplingType"))
        return nodecoupling2d::typeColumnLabel();
    if (const QString key = couplingKeyFor(property); !key.isEmpty())
        return nodecoupling2d::keyLabel(key, L, L2);

    // Inlet junction (§3.4). Depression height/width are the LOCAL gutter
    // depression at this inlet, distinct from the street's own gutter.
    if (property == QLatin1String("inletAssignment"))
        return tr("Inlet Assignment");
    if (property == QLatin1String("inletDesign"))
        return tr("Inlet Design");
    if (property == QLatin1String("captureNode"))
        return tr("Capture Node");
    if (property == QLatin1String("numInlets"))
        return tr("Number of Inlets");
    if (property == QLatin1String("pctClogged"))
        return tr("% Clogged");
    if (property == QLatin1String("flowRestriction"))
        return tr("Flow Restriction (%1)").arg(u ? u->flowUnitLabel() : QStringLiteral("CFS"));
    if (property == QLatin1String("depressionHeight"))
        return tr("Local Depression Height (%1)").arg(L);
    if (property == QLatin1String("depressionWidth"))
        return tr("Local Depression Width (%1)").arg(L);
    if (property == QLatin1String("placement"))
        return tr("Placement");
    if (property == QLatin1String("approachStreet"))
        return tr("Approach Street");

    // Compound editors (Slice DB.2).
    if (property == QLatin1String("inflows"))
        return tr("External Inflows");
    if (property == QLatin1String("dwf"))
        return tr("Dry Weather Flow");
    if (property == QLatin1String("rdii"))
        return tr("RDII");
    if (property == QLatin1String("treatment"))
        return tr("Pollutant Treatment");
    if (property == QLatin1String("groundwaterSources"))
        return tr("Groundwater Sources");
    // USER_FLAGS Phase 4.
    if (property == QLatin1String("userFlags"))
        return tr("User Flags");
    // Initial-quality UI round.
    if (property == QLatin1String("initialQuality"))
        return tr("Initial Quality");

    return {};
}

bool SWMMNodePropertyAdapter::routeField(const char *fieldKey, const QVariant &value)
{
    if (!m_fieldWriter)
        return false;
    if (m_fieldWriter(m_name, QString::fromLatin1(fieldKey), value) ==
        openswmmvis::properties::FieldWrite::NotRouted)
        return false;
    emit changed(); // applied: show the stored value; refused: put the editor back
    return true;
}

int SWMMNodePropertyAdapter::nodeIdx() const
{
    if (!m_engine || m_name.isEmpty())
        return -1;
    return swmm_node_index(m_engine, m_name.toUtf8().constData());
}

SWMMNodePropertyAdapter::NodeKind SWMMNodePropertyAdapter::nodeKind() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return Junction;
    int t = 0;
    if (swmm_node_get_type(m_engine, idx, &t) != SWMM_OK)
        return Junction;
    if (t == 0) {
        // An inlet junction carries BOTH flags, so it is tested first.
        int isInlet = 0;
        if (swmm_node_is_inlet(m_engine, idx, &isInlet) == SWMM_OK && isInlet)
            return InletJunction;
        int isVirtual = 0;
        if (swmm_node_is_virtual(m_engine, idx, &isVirtual) == SWMM_OK && isVirtual)
            return VirtualJunction;
    }
    return static_cast<NodeKind>(t);
}

// ---------------------------------------------------------------------------
// Inlet junction — one SWMM_InletUsage row per node, read and written whole
// (INLET_EDITOR_AND_INLET_JUNCTION_GUI_PLAN_2026-09-05.md §3.4).
// ---------------------------------------------------------------------------

namespace
{
/*! Read the node's usage row. Returns false when the node has none — every
 *  getter below then reports the engine's own defaults so the rows are
 *  readable on a half-configured node instead of blank.
 * @param[in] engine Borrowed engine, possibly nullptr.
 * @param[in] nodeIdx Zero-based host node index.
 * @param[out] out Destination usage record, requiring non-null storage; missing/invalid inputs are rejected without a read.
 * @return True for a found, readable usage row; false when absent or an engine read fails.
 */
bool readNodeUsage(SWMM_Engine engine, int nodeIdx, SWMM_InletUsage *out)
{
    if (!engine || nodeIdx < 0 || !out)
        return false;
    const int row = swmm_inlet_usage_find_node(engine, nodeIdx);
    if (row < 0)
        return false;
    return swmm_inlet_usage_get(engine, row, out) == SWMM_OK;
}
} // namespace

// Read-modify-write of the node's row, pushed as ONE undoable command. The
// mutator receives the current row (or an engine-default one when the node
// has none yet) and returns false to cancel — which is how an unresolvable
// name pick (design / capture node) leaves the model untouched.
void SWMMNodePropertyAdapter::writeInletUsage(const std::function<bool(SWMM_InletUsage &)> &mutate)
{
    const int idx = nodeIdx();
    if (idx < 0 || !m_layer)
        return;

    SWMM_InletUsage u{};
    if (!readNodeUsage(m_engine, idx, &u)) {
        // Defaults match swmm_conduit_split_inlet's: one inlet, unclogged,
        // no flow limit, no local depression, AUTOMATIC placement.
        u.host_kind = SWMM_INLET_HOST_NODE;
        u.host_idx = idx;
        u.design_idx = -1;
        u.capture_node_idx = -1;
        u.num_inlets = 1;
        u.placement = SWMM_INLET_AUTOMATIC;
    }
    u.host_kind = SWMM_INLET_HOST_NODE;
    u.host_idx = idx;

    if (!mutate(u))
        return;
    // The engine rejects an incomplete row; hold the edit until both
    // identity fields are resolved (the setup dialog fills them at insert).
    if (u.design_idx < 0 || u.capture_node_idx < 0)
        return;

    if (m_layer->pushInletUsageEdit(u))
        emit changed();
}

UsageEditRef SWMMNodePropertyAdapter::inletUsageEditRef() const
{
    UsageEditRef ref;
    ref.family = UsageEditRef::Inlet;
    ref.layer = m_layer;
    ref.engine = m_engine;
    ref.targets = {{UsageTarget::Node, m_name}};
    ref.summary = tr("Edit inlet assignment");
    return ref;
}

DataObjectRef SWMMNodePropertyAdapter::inletDesignRef() const
{
    DataObjectRef r;
    r.engine = m_engine;
    r.layer = m_layer;
    r.kind = DataObjectRef::Inlet;
    // typeLock carries the host's cross-section shape so "…" can open the
    // Inlets editor filtered to compatible designs. An inlet junction sits
    // between two STREET conduits, so that is what it advertises.
    r.typeLock = openswmmvis::kXsectStreetId;
    SWMM_InletUsage u{};
    if (readNodeUsage(m_engine, nodeIdx(), &u))
        if (const char *id = swmm_inlet_id(m_engine, u.design_idx))
            r.currentName = QString::fromUtf8(id);
    return r;
}

void SWMMNodePropertyAdapter::setInletDesignRef(const DataObjectRef &r)
{
    const QByteArray id = r.currentName.toUtf8();
    const int design = r.currentName.isEmpty() ? -1 : swmm_inlet_index(m_engine, id.constData());
    if (design < 0)
        return; // unknown / cleared → no-op
    writeInletUsage([design](SWMM_InletUsage &u) {
        if (u.design_idx == design)
            return false;
        u.design_idx = design;
        return true;
    });
}

DataObjectRef SWMMNodePropertyAdapter::captureNodeRef() const
{
    DataObjectRef r;
    r.engine = m_engine;
    r.layer = m_layer;
    r.kind = DataObjectRef::CaptureNode;
    r.hostNodeIdx = nodeIdx();
    SWMM_InletUsage u{};
    if (readNodeUsage(m_engine, nodeIdx(), &u))
        if (const char *id = swmm_node_id(m_engine, u.capture_node_idx))
            r.currentName = QString::fromUtf8(id);
    return r;
}

void SWMMNodePropertyAdapter::setCaptureNodeRef(const DataObjectRef &r)
{
    const QByteArray id = r.currentName.toUtf8();
    const int capture = r.currentName.isEmpty() ? -1 : swmm_node_index(m_engine, id.constData());
    if (capture < 0)
        return; // unknown / cleared → no-op
    writeInletUsage([capture](SWMM_InletUsage &u) {
        if (u.capture_node_idx == capture)
            return false;
        u.capture_node_idx = capture;
        return true;
    });
}

int SWMMNodePropertyAdapter::numInlets() const
{
    SWMM_InletUsage u{};
    return readNodeUsage(m_engine, nodeIdx(), &u) ? u.num_inlets : 1;
}

void SWMMNodePropertyAdapter::setNumInlets(int v)
{
    if (v < 1)
        return;
    const int n = v;
    writeInletUsage([n](SWMM_InletUsage &u) {
        if (u.num_inlets == n)
            return false;
        u.num_inlets = n;
        return true;
    });
}

double SWMMNodePropertyAdapter::pctClogged() const
{
    SWMM_InletUsage u{};
    return readNodeUsage(m_engine, nodeIdx(), &u) ? u.pct_clogged : 0.0;
}

void SWMMNodePropertyAdapter::setPctClogged(double v)
{
    const double p = qBound(0.0, v, 99.0);
    writeInletUsage([p](SWMM_InletUsage &u) {
        if (qFuzzyCompare(u.pct_clogged + 1.0, p + 1.0))
            return false;
        u.pct_clogged = p;
        return true;
    });
}

double SWMMNodePropertyAdapter::flowRestriction() const
{
    SWMM_InletUsage u{};
    return readNodeUsage(m_engine, nodeIdx(), &u) ? u.flow_limit : 0.0;
}

void SWMMNodePropertyAdapter::setFlowRestriction(double v)
{
    const double f = qMax(0.0, v);
    writeInletUsage([f](SWMM_InletUsage &u) {
        if (qFuzzyCompare(u.flow_limit + 1.0, f + 1.0))
            return false;
        u.flow_limit = f;
        return true;
    });
}

double SWMMNodePropertyAdapter::depressionHeight() const
{
    SWMM_InletUsage u{};
    return readNodeUsage(m_engine, nodeIdx(), &u) ? u.local_depress : 0.0;
}

void SWMMNodePropertyAdapter::setDepressionHeight(double v)
{
    const double d = qMax(0.0, v);
    writeInletUsage([d](SWMM_InletUsage &u) {
        if (qFuzzyCompare(u.local_depress + 1.0, d + 1.0))
            return false;
        u.local_depress = d;
        return true;
    });
}

double SWMMNodePropertyAdapter::depressionWidth() const
{
    SWMM_InletUsage u{};
    return readNodeUsage(m_engine, nodeIdx(), &u) ? u.local_width : 0.0;
}

void SWMMNodePropertyAdapter::setDepressionWidth(double v)
{
    const double w = qMax(0.0, v);
    writeInletUsage([w](SWMM_InletUsage &u) {
        if (qFuzzyCompare(u.local_width + 1.0, w + 1.0))
            return false;
        u.local_width = w;
        return true;
    });
}

SWMMNodePropertyAdapter::InletPlacement SWMMNodePropertyAdapter::placement() const
{
    SWMM_InletUsage u{};
    if (!readNodeUsage(m_engine, nodeIdx(), &u))
        return AUTOMATIC;
    return static_cast<InletPlacement>(u.placement);
}

void SWMMNodePropertyAdapter::setPlacement(InletPlacement v)
{
    const int p = static_cast<int>(v);
    writeInletUsage([p](SWMM_InletUsage &u) {
        if (u.placement == p)
            return false;
        u.placement = p;
        return true;
    });
}

QString SWMMNodePropertyAdapter::approachStreet() const
{
    const int idx = nodeIdx();
    if (!m_engine || idx < 0)
        return {};
    // The upstream conduit of the pair — its STREET cross section names the
    // gutter the inlet drains. geom1 is the street INDEX for SWMM_XSECT_STREET.
    const int nLinks = swmm_link_count(m_engine);
    for (int i = 0; i < nLinks; ++i) {
        int to = -1;
        if (swmm_link_get_to_node(m_engine, i, &to) != SWMM_OK || to != idx)
            continue;
        int shape = 0;
        double g1 = 0, g2 = 0, g3 = 0, g4 = 0;
        if (swmm_link_get_xsect(m_engine, i, &shape, &g1, &g2, &g3, &g4) != SWMM_OK)
            continue;
        if (shape != openswmmvis::kXsectStreetId)
            continue;
        const int sIdx = static_cast<int>(std::lround(g1));
        if (sIdx < 0 || sIdx >= swmm_street_count(m_engine))
            continue;
        if (const char *id = swmm_street_id(m_engine, sIdx))
            return QString::fromUtf8(id);
    }
    return {};
}

SWMMNodePropertyAdapter::OutfallType SWMMNodePropertyAdapter::outfallType() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return FREE;
    int t = 0;
    if (swmm_node_get_outfall_type(m_engine, idx, &t) != SWMM_OK)
        return FREE;
    return static_cast<OutfallType>(t);
}

SWMMNodePropertyAdapter::FlapGate SWMMNodePropertyAdapter::outfallFlapGate() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return NO;
    int v = 0;
    if (swmm_node_get_outfall_flap_gate(m_engine, idx, &v) != SWMM_OK)
        return NO;
    return v ? YES : NO;
}

SWMMNodePropertyAdapter::DividerType SWMMNodePropertyAdapter::dividerType() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return CUTOFF;
    int t = 0;
    if (swmm_node_get_divider_type(m_engine, idx, &t) != SWMM_OK)
        return CUTOFF;
    return static_cast<DividerType>(t);
}

void SWMMNodePropertyAdapter::setName(const QString &newName)
{
    const QString trimmed = newName.trimmed();
    if (trimmed.isEmpty() || trimmed == m_name)
        return;
    // The attribute panel listens and calls SWMMModelLayer::applyRename() which
    // does the engine rename + cache rebuild. We emit the old name so the
    // panel can locate and update the adapter's m_name on success.
    emit renameRequested(m_name, trimmed);
}

QString SWMMNodePropertyAdapter::tag() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return {};
    char buf[256] = {0};
    if (swmm_node_get_tag(m_engine, idx, buf, sizeof(buf)) != SWMM_OK)
        return {};
    return QString::fromUtf8(buf);
}

void SWMMNodePropertyAdapter::setTag(const QString &t)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (routeField("Tag", t))
        return;
    const QByteArray bytes = t.toUtf8();
    if (swmm_node_set_tag(m_engine, idx, bytes.constData()) == SWMM_OK)
        emit changed();
}

// ---------------------------------------------------------------------------
// 1D↔2D coupling ([2D_NODE_COUPLING])
// ---------------------------------------------------------------------------

namespace
{
const QStringList kCrestTokens = {QString(), QStringLiteral("NODE_RIM"), QStringLiteral("MESH_BED"),
                                  QStringLiteral("MAX"), QStringLiteral("MIN")};
const QStringList kCoeffsTokens = {
    QString(), QStringLiteral("DEFAULT"), QStringLiteral("RUBINATO2017"),
    QStringLiteral("RUBINATO2017_LOWER"), QStringLiteral("RUBINATO2017_UPPER")};
const QStringList kLawTokens = {QString(), QStringLiteral("ORIFICE"),
                                QStringLiteral("WEIR_ORIFICE")};
} // namespace

namespace
{
// [2D_NODE_COUPLING] key -> Q_PROPERTY name, in paramKeys() order.
const QList<QPair<QString, QString>> kCouplingProperties = {
    {QStringLiteral("D"), QStringLiteral("couplingDiameter")},
    {QStringLiteral("PERIMETER"), QStringLiteral("couplingPerimeter")},
    {QStringLiteral("AREA"), QStringLiteral("couplingStructureArea")},
    {QStringLiteral("CHAMBER_AREA"), QStringLiteral("couplingChamberArea")},
    {QStringLiteral("LID_OPEN_FRACTION"), QStringLiteral("couplingLidOpenFraction")},
    {QStringLiteral("CREST"), QStringLiteral("couplingCrest")},
    {QStringLiteral("COEFFS"), QStringLiteral("couplingCoeffs")},
    {QStringLiteral("CW"), QStringLiteral("couplingCw")},
    {QStringLiteral("CSW"), QStringLiteral("couplingCsw")},
    {QStringLiteral("COI"), QStringLiteral("couplingCoi")},
    {QStringLiteral("COO"), QStringLiteral("couplingCoo")},
    {QStringLiteral("LAW"), QStringLiteral("couplingLaw")},
    {QStringLiteral("SPREAD"), QStringLiteral("couplingSpread")},
    {QStringLiteral("TAILWATER_RELAX"), QStringLiteral("couplingTailwaterRelax")},
    {QStringLiteral("H_EPS"), QStringLiteral("couplingHEps")},
    {QStringLiteral("BLOWOUT_DURATION"), QStringLiteral("couplingBlowoutDuration")}};
} // namespace

QString SWMMNodePropertyAdapter::couplingPropertyFor(const QString &key)
{
    for (const auto &pair : kCouplingProperties)
        if (pair.first == key)
            return pair.second;
    return {};
}

QString SWMMNodePropertyAdapter::couplingKeyFor(const QString &property)
{
    for (const auto &pair : kCouplingProperties)
        if (pair.second == property)
            return pair.first;
    return {};
}

QString SWMMNodePropertyAdapter::couplingParam(const QString &key) const
{
    nodecoupling2d::State s;
    return nodecoupling2d::read(m_engine, m_name, &s) ? s.params.value(key) : QString();
}

void SWMMNodePropertyAdapter::writeCoupling(const nodecoupling2d::State &s)
{
    nodecoupling2d::State now;
    if (nodecoupling2d::read(m_engine, m_name, &now) && now == s)
        return;
    if (m_layer) {
        m_layer->pushNodeCoupling2DEdits({s}, tr("Edit 2D Coupling"));
        emit structureRefreshRequested();
    } else if (nodecoupling2d::write(m_engine, s))
        emit changed();
}

void SWMMNodePropertyAdapter::setCouplingParam(const QString &key, const QString &token)
{
    nodecoupling2d::State s;
    if (!nodecoupling2d::read(m_engine, m_name, &s))
        return;
    const QString t = token.trimmed();
    if (t.isEmpty()) {
        if (!s.params.contains(key))
            return;
        s.params.remove(key);
    } else
        s.params.insert(key, t);
    s.authored = true; // a parameter authors the row at the current type
    writeCoupling(s);
}

SWMMNodePropertyAdapter::Coupling2DType SWMMNodePropertyAdapter::couplingType() const
{
    nodecoupling2d::State s;
    return nodecoupling2d::read(m_engine, m_name, &s) ? Coupling2DType(s.type) : NOT_COUPLEABLE;
}

SWMMNodePropertyAdapter::Coupling2DType SWMMNodePropertyAdapter::couplingTypeChoice() const
{
    nodecoupling2d::State state;
    return nodecoupling2d::read(m_engine, m_name, &state) && state.authored
               ? Coupling2DType(state.type)
               : USE_CLASS_DEFAULT;
}

bool SWMMNodePropertyAdapter::coupleable() const
{
    return couplingType() != NOT_COUPLEABLE;
}

void SWMMNodePropertyAdapter::setCouplingType(Coupling2DType v)
{
    nodecoupling2d::State s;
    if (!nodecoupling2d::read(m_engine, m_name, &s))
        return;
    if (v == USE_CLASS_DEFAULT) {
        s.authored = false;
        s.type = nodecoupling2d::defaultType(m_engine, m_name);
        s.params.clear();
        writeCoupling(s);
        return;
    }
    if (!nodecoupling2d::allowedTypes(m_engine, m_name).contains(int(v))) {
        if (m_layer)
            emit structureRefreshRequested();
        else
            emit changed();
        return;
    }
    if (s.authored && s.type == int(v))
        return;
    if (s.type != int(v))
        s.params.clear(); // parameters belong to a structure
    s.authored = true;
    s.type = int(v);
    writeCoupling(s);
}

void SWMMNodePropertyAdapter::setCoupleable(bool on)
{
    nodecoupling2d::State s;
    if (!nodecoupling2d::read(m_engine, m_name, &s) || on == (s.type != nodecoupling2d::None))
        return;
    const int def = nodecoupling2d::defaultType(m_engine, m_name);
    s.params.clear();
    if (!on) {
        s.authored = true;
        s.type = nodecoupling2d::None;
    } else if (def != nodecoupling2d::None) {
        s.authored = false;
        s.type = def;
    } else {
        s.authored = true;
        s.type = nodecoupling2d::Manhole;
    }
    writeCoupling(s);
}

SWMMNodePropertyAdapter::Coupling2DCrest SWMMNodePropertyAdapter::couplingCrest() const
{
    return Coupling2DCrest(
        std::max<qsizetype>(0, kCrestTokens.indexOf(couplingParam(QStringLiteral("CREST")))));
}
SWMMNodePropertyAdapter::Coupling2DCoeffs SWMMNodePropertyAdapter::couplingCoeffs() const
{
    return Coupling2DCoeffs(
        std::max<qsizetype>(0, kCoeffsTokens.indexOf(couplingParam(QStringLiteral("COEFFS")))));
}
SWMMNodePropertyAdapter::Coupling2DLaw SWMMNodePropertyAdapter::couplingLaw() const
{
    return Coupling2DLaw(
        std::max<qsizetype>(0, kLawTokens.indexOf(couplingParam(QStringLiteral("LAW")))));
}
void SWMMNodePropertyAdapter::setCouplingCrest(Coupling2DCrest v)
{
    setCouplingParam(QStringLiteral("CREST"), kCrestTokens.value(v));
}
void SWMMNodePropertyAdapter::setCouplingCoeffs(Coupling2DCoeffs v)
{
    setCouplingParam(QStringLiteral("COEFFS"), kCoeffsTokens.value(v));
}
void SWMMNodePropertyAdapter::setCouplingLaw(Coupling2DLaw v)
{
    setCouplingParam(QStringLiteral("LAW"), kLawTokens.value(v));
}

void SWMMNodePropertyAdapter::setOutfallType(OutfallType v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (routeField("Outfall type", static_cast<int>(v)))
        return;
    if (swmm_node_set_outfall_type(m_engine, idx, static_cast<int>(v)) == SWMM_OK)
        emit changed();
}

void SWMMNodePropertyAdapter::setOutfallFlapGate(FlapGate v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (routeField("Flap gate", static_cast<int>(v)))
        return;
    if (swmm_node_set_outfall_flap_gate(m_engine, idx, static_cast<int>(v)) == SWMM_OK)
        emit changed();
}

void SWMMNodePropertyAdapter::setDividerType(DividerType v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (routeField("Divider type", static_cast<int>(v)))
        return;
    if (swmm_node_set_divider_type(m_engine, idx, static_cast<int>(v)) == SWMM_OK)
        emit changed();
}

#define GETTER(method, engineGet)                                                                  \
    double SWMMNodePropertyAdapter::method() const                                                 \
    {                                                                                              \
        const int idx = nodeIdx();                                                                 \
        if (idx < 0)                                                                               \
            return 0.0;                                                                            \
        double v = 0.0;                                                                            \
        engineGet(m_engine, idx, &v);                                                              \
        return v;                                                                                  \
    }

GETTER(invertElev, swmm_node_get_invert_elev)
GETTER(maxDepth, swmm_node_get_max_depth)
GETTER(rimDepth, swmm_node_get_rim_depth)
GETTER(initialDepth, swmm_node_get_initial_depth)
GETTER(surchargeDepth, swmm_node_get_surcharge_depth)
GETTER(pondedArea, swmm_node_get_ponded_area)
GETTER(storageArea, swmm_node_get_storage_area)
GETTER(seepRate, swmm_node_get_storage_seep_rate)
GETTER(crownElev, swmm_node_get_crown_elev)
GETTER(fullVolume, swmm_node_get_full_volume)
// Slice QA.2 — stats getters now dispatch on m_statsSourceId.
//   - null UUID  → today's behavior: read from m_engine's ambient
//                   post-run stats via swmm_node_get_stat_*. Preserves
//                   the existing single-output workflow for users who
//                   haven't picked a source from the combo.
//   - non-null   → resolve the UUID to a SWMMResultsLayer via the
//                   registry; call layer->nodeStatMax*(name).
// Null-checks at every hop (registry, layer ptr post-QPointer) keep
// the getter exception-free even mid-teardown.
#define STAT_GETTER(METHOD, ENGINE_GET, LAYER_GET)                                                 \
    double SWMMNodePropertyAdapter::METHOD() const                                                 \
    {                                                                                              \
        if (m_statsSourceId.isNull() || !m_statsRegistry) {                                        \
            const int idx = nodeIdx();                                                             \
            if (idx < 0)                                                                           \
                return 0.0;                                                                        \
            double v = 0.0;                                                                        \
            ENGINE_GET(m_engine, idx, &v);                                                         \
            return v;                                                                              \
        }                                                                                          \
        const auto id = m_statsRegistry->identityFor(m_statsSourceId);                             \
        if (!id.layer)                                                                             \
            return 0.0; /* layer destroyed since combo set */                                      \
        return id.layer->LAYER_GET(m_name);                                                        \
    }

STAT_GETTER(statMaxDepth, swmm_node_get_stat_max_depth, nodeStatMaxDepth)
STAT_GETTER(statMaxOverflow, swmm_node_get_stat_max_overflow, nodeStatMaxOverflow)
STAT_GETTER(statVolFlooded, swmm_node_get_stat_vol_flooded, nodeStatVolFlooded)

// The engine accumulates flooded time in SECONDS (+= dt_routing) while the
// "(hr)" label and SWMMResultsLayer::nodeStatTimeFlooded are hours — convert
// on the engine path (same wrapper the Attribute Table uses).
/**
 * @brief Adapt ambient flooded-time seconds to the property's hour unit.
 * @param[in] e Borrowed engine.
 * @param[in] idx Zero-based node index.
 * @param[out] v Non-null destination, set to seconds/3600; initialized seconds make failures read as zero.
 * @return Original engine getter status.
 */
static int nodeTimeFloodedHoursGet(SWMM_Engine e, int idx, double *v)
{
    double seconds = 0.0;
    const int rc = swmm_node_get_stat_time_flooded(e, idx, &seconds);
    *v = seconds / 3600.0;
    return rc;
}
STAT_GETTER(statTimeFlooded, nodeTimeFloodedHoursGet, nodeStatTimeFlooded)

#undef STAT_GETTER

void SWMMNodePropertyAdapter::setStatsRegistry(openswmmvis::OutputStatsRegistry *registry)
{
    m_statsRegistry = registry;
    // No emit changed() — registry availability isn't a value change.
    // The panel re-invokes setStatsSource after wiring up so the value
    // refresh happens through the normal source-set path.
}

void SWMMNodePropertyAdapter::setStatsSource(const QUuid &id)
{
    if (m_statsSourceId == id)
        return;
    m_statsSourceId = id;
    // Re-prompt QPropertyModel to re-read every property so the four
    // stat rows refresh against the new source. Matches the refresh()
    // idiom existing setters use to push round-trip values back to
    // the browser.
    emit changed();
}

int SWMMNodePropertyAdapter::degree() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return 0;
    int v = 0;
    swmm_node_get_degree(m_engine, idx, &v);
    return v;
}

double SWMMNodePropertyAdapter::xCoord() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return 0.0;
    double x = 0.0, y = 0.0;
    swmm_spatial_get_node_coord(m_engine, idx, &x, &y);
    return x;
}

double SWMMNodePropertyAdapter::yCoord() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return 0.0;
    double x = 0.0, y = 0.0;
    swmm_spatial_get_node_coord(m_engine, idx, &x, &y);
    return y;
}

namespace
{
/** Direct invert write through the D4 writer (ELEVATION mode keeps link elevations). */
int nodeInvertSet(SWMM_Engine e, int idx, double v)
{
    return linkoffsetdisplay::writeNodeInvert(e, idx, v);
}
} // namespace

// fieldKey: the Attribute Table key the shared edit path writes (review C-01);
// nullptr where the table has no such field, which stays a direct write.
#define SETTER(method, fieldKey, engineSet)                                                        \
    void SWMMNodePropertyAdapter::method(double v)                                                 \
    {                                                                                              \
        const int idx = nodeIdx();                                                                 \
        if (idx < 0)                                                                               \
            return;                                                                                \
        if (const char *key = fieldKey; key && routeField(key, v))                                 \
            return;                                                                                \
        if (engineSet(m_engine, idx, v) == SWMM_OK)                                                \
            emit changed();                                                                        \
    }

SETTER(setInvertElev, "Invert elev", nodeInvertSet)
SETTER(setMaxDepth, "Max depth", swmm_node_set_max_depth)
SETTER(setRimDepth, nullptr, swmm_node_set_rim_depth) // no table field yet (plan Part A gap)
SETTER(setInitialDepth, "Init depth", swmm_node_set_initial_depth)
SETTER(setSurchargeDepth, "Surcharge depth", swmm_node_set_surcharge_depth)
SETTER(setPondedArea, "Ponded area", swmm_node_set_pond_area)
SETTER(setStorageArea, "Storage area", swmm_node_set_storage_area)
SETTER(setSeepRate, "Seep rate", swmm_node_set_storage_seep_rate)

void SWMMNodePropertyAdapter::setXCoord(double v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    double cx = 0.0, cy = 0.0;
    swmm_spatial_get_node_coord(m_engine, idx, &cx, &cy);
    if (v == cx)
        return;
    // Defer the write to PropertiesPanel → SWMMModelLayer::applyNodeMove so
    // the cached scene coords + attached-link bboxes refresh in lockstep
    // with the engine. A bare `swmm_spatial_set_node_coord` here would let
    // the canvas drift until the next full geometry rebuild.
    emit coordChangeRequested(v, cy);
}

void SWMMNodePropertyAdapter::setYCoord(double v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    double cx = 0.0, cy = 0.0;
    swmm_spatial_get_node_coord(m_engine, idx, &cx, &cy);
    if (v == cy)
        return;
    emit coordChangeRequested(cx, v);
}

// ---------------------------------------------------------------------------
// Slice DB.2 — compound-editor refs
// ---------------------------------------------------------------------------
//
// Each *Ref() returns the payload the custom `NodeCompoundEditButton`
// editor needs to (a) render its summary in the cell and (b) open the
// matching NodeCompoundEditDialog page when clicked.
//
// `summary` is computed live from engine counts (RDII gets a per-node
// filter via swmm_rdii_get iteration; Inflows + DWF only show the
// global total until `swmm_inflow_get` / `swmm_dwf_get` land via the
// AG.0 batch). Treatment has no engine API — summary stays static.

NodeCompoundEditRef SWMMNodePropertyAdapter::inflowsRef() const
{
    NodeCompoundEditRef r;
    r.engine = m_engine;
    r.nodeName = m_name;
    r.layer = m_layer;
    r.kind = NodeCompoundEditRef::Inflows;
    const int idx = nodeIdx();
    if (m_engine && idx >= 0) {
        const int total = swmm_ext_inflow_count(m_engine);
        int matched = 0;
        char consBuf[64], tsBuf[64], typeBuf[16], patBuf[64];
        for (int i = 0; i < total; ++i) {
            int ni = -1;
            double mf = 0.0, sf = 0.0, base = 0.0;
            if (swmm_ext_inflow_get(m_engine, i, &ni, consBuf, sizeof(consBuf), tsBuf,
                                    sizeof(tsBuf), typeBuf, sizeof(typeBuf), &mf, &sf, &base,
                                    patBuf, sizeof(patBuf)) != SWMM_OK)
                continue;
            if (ni == idx)
                ++matched;
        }
        r.summary = (matched > 0) ? tr("%1 entries").arg(matched) : tr("(none)");
    }
    return r;
}

NodeCompoundEditRef SWMMNodePropertyAdapter::dwfRef() const
{
    NodeCompoundEditRef r;
    r.engine = m_engine;
    r.nodeName = m_name;
    r.layer = m_layer;
    r.kind = NodeCompoundEditRef::Dwf;
    const int idx = nodeIdx();
    if (m_engine && idx >= 0) {
        const int total = swmm_dwf_count(m_engine);
        int matched = 0;
        char consBuf[64], p1Buf[64], p2Buf[64], p3Buf[64], p4Buf[64];
        for (int i = 0; i < total; ++i) {
            int ni = -1;
            double avg = 0.0;
            if (swmm_dwf_get(m_engine, i, &ni, consBuf, sizeof(consBuf), &avg, p1Buf, sizeof(p1Buf),
                             p2Buf, sizeof(p2Buf), p3Buf, sizeof(p3Buf), p4Buf,
                             sizeof(p4Buf)) != SWMM_OK)
                continue;
            if (ni == idx)
                ++matched;
        }
        r.summary = (matched > 0) ? tr("%1 entries").arg(matched) : tr("(none)");
    }
    return r;
}

NodeCompoundEditRef SWMMNodePropertyAdapter::rdiiRef() const
{
    NodeCompoundEditRef r;
    r.engine = m_engine;
    r.nodeName = m_name;
    r.layer = m_layer;
    r.kind = NodeCompoundEditRef::Rdii;
    const int idx = nodeIdx();
    if (m_engine && idx >= 0) {
        const int total = swmm_rdii_count(m_engine);
        int matched = 0;
        char uhBuf[128];
        for (int i = 0; i < total; ++i) {
            int ni = -1;
            double area = 0.0;
            if (swmm_rdii_get(m_engine, i, &ni, uhBuf, sizeof(uhBuf), &area) != SWMM_OK)
                continue;
            if (ni == idx)
                ++matched;
        }
        r.summary = (matched > 0) ? tr("%1 entries").arg(matched) : tr("(none)");
    }
    return r;
}

NodeCompoundEditRef SWMMNodePropertyAdapter::treatmentRef() const
{
    NodeCompoundEditRef r;
    r.engine = m_engine;
    r.nodeName = m_name;
    r.layer = m_layer;
    r.kind = NodeCompoundEditRef::Treatment;
    const int idx = nodeIdx();
    if (m_engine && idx >= 0) {
        // Count pollutants that have a non-empty treatment expression on
        // this node. `swmm_treatment_get` returns SWMM_OK with an empty
        // string when no expression is set (engine treats absence as
        // empty), so we filter on the buffer being non-empty rather than
        // on the return code.
        const int nPollut = swmm_pollutant_count(m_engine);
        int active = 0;
        char buf[256];
        for (int p = 0; p < nPollut; ++p) {
            buf[0] = '\0';
            if (swmm_treatment_get(m_engine, idx, p, buf, sizeof(buf)) != SWMM_OK)
                continue;
            if (buf[0] != '\0')
                ++active;
        }
        r.summary = (active > 0) ? tr("%1 / %2 pollutants").arg(active).arg(nPollut) : tr("(none)");
    }
    return r;
}

NodeCompoundEditRef SWMMNodePropertyAdapter::groundwaterSourcesRef() const
{
    NodeCompoundEditRef r;
    r.engine = m_engine;
    r.nodeName = m_name;
    r.layer = m_layer;
    r.kind = NodeCompoundEditRef::GroundwaterSources;
    const int idx = nodeIdx();
    if (m_engine && idx >= 0) {
        const QStringList subs =
            OpenSWMMVis::Groundwater::groundwaterSourceSubcatchments(m_engine, idx);
        r.summary =
            subs.isEmpty() ? tr("(none)") : tr("from %1").arg(subs.join(QStringLiteral(", ")));
    }
    return r;
}

UserFlagsEditRef SWMMNodePropertyAdapter::userFlagsRef() const
{
    UserFlagsEditRef r;
    r.layer = m_layer;
    r.engine = m_engine;
    r.objectType = QStringLiteral("NODE");
    r.objectName = m_name;
    r.model = m_layer ? m_layer->ensureUserFlagsModel() : nullptr;
    r.summary = userFlagsSummaryFor(r.model, r.objectType, r.objectName);
    return r;
}

InitialQualityEditRef SWMMNodePropertyAdapter::initialQualityRef() const
{
    InitialQualityEditRef r;
    r.layer = m_layer;
    r.engine = m_engine;
    r.isLink = 0;
    r.elementName = m_name;
    r.summary = initialQualitySummaryFor(m_engine, 0, m_name);
    return r;
}

// ---------------------------------------------------------------------------
// Slice DA.4.3 — outfall stage-data accessors
// ---------------------------------------------------------------------------
//
// The engine stores fixed-stage / tidal-curve-idx / timeseries-idx in a
// single union slot (outfall_param) keyed by the current outfall_type.
// Getters return 0 / empty when the live type doesn't match the property
// they belong to, so the picker / spinbox naturally shows "unassigned"
// for inapplicable rows. PropertiesPanel additionally grays those rows
// out via setRowEditable so the user sees they don't apply.

double SWMMNodePropertyAdapter::outfallStage() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return 0.0;
    if (outfallType() != FIXED)
        return 0.0;
    double v = 0.0;
    swmm_node_get_outfall_param(m_engine, idx, &v);
    return v;
}

DataObjectRef SWMMNodePropertyAdapter::outfallTidalCurveRef() const
{
    DataObjectRef r;
    r.engine = m_engine;
    r.layer = m_layer;
    r.kind = DataObjectRef::TidalCurve;
    const int idx = nodeIdx();
    if (idx >= 0 && outfallType() == TIDAL) {
        int curveIdx = -1;
        if (swmm_node_get_outfall_tidal(m_engine, idx, &curveIdx) == SWMM_OK) {
            if (const char *id = swmm_table_id(m_engine, curveIdx))
                r.currentName = QString::fromUtf8(id);
        }
    }
    return r;
}

DataObjectRef SWMMNodePropertyAdapter::outfallTimeseriesRef() const
{
    DataObjectRef r;
    r.engine = m_engine;
    r.layer = m_layer;
    r.kind = DataObjectRef::TimeSeries;
    const int idx = nodeIdx();
    if (idx >= 0 && outfallType() == TIMESERIES) {
        int tsIdx = -1;
        if (swmm_node_get_outfall_timeseries(m_engine, idx, &tsIdx) == SWMM_OK) {
            if (const char *id = swmm_table_id(m_engine, tsIdx))
                r.currentName = QString::fromUtf8(id);
        }
    }
    return r;
}

void SWMMNodePropertyAdapter::setOutfallStage(double v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    // Engine setter also flips outfall_type to FIXED — that's intentional;
    // setting a stage value only makes sense for a FIXED outfall.
    if (routeField("Stage elev", v))
        return;
    if (swmm_node_set_outfall_stage(m_engine, idx, v) == SWMM_OK)
        emit changed();
}

void SWMMNodePropertyAdapter::setOutfallTidalCurveRef(const DataObjectRef &r)
{
    const int idx = nodeIdx();
    if (idx < 0 || r.currentName.isEmpty())
        return;
    if (routeField("Tidal curve", QVariant::fromValue(r)))
        return;
    const int curveIdx = swmm_table_index(m_engine, r.currentName.toUtf8().constData());
    if (curveIdx < 0)
        return;
    if (swmm_node_set_outfall_tidal(m_engine, idx, curveIdx) == SWMM_OK)
        emit changed();
}

void SWMMNodePropertyAdapter::setOutfallTimeseriesRef(const DataObjectRef &r)
{
    const int idx = nodeIdx();
    if (idx < 0 || r.currentName.isEmpty())
        return;
    if (routeField("Stage series", QVariant::fromValue(r)))
        return;
    const int tsIdx = swmm_table_index(m_engine, r.currentName.toUtf8().constData());
    if (tsIdx < 0)
        return;
    if (swmm_node_set_outfall_timeseries(m_engine, idx, tsIdx) == SWMM_OK)
        emit changed();
}

// ---------------------------------------------------------------------------
// Slice AG.4 — storage-unit geometry accessors
// ---------------------------------------------------------------------------
//
// The engine keeps four independent storage slots: the tabular curve index, the
// functional power-law coefficients (A, B, C), the raw geometric dimensions
// (p1, p2, p3), and the shape that says which of them is authoritative.
//
// storageShape() used to DERIVE the shape from the curve index (curve >= 0 =>
// Tabular, else Functional). That could not express the four geometric shapes —
// they are curve-less but are not power-law functional either — so it now reads
// the engine's real shape field. Our enum's ordinals match SWMM_StorageShape, so
// the int passes straight through.

SWMMNodePropertyAdapter::StorageShape SWMMNodePropertyAdapter::storageShape() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return Functional;
    int shape = static_cast<int>(Functional);
    if (swmm_node_get_storage_shape(m_engine, idx, &shape) != SWMM_OK)
        return Functional;
    if (shape < Tabular || shape > Pyramidal)
        return Functional;
    return static_cast<StorageShape>(shape);
}

DataObjectRef SWMMNodePropertyAdapter::storageCurveRef() const
{
    DataObjectRef r;
    r.engine = m_engine;
    r.layer = m_layer;
    r.kind = DataObjectRef::StorageCurve;
    const int idx = nodeIdx();
    if (idx >= 0) {
        int curveIdx = -1;
        if (swmm_node_get_storage_curve(m_engine, idx, &curveIdx) == SWMM_OK && curveIdx >= 0) {
            if (const char *id = swmm_table_id(m_engine, curveIdx))
                r.currentName = QString::fromUtf8(id);
        }
    }
    return r;
}

// Functional coefficients — the engine exposes them only as an atomic
// (A, B, C) triple, so each getter reads the triple and returns one term.
double SWMMNodePropertyAdapter::storageCoeffA() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return 0.0;
    double a = 0.0, b = 0.0, c = 0.0;
    swmm_node_get_storage_functional(m_engine, idx, &a, &b, &c);
    return a;
}

double SWMMNodePropertyAdapter::storageExpB() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return 0.0;
    double a = 0.0, b = 0.0, c = 0.0;
    swmm_node_get_storage_functional(m_engine, idx, &a, &b, &c);
    return b;
}

double SWMMNodePropertyAdapter::storageConstC() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return 0.0;
    double a = 0.0, b = 0.0, c = 0.0;
    swmm_node_get_storage_functional(m_engine, idx, &a, &b, &c);
    return c;
}

void SWMMNodePropertyAdapter::setStorageShape(StorageShape v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;

    if (v == Tabular) {
        // Tabular — keep the current curve if one is already assigned.
        int curveIdx = -1;
        swmm_node_get_storage_curve(m_engine, idx, &curveIdx);
        if (curveIdx >= 0) {
            emit changed();
            return;
        }
        // Otherwise assign the first [STORAGE]-type curve (table type 1) in the
        // model. If none exist the switch can't complete; re-read leaves the row
        // on its previous shape so the combobox snaps back — the user must create
        // a curve first (via the "…" picker).
        const int n = swmm_table_count(m_engine);
        for (int i = 0; i < n; ++i) {
            int t = -1;
            if (swmm_table_get_type(m_engine, i, &t) == SWMM_OK && t == 1) {
                if (swmm_node_set_storage_curve(m_engine, idx, i) == SWMM_OK)
                    emit changed(); // engine sets shape = TABULAR alongside the curve
                return;
            }
        }
        emit changed();
        return;
    }

    // Functional or one of the four geometric shapes. The engine detaches any
    // curve itself and, for a geometric shape, re-derives its area coefficients
    // from the dimensions the node already carries.
    if (swmm_node_set_storage_shape(m_engine, idx, static_cast<int>(v)) != SWMM_OK)
        return;

    // A geometric shape needs valid L/W/Z (p1>0, p2>0, p3>=0, and p3!=0 for a
    // paraboloid), and the engine validates all three atomically. A node freshly
    // switched to a geometric shape carries zeroed dimensions, so the Property
    // Browser's one-cell-at-a-time edit of a single dimension (e.g. L=30 while W is
    // still 0) would be rejected and the switch would never "take". Seed a valid
    // unit default when the current dims don't validate; keep them when they do, so
    // switching a shape away and back preserves whatever the user already entered.
    if (v == Cylindrical || v == Conical || v == Paraboloid || v == Pyramidal) {
        double p1 = 0.0, p2 = 0.0, p3 = 0.0;
        swmm_node_get_storage_geometry(m_engine, idx, &p1, &p2, &p3);
        if (swmm_node_set_storage_geometry(m_engine, idx, p1, p2, p3) != SWMM_OK)
            swmm_node_set_storage_geometry(m_engine, idx, 1.0, 1.0, 1.0);
    }
    emit changed();
}

// --- Raw geometric dimensions (L/W/Z). Meaning is shape-dependent — see
//     storageshapegeom.h. The engine validates (L>0, W>0, Z>=0, Z!=0 on a
//     paraboloid) and rejects the whole write atomically, so a half-typed value
//     leaves the node on its last valid geometry instead of corrupting it.

double SWMMNodePropertyAdapter::storageParam1() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return 0.0;
    double p1 = 0.0, p2 = 0.0, p3 = 0.0;
    swmm_node_get_storage_geometry(m_engine, idx, &p1, &p2, &p3);
    return p1;
}

double SWMMNodePropertyAdapter::storageParam2() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return 0.0;
    double p1 = 0.0, p2 = 0.0, p3 = 0.0;
    swmm_node_get_storage_geometry(m_engine, idx, &p1, &p2, &p3);
    return p2;
}

double SWMMNodePropertyAdapter::storageParam3() const
{
    const int idx = nodeIdx();
    if (idx < 0)
        return 0.0;
    double p1 = 0.0, p2 = 0.0, p3 = 0.0;
    swmm_node_get_storage_geometry(m_engine, idx, &p1, &p2, &p3);
    return p3;
}

void SWMMNodePropertyAdapter::setStorageParam1(double v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (routeField("Shape param 1", v))
        return;
    double p1 = 0.0, p2 = 0.0, p3 = 0.0;
    swmm_node_get_storage_geometry(m_engine, idx, &p1, &p2, &p3);
    if (swmm_node_set_storage_geometry(m_engine, idx, v, p2, p3) == SWMM_OK)
        emit changed();
}

void SWMMNodePropertyAdapter::setStorageParam2(double v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (routeField("Shape param 2", v))
        return;
    double p1 = 0.0, p2 = 0.0, p3 = 0.0;
    swmm_node_get_storage_geometry(m_engine, idx, &p1, &p2, &p3);
    if (swmm_node_set_storage_geometry(m_engine, idx, p1, v, p3) == SWMM_OK)
        emit changed();
}

void SWMMNodePropertyAdapter::setStorageParam3(double v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (routeField("Shape param 3", v))
        return;
    double p1 = 0.0, p2 = 0.0, p3 = 0.0;
    swmm_node_get_storage_geometry(m_engine, idx, &p1, &p2, &p3);
    if (swmm_node_set_storage_geometry(m_engine, idx, p1, p2, v) == SWMM_OK)
        emit changed();
}

void SWMMNodePropertyAdapter::setStorageCurveRef(const DataObjectRef &r)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (r.currentName.isEmpty()) {
        // Clearing the curve reverts the node to the functional form.
        if (swmm_node_set_storage_curve(m_engine, idx, -1) == SWMM_OK)
            emit changed();
        return;
    }
    if (routeField("Storage curve", QVariant::fromValue(r)))
        return;
    const int curveIdx = swmm_table_index(m_engine, r.currentName.toUtf8().constData());
    if (curveIdx < 0)
        return;
    if (swmm_node_set_storage_curve(m_engine, idx, curveIdx) == SWMM_OK)
        emit changed();
}

// Coefficient setters — read-modify-write the atomic (A, B, C) triple so one
// row edits a single term without clobbering the others.
void SWMMNodePropertyAdapter::setStorageCoeffA(double v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (routeField("Func coeff A", v))
        return;
    double a = 0.0, b = 0.0, c = 0.0;
    swmm_node_get_storage_functional(m_engine, idx, &a, &b, &c);
    if (swmm_node_set_storage_functional(m_engine, idx, v, b, c) == SWMM_OK)
        emit changed();
}

void SWMMNodePropertyAdapter::setStorageExpB(double v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (routeField("Func exp B", v))
        return;
    double a = 0.0, b = 0.0, c = 0.0;
    swmm_node_get_storage_functional(m_engine, idx, &a, &b, &c);
    if (swmm_node_set_storage_functional(m_engine, idx, a, v, c) == SWMM_OK)
        emit changed();
}

void SWMMNodePropertyAdapter::setStorageConstC(double v)
{
    const int idx = nodeIdx();
    if (idx < 0)
        return;
    if (routeField("Func const C", v))
        return;
    double a = 0.0, b = 0.0, c = 0.0;
    swmm_node_get_storage_functional(m_engine, idx, &a, &b, &c);
    if (swmm_node_set_storage_functional(m_engine, idx, a, b, v) == SWMM_OK)
        emit changed();
}

DataObjectRef SWMMNodePropertyAdapter::lidControlRef() const
{
    DataObjectRef r;
    r.engine = m_engine;
    r.layer = m_layer;
    r.kind = DataObjectRef::LidControl;
    int control = -1;
    double sat = 0;
    if (nodeIdx() >= 0 && swmm_node_get_lid(m_engine, nodeIdx(), &control, &sat) == SWMM_OK &&
        control >= 0)
        r.currentName = QString::fromUtf8(swmm_lid_id(m_engine, control));
    return r;
}
double SWMMNodePropertyAdapter::lidInitialSaturation() const
{
    int control = -1;
    double sat = 0;
    if (nodeIdx() >= 0)
        swmm_node_get_lid(m_engine, nodeIdx(), &control, &sat);
    return sat;
}
void SWMMNodePropertyAdapter::setLidControlRef(const DataObjectRef &r)
{
    if (nodeIdx() < 0)
        return;
    const int c =
        r.currentName.isEmpty() ? -1 : swmm_lid_index(m_engine, r.currentName.toUtf8().constData());
    if (!r.currentName.isEmpty() && c < 0)
        return;
    if (m_layer) {
        if (r.kind == DataObjectRef::LidControl && r.engine == m_engine && r.layer == m_layer)
            m_layer->pushStorageLidEdits({m_name}, {{"node_lid_control", r.currentName}});
        emit structureRefreshRequested();
    } else if (swmm_node_set_lid(m_engine, nodeIdx(), c, lidInitialSaturation()) == SWMM_OK)
        emit changed();
}
void SWMMNodePropertyAdapter::setLidInitialSaturation(double sat)
{
    if (nodeIdx() < 0)
        return;
    int c = -1;
    double old = 0;
    if (m_layer) {
        m_layer->pushStorageLidEdits({m_name}, {{"node_lid_saturation", sat}});
        emit structureRefreshRequested();
    } else if (swmm_node_get_lid(m_engine, nodeIdx(), &c, &old) == SWMM_OK && c >= 0 &&
               swmm_node_set_lid(m_engine, nodeIdx(), c, sat) == SWMM_OK)
        emit changed();
}

SWMMNodePropertyAdapter::LidBottomOwnership SWMMNodePropertyAdapter::lidBottomOwnership() const
{
    int mode = 0;
    if (nodeIdx() >= 0)
        swmm_node_get_lid_bottom(m_engine, nodeIdx(), &mode);
    return LidBottomOwnership(mode);
}
void SWMMNodePropertyAdapter::setLidBottomOwnership(LidBottomOwnership mode)
{
    if (m_layer) {
        m_layer->pushStorageLidEdits({m_name}, {{"node_lid_bottom", int(mode)}});
        emit structureRefreshRequested();
    } else if (nodeIdx() >= 0 &&
               swmm_node_set_lid_bottom(m_engine, nodeIdx(), int(mode)) == SWMM_OK)
        emit changed();
}

NodeCompoundEditRef SWMMNodePropertyAdapter::lidBottomConnectionRef() const
{
    NodeCompoundEditRef r;
    r.engine = m_engine;
    r.layer = m_layer;
    r.nodeName = m_name;
    r.kind = NodeCompoundEditRef::LidBottomConnection;
    int mode = 0, control = -1;
    double sat = 0;
    if (nodeIdx() >= 0 && swmm_node_get_lid(m_engine, nodeIdx(), &control, &sat) == SWMM_OK &&
        control >= 0 && swmm_node_get_lid_bottom(m_engine, nodeIdx(), &mode) == SWMM_OK)
        r.summary = mode == 2   ? tr("Mesh aquifer")
                    : mode == 1 ? tr("Sealed")
                                : tr("Keep current behavior");
    else
        r.summary = tr("No storage LID");
    return r;
}
