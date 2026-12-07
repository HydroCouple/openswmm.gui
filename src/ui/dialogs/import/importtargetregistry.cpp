/**
 * @file      importtargetregistry.cpp
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — static schema registry for the "Import Feature Layer →
 *            SWMM Objects" dialog.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/import/importtargetregistry.h"
#include "ui/heatproperties.h"

namespace openswmmvis::import
{

namespace
{

// Shorthand builders --------------------------------------------------------

/**
 * @return Required QString name descriptor consumed by constructor, empty adapterProperty/enum
 *   list. Metadata only, no identity validation/source read.
 */
TargetAttribute nameAttr()
{
    return {QStringLiteral("name"),
            ImportTargetRegistry::tr("Name (unique ID)"),
            QMetaType::QString,
            /*required*/ true,
            QString(),
            {}};
}

/**
 * @param[in] key Required Latin-1 endpoint key, copied.
 * @param[in] label Display label copied.
 * @return Optional QString endpoint descriptor, empty adapter property; planner strategy resolves
 *   required-ness and defaults are not endpoint column lookup. No source access.
 */
TargetAttribute endpointAttr(const char *key, const QString &label)
{
    // Consumed by applyLinkAdd, not by an adapter property. Marked
    // optional here; the planner enforces required-ness only when the
    // "use attribute columns" endpoint strategy is enabled alone.
    return {QLatin1String(key), label,     QMetaType::QString,
            /*required*/ false, QString(), {}};
}

/**
 * @param[in] key Required Latin-1 stable target key, copied.
 * @param[in] label Translated/display label copied.
 * @param[in] prop Required Latin-1 adapter property name copied, empty means ctor-consumed.
 * @param[in] setter Latin-1 Attribute Table setter tag whose ColumnSpec gives the row's editor.
 * @return New optional Double descriptor. No min/max/unit conversion, provider access or source
 *   mutation.
 */
TargetAttribute dbl(const char *key, const QString &label, const char *prop, const char *setter)
{
    TargetAttribute a{QLatin1String(key), label, QMetaType::Double, false, QLatin1String(prop), {}};
    a.setterTag = QLatin1String(setter);
    return a;
}

/**
 * @param[in] key Required Latin-1 stable target key, copied.
 * @param[in] label Translated/display label copied.
 * @param[in] prop Required Latin-1 adapter property name copied.
 * @param[in] setter Latin-1 Attribute Table setter tag whose ColumnSpec gives the row's editor.
 * @return New optional Int descriptor without enum choices.
 */
TargetAttribute intAttr(const char *key, const QString &label, const char *prop,
                        const char *setter)
{
    TargetAttribute a{QLatin1String(key), label, QMetaType::Int, false, QLatin1String(prop), {}};
    a.setterTag = QLatin1String(setter);
    return a;
}

/**
 * @param[in] key Required Latin-1 stable target key, copied.
 * @param[in] label Translated/display label copied.
 * @param[in] prop Required Latin-1 adapter property name copied.
 * @param[in] setter Latin-1 Attribute Table setter tag whose ColumnSpec gives the row's editor.
 * @return New optional QString descriptor.
 */
TargetAttribute str(const char *key, const QString &label, const char *prop, const char *setter)
{
    TargetAttribute a{QLatin1String(key), label, QMetaType::QString, false, QLatin1String(prop), {}};
    a.setterTag = QLatin1String(setter);
    return a;
}

/**
 * @param[in] key Required Latin-1 stable target key, copied.
 * @param[in] label Translated/display label copied.
 * @param[in] prop Required Latin-1 adapter property name copied.
 * @param[in] setter Latin-1 Attribute Table setter tag whose ColumnSpec gives the row's editor.
 * @param[in] choices Moved ordered enum labels/codes, no validation/deduplication.
 * @return New optional Int descriptor with enum choices.
 */
TargetAttribute enm(const char *key, const QString &label, const char *prop, const char *setter,
                    QVector<EnumChoice> choices)
{
    TargetAttribute a{QLatin1String(key), label,           QMetaType::Int,
                      false,              QLatin1String(prop), std::move(choices)};
    a.setterTag = QLatin1String(setter);
    return a;
}

/**
 * @param[in] key Required Latin-1 stable target key, copied.
 * @param[in] label Translated/display label copied.
 * @param[in] prop Adapter property of type DataObjectRef; the executor wraps the name.
 * @param[in] setter Latin-1 Attribute Table setter tag of the matching reference column.
 * @param[in] refKind DataObjectRef::Kind the name must belong to.
 * @return New optional QString descriptor whose value is a curve or time-series name.
 */
TargetAttribute ref(const char *key, const QString &label, const char *prop, const char *setter,
                    int refKind)
{
    TargetAttribute a = str(key, label, prop, setter);
    a.refKind = refKind;
    return a;
}

/** @return \p a marked required (needs a value on a created object when it applies). */
TargetAttribute req(TargetAttribute a)
{
    a.required = true;
    return a;
}

/** @return \p a with derivation \p d. */
TargetAttribute derived(TargetAttribute a, Derivation d)
{
    a.derive = d;
    return a;
}

/** @return \p a applying only while row \p key holds one of \p codes. */
TargetAttribute when(TargetAttribute a, const char *key, QVector<int> codes)
{
    a.whenKey = QLatin1String(key);
    a.whenCodes = std::move(codes);
    return a;
}

// Enum choice tables — codes mirror the adapter Q_ENUMs
// (SWMMNodePropertyAdapter / SWMMLinkPropertyAdapter /
// SWMMRainGagePropertyAdapter), which mirror the engine.

/**
 * @return New ordered canonical-label/engine-code metadata: NO=0/YES=1. Labels matched
 *   case-insensitively by coercer, static/not translated here. No source lookup/write or enum
 *   membership enforcement at creation.
 */
QVector<EnumChoice> flapGateChoices()
{
    return {{QStringLiteral("NO"), 0}, {QStringLiteral("YES"), 1}};
}

/**
 * @return New ordered canonical-label/engine-code metadata:
 *   FREE0,NORMAL1,FIXED2,TIDAL3,TIMESERIES4. Labels matched case-insensitively by coercer,
 *   static/not translated here. No source lookup/write or enum membership enforcement at creation.
 */
QVector<EnumChoice> outfallTypeChoices()
{
    return {{QStringLiteral("FREE"), 0},
            {QStringLiteral("NORMAL"), 1},
            {QStringLiteral("FIXED"), 2},
            {QStringLiteral("TIDAL"), 3},
            {QStringLiteral("TIMESERIES"), 4}};
}

/**
 * @return New ordered canonical-label/engine-code metadata: CUTOFF0,OVERFLOW1,TABULAR2,WEIR3.
 *   Labels matched case-insensitively by coercer, static/not translated here. No source
 *   lookup/write or enum membership enforcement at creation.
 */
QVector<EnumChoice> dividerTypeChoices()
{
    return {{QStringLiteral("CUTOFF"), 0},
            {QStringLiteral("OVERFLOW"), 1},
            {QStringLiteral("TABULAR"), 2},
            {QStringLiteral("WEIR"), 3}};
}

/**
 * @return New ordered canonical-label/engine-code metadata: INTENSITY0,VOLUME1,CUMULATIVE2. Labels
 *   matched case-insensitively by coercer, static/not translated here. No source lookup/write or
 *   enum membership enforcement at creation.
 */
QVector<EnumChoice> rainTypeChoices()
{
    return {{QStringLiteral("INTENSITY"), 0},
            {QStringLiteral("VOLUME"), 1},
            {QStringLiteral("CUMULATIVE"), 2}};
}

/**
 * @return New ordered canonical-label/engine-code metadata: TIMESERIES0/FILE1. Labels matched
 *   case-insensitively by coercer, static/not translated here. No source lookup/write or enum
 *   membership enforcement at creation.
 */
QVector<EnumChoice> rainSourceChoices()
{
    return {{QStringLiteral("TIMESERIES"), 0}, {QStringLiteral("FILE"), 1}};
}

/**
 * @return New ordered canonical-label/engine-code metadata: IN0/MM1. Labels matched
 *   case-insensitively by coercer, static/not translated here. No source lookup/write or enum
 *   membership enforcement at creation.
 */
QVector<EnumChoice> rainUnitChoices()
{
    return {{QStringLiteral("IN"), 0}, {QStringLiteral("MM"), 1}};
}

/**
 * @return New ordered canonical-label/engine-code metadata: OFF0/ON1. Labels matched
 *   case-insensitively by coercer, static/not translated here. No source lookup/write or enum
 *   membership enforcement at creation.
 */
QVector<EnumChoice> pumpStateChoices()
{
    return {{QStringLiteral("OFF"), 0}, {QStringLiteral("ON"), 1}};
}

/**
 * @return New ordered canonical-label/engine-code metadata: SIDE0/BOTTOM1. Labels matched
 *   case-insensitively by coercer, static/not translated here. No source lookup/write or enum
 *   membership enforcement at creation.
 */
QVector<EnumChoice> orificeTypeChoices()
{
    return {{QStringLiteral("SIDE"), 0}, {QStringLiteral("BOTTOM"), 1}};
}

/**
 * @return New ordered canonical-label/engine-code metadata:
 *   TRANSVERSE0,SIDEFLOW1,V-NOTCH2,TRAPEZOIDAL3,ROADWAY4. Labels matched case-insensitively by
 *   coercer, static/not translated here. No source lookup/write or enum membership enforcement at
 *   creation.
 */
QVector<EnumChoice> weirTypeChoices()
{
    return {{QStringLiteral("TRANSVERSE"), 0},
            {QStringLiteral("SIDEFLOW"), 1},
            {QStringLiteral("V-NOTCH"), 2},
            {QStringLiteral("TRAPEZOIDAL"), 3},
            {QStringLiteral("ROADWAY"), 4}};
}

/**
 * @return New ordered canonical-label/engine-code metadata:
 *   FUNCTIONAL/HEAD0,FUNCTIONAL/DEPTH1,TABULAR/HEAD2,TABULAR/DEPTH3. Labels matched
 *   case-insensitively by coercer, static/not translated here. No source lookup/write or enum
 *   membership enforcement at creation.
 */
QVector<EnumChoice> outletRatingChoices()
{
    return {{QStringLiteral("FUNCTIONAL/HEAD"), 0},
            {QStringLiteral("FUNCTIONAL/DEPTH"), 1},
            {QStringLiteral("TABULAR/HEAD"), 2},
            {QStringLiteral("TABULAR/DEPTH"), 3}};
}

/**
 * @return Storage shapes with the engine codes of SWMMNodePropertyAdapter::StorageShape:
 *   TABULAR0, FUNCTIONAL1, CYLINDRICAL2, CONICAL3, PARABOLIC4, PYRAMIDAL5.
 */
QVector<EnumChoice> storageShapeChoices()
{
    return {{QStringLiteral("TABULAR"), 0},     {QStringLiteral("FUNCTIONAL"), 1},
            {QStringLiteral("CYLINDRICAL"), 2}, {QStringLiteral("CONICAL"), 3},
            {QStringLiteral("PARABOLIC"), 4},   {QStringLiteral("PYRAMIDAL"), 5}};
}

/**
 * @return Conduit cross-section shapes a plain value can describe, with the engine SWMM_XSECT
 *   codes, in the property grid's picker order. IRREGULAR, CUSTOM and STREET are left out: their
 *   geometry names a transect, shape curve or street, which a feature column cannot carry.
 */
QVector<EnumChoice> conduitShapeChoices()
{
    return {{QStringLiteral("CIRCULAR"), 0},        {QStringLiteral("FILLED_CIRCULAR"), 1},
            {QStringLiteral("RECT_CLOSED"), 2},     {QStringLiteral("RECT_OPEN"), 3},
            {QStringLiteral("TRAPEZOIDAL"), 4},     {QStringLiteral("TRIANGULAR"), 5},
            {QStringLiteral("PARABOLIC"), 6},       {QStringLiteral("POWER"), 7},
            {QStringLiteral("RECT_TRIANGULAR"), 16}, {QStringLiteral("RECT_ROUND"), 17},
            {QStringLiteral("MOD_BASKETHANDLE"), 8}, {QStringLiteral("HORIZ_ELLIPSE"), 18},
            {QStringLiteral("VERT_ELLIPSE"), 19},   {QStringLiteral("ARCH"), 20},
            {QStringLiteral("EGGSHAPED"), 9},       {QStringLiteral("HORSESHOE"), 10},
            {QStringLiteral("GOTHIC"), 11},         {QStringLiteral("CATENARY"), 12},
            {QStringLiteral("SEMIELLIPTICAL"), 13}, {QStringLiteral("BASKETHANDLE"), 14},
            {QStringLiteral("SEMICIRCULAR"), 15},   {QStringLiteral("FORCE_MAIN"), 23},
            {QStringLiteral("DUMMY"), 25}};
}

/** @return The orifice shapes the engine accepts: CIRCULAR0, RECT_CLOSED2. */
QVector<EnumChoice> orificeShapeChoices()
{
    return {{QStringLiteral("CIRCULAR"), 0}, {QStringLiteral("RECT_CLOSED"), 2}};
}

// Conduit shape codes whose geom2 / geom3 / geom4 is a dimension (xsectshapegeom.h labels).
const QVector<int> kShapesWithGeom1 = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11,
                                       12, 13, 14, 15, 16, 17, 18, 19, 20, 23};
const QVector<int> kShapesWithGeom2 = {1, 2, 3, 4, 5, 6, 7, 8, 16, 17, 18, 19, 20, 23};
const QVector<int> kShapesWithGeom3 = {4, 7, 8, 16, 17};
const QVector<int> kShapesWithGeom4 = {4};

} // namespace

QVector<TargetKind> ImportTargetRegistry::allKinds()
{
    return {TargetKind::Junction, TargetKind::Outfall, TargetKind::Storage, TargetKind::Divider,
            TargetKind::RainGage, TargetKind::Conduit, TargetKind::Pump,    TargetKind::Orifice,
            TargetKind::Weir,     TargetKind::Outlet};
}

QString ImportTargetRegistry::kindLabel(TargetKind k)
{
    switch (k) {
    case TargetKind::Junction:
        return tr("Junction");
    case TargetKind::Outfall:
        return tr("Outfall");
    case TargetKind::Storage:
        return tr("Storage Unit");
    case TargetKind::Divider:
        return tr("Flow Divider");
    case TargetKind::RainGage:
        return tr("Rain Gage");
    case TargetKind::Conduit:
        return tr("Conduit");
    case TargetKind::Pump:
        return tr("Pump");
    case TargetKind::Orifice:
        return tr("Orifice");
    case TargetKind::Weir:
        return tr("Weir");
    case TargetKind::Outlet:
        return tr("Outlet");
    }
    return {};
}

bool ImportTargetRegistry::isNodeKind(TargetKind k)
{
    return k == TargetKind::Junction || k == TargetKind::Outfall || k == TargetKind::Storage ||
           k == TargetKind::Divider;
}

bool ImportTargetRegistry::isLinkKind(TargetKind k)
{
    return k == TargetKind::Conduit || k == TargetKind::Pump || k == TargetKind::Orifice ||
           k == TargetKind::Weir || k == TargetKind::Outlet;
}

bool ImportTargetRegistry::isPointKind(TargetKind k)
{
    return isNodeKind(k) || k == TargetKind::RainGage;
}

int ImportTargetRegistry::swmmNodeType(TargetKind k)
{
    switch (k) {
    case TargetKind::Junction:
        return 0;
    case TargetKind::Outfall:
        return 1;
    case TargetKind::Storage:
        return 2;
    case TargetKind::Divider:
        return 3;
    default:
        return -1;
    }
}

int ImportTargetRegistry::swmmLinkType(TargetKind k)
{
    switch (k) {
    case TargetKind::Conduit:
        return 0;
    case TargetKind::Pump:
        return 1;
    case TargetKind::Orifice:
        return 2;
    case TargetKind::Weir:
        return 3;
    case TargetKind::Outlet:
        return 4;
    default:
        return -1;
    }
}

QVector<TargetAttribute> ImportTargetRegistry::attributesFor(TargetKind kind)
{
    QVector<TargetAttribute> a;
    a << nameAttr();

    if (isLinkKind(kind)) {
        a << endpointAttr("fromNode", tr("From Node (column)"))
          << endpointAttr("toNode", tr("To Node (column)"));
    }

    using D = Derivation;
    switch (kind) {
    case TargetKind::Junction:
        a << req(derived(dbl("invertElev", tr("Invert Elevation"), "invertElev",
                             "node_invert_elev"),
                         D::TerrainInvert))
          << req(derived(dbl("maxDepth", tr("Max Depth"), "maxDepth", "node_max_depth"),
                         D::TerrainMaxDepth))
          << dbl("initialDepth", tr("Initial Depth"), "initialDepth", "node_initial_depth")
          << dbl("surchargeDepth", tr("Surcharge Depth"), "surchargeDepth",
                 "node_surcharge_depth")
          << dbl("storageArea", tr("Storage Area"), "storageArea", "node_storage_area")
          << dbl("pondedArea", tr("Ponded Area"), "pondedArea", "node_ponded_area")
          << str("tag", tr("Tag"), "tag", "node_tag");
        break;

    case TargetKind::Outfall:
        a << req(derived(dbl("invertElev", tr("Invert Elevation"), "invertElev",
                             "node_invert_elev"),
                         D::TerrainInvert))
          << req(enm("outfallType", tr("Outfall Type"), "outfallType", "node_outfall_type",
                     outfallTypeChoices()))
          // NOTE: writing outfallStage flips the outfall type to FIXED —
          // deliberate engine invariant (see swmmnodepropertyadapter.h,
          // Slice DA.4.3) — so the row applies only to FIXED outfalls.
          << req(when(dbl("outfallStage", tr("Fixed Stage"), "outfallStage",
                          "node_outfall_stage"),
                      "outfallType", {2}))
          << req(when(ref("outfallTidalCurve", tr("Tidal Curve"), "outfallTidalCurve",
                          "node_outfall_tidal_ref", kRefTidalCurve),
                      "outfallType", {3}))
          << req(when(ref("outfallTimeseries", tr("Stage Time Series"), "outfallTimeseries",
                          "node_outfall_timeseries_ref", kRefTimeSeries),
                      "outfallType", {4}))
          << enm("flapGate", tr("Flap Gate"), "outfallFlapGate", "node_outfall_flap_gate",
                 flapGateChoices())
          << str("tag", tr("Tag"), "tag", "node_tag");
        break;

    case TargetKind::Storage:
        a << req(derived(dbl("invertElev", tr("Invert Elevation"), "invertElev",
                             "node_invert_elev"),
                         D::TerrainInvert))
          << req(derived(dbl("maxDepth", tr("Max Depth"), "maxDepth", "node_max_depth"),
                         D::TerrainMaxDepth))
          << dbl("initialDepth", tr("Initial Depth"), "initialDepth", "node_initial_depth")
          << dbl("surchargeDepth", tr("Surcharge Depth"), "surchargeDepth",
                 "node_surcharge_depth")
          << req(enm("storageShape", tr("Storage Shape"), "storageShape", "node_storage_shape",
                     storageShapeChoices()))
          << req(when(ref("storageCurve", tr("Storage Curve"), "storageCurve",
                          "node_storage_curve_ref", kRefStorageCurve),
                      "storageShape", {0}))
          << req(when(dbl("storageCoeffA", tr("Area Coefficient"), "storageCoeffA",
                          "node_storage_coeff_a"),
                      "storageShape", {1}))
          << when(dbl("storageExpB", tr("Area Exponent"), "storageExpB", "node_storage_exp_b"),
                  "storageShape", {1})
          << when(dbl("storageConstC", tr("Area Constant"), "storageConstC",
                      "node_storage_const_c"),
                  "storageShape", {1})
          << req(when(dbl("storageParam1", tr("Shape Param 1 (length / axis)"), "storageParam1",
                          "node_storage_param1"),
                      "storageShape", {2, 3, 4, 5}))
          << req(when(dbl("storageParam2", tr("Shape Param 2 (width / axis)"), "storageParam2",
                          "node_storage_param2"),
                      "storageShape", {2, 3, 4, 5}))
          << req(when(dbl("storageParam3", tr("Shape Param 3 (slope / height)"),
                          "storageParam3", "node_storage_param3"),
                      "storageShape", {3, 4, 5}))
          << dbl("seepRate", tr("Seepage Rate"), "seepRate", "node_storage_seep_rate")
          << str("tag", tr("Tag"), "tag", "node_tag");
        break;

    case TargetKind::Divider:
        a << req(derived(dbl("invertElev", tr("Invert Elevation"), "invertElev",
                             "node_invert_elev"),
                         D::TerrainInvert))
          << req(derived(dbl("maxDepth", tr("Max Depth"), "maxDepth", "node_max_depth"),
                         D::TerrainMaxDepth))
          << dbl("initialDepth", tr("Initial Depth"), "initialDepth", "node_initial_depth")
          << dbl("surchargeDepth", tr("Surcharge Depth"), "surchargeDepth",
                 "node_surcharge_depth")
          << dbl("pondedArea", tr("Ponded Area"), "pondedArea", "node_ponded_area")
          << req(enm("dividerType", tr("Divider Type"), "dividerType", "node_divider_type",
                     dividerTypeChoices()))
          << str("tag", tr("Tag"), "tag", "node_tag");
        break;

    case TargetKind::RainGage:
        a << req(enm("rainType", tr("Rain Format"), "rainType", "gage_rain_type",
                     rainTypeChoices()))
          << dbl("snowFactor", tr("Snow Catch Factor"), "snowFactor", "gage_snow_factor")
          << dbl("scaleFactor", tr("Rainfall Scale Factor"), "scaleFactor", "gage_scale_factor")
          << req(enm("dataSource", tr("Data Source"), "dataSource", "gage_data_source",
                     rainSourceChoices()))
          << req(when(ref("seriesName", tr("Time Series"), "seriesName", "gage_series_ref",
                          kRefTimeSeries),
                      "dataSource", {0}))
          << req(when(str("filePath", tr("Rain File Path"), "filePath", "gage_file_path"),
                      "dataSource", {1}))
          << req(when(str("stationId", tr("Station ID"), "stationId", "gage_station_id"),
                      "dataSource", {1}))
          << req(when(enm("rainUnits", tr("Rain Units"), "rainUnits", "gage_rain_units",
                          rainUnitChoices()),
                      "dataSource", {1}));
        break;

    case TargetKind::Conduit:
        a << req(derived(dbl("length", tr("Length"), "length", "link_length"),
                         D::GeometryLength))
          << req(dbl("roughness", tr("Roughness"), "roughness", "link_roughness"))
          << req(derived(dbl("offsetUp", tr("Inlet Offset"), "offsetUp", "link_offset_up"),
                         D::TerrainOffsetUp))
          << req(derived(dbl("offsetDn", tr("Outlet Offset"), "offsetDn", "link_offset_dn"),
                         D::TerrainOffsetDn))
          << dbl("initialFlow", tr("Initial Flow"), "initialFlow", "link_initial_flow")
          << dbl("maxFlow", tr("Max Flow"), "maxFlow", "link_max_flow")
          << dbl("lossInlet", tr("Entry Loss Coeff."), "lossInlet", "link_loss_inlet")
          << dbl("lossOutlet", tr("Exit Loss Coeff."), "lossOutlet", "link_loss_outlet")
          << dbl("lossAvg", tr("Avg. Loss Coeff."), "lossAvg", "link_loss_avg")
          << dbl("seepRate", tr("Seepage Rate"), "seepRate", "link_seep_rate")
          << intAttr("barrels", tr("Barrels"), "barrels", "link_barrels")
          << enm("flapGate", tr("Flap Gate"), "flapGate", "link_flap_gate", flapGateChoices())
          << req(enm("xsectShape", tr("Cross-Section Shape"), "xsectShape", "link_xsect_shape",
                     conduitShapeChoices()))
          << req(when(dbl("geom1", tr("Geom1 (depth/diam.)"), "geom1", "link_xsect_geom1"),
                      "xsectShape", kShapesWithGeom1))
          << when(dbl("geom2", tr("Geom2"), "geom2", "link_xsect_geom2"), "xsectShape",
                  kShapesWithGeom2)
          << when(dbl("geom3", tr("Geom3"), "geom3", "link_xsect_geom3"), "xsectShape",
                  kShapesWithGeom3)
          << when(dbl("geom4", tr("Geom4"), "geom4", "link_xsect_geom4"), "xsectShape",
                  kShapesWithGeom4)
          << str("tag", tr("Tag"), "tag", "link_tag");
        break;

    case TargetKind::Pump:
        // "*" (or an empty value) names the ideal pump, which needs no curve.
        a << req(ref("pumpCurve", tr("Pump Curve"), "pumpCurve", "link_pump_curve_ref",
                     kRefPumpCurve))
          << enm("initState", tr("Initial Status"), "initState", "link_pump_init_state",
                 pumpStateChoices())
          << dbl("startupDepth", tr("Startup Depth"), "startupDepth", "link_pump_startup_depth")
          << dbl("shutoffDepth", tr("Shutoff Depth"), "shutoffDepth", "link_pump_shutoff_depth")
          << str("tag", tr("Tag"), "tag", "link_tag");
        break;

    case TargetKind::Orifice:
        a << req(enm("orificeType", tr("Orifice Type"), "orificeType", "link_orifice_type",
                     orificeTypeChoices()))
          << req(dbl("offset", tr("Inlet Offset"), "offset", "link_offset_up"))
          << req(dbl("dischargeCoeff", tr("Discharge Coeff."), "dischargeCoeff",
                     "link_discharge_coeff"))
          << enm("flapGate", tr("Flap Gate"), "flapGate", "link_flap_gate", flapGateChoices())
          << dbl("openCloseRate", tr("Open/Close Rate (1/s)"), "openCloseRate",
                 "link_orifice_open_close_rate")
          << req(enm("xsectShape", tr("Cross-Section Shape"), "xsectShape", "link_xsect_shape",
                     orificeShapeChoices()))
          << req(dbl("geom1", tr("Geom1 (depth/diam.)"), "geom1", "link_xsect_geom1"))
          << when(dbl("geom2", tr("Geom2 (width)"), "geom2", "link_xsect_geom2"), "xsectShape",
                  {2})
          << str("tag", tr("Tag"), "tag", "link_tag");
        break;

    case TargetKind::Weir:
        // No shape row: the engine's weir shape follows the weir type (weirXsectShape).
        a << req(enm("weirType", tr("Weir Type"), "weirType", "link_weir_type",
                     weirTypeChoices()))
          << dbl("offsetUp", tr("Inlet Offset"), "offsetUp", "link_offset_up")
          << dbl("offsetDn", tr("Outlet Offset"), "offsetDn", "link_offset_dn")
          << req(dbl("crestHeight", tr("Crest Height"), "crestHeight", "link_crest_height"))
          << req(dbl("dischargeCoeff", tr("Discharge Coeff."), "dischargeCoeff",
                     "link_discharge_coeff"))
          << dbl("endContractions", tr("End Contractions"), "endContractions",
                 "link_end_contractions")
          << enm("flapGate", tr("Flap Gate"), "flapGate", "link_flap_gate", flapGateChoices())
          << req(dbl("geom1", tr("Geom1 (height)"), "geom1", "link_xsect_geom1"))
          << req(dbl("geom2", tr("Geom2 (length)"), "geom2", "link_xsect_geom2"))
          << when(dbl("geom3", tr("Geom3 (side slope)"), "geom3", "link_xsect_geom3"),
                  "weirType", {3})
          << str("tag", tr("Tag"), "tag", "link_tag");
        break;

    case TargetKind::Outlet:
        a << req(dbl("offset", tr("Inlet Offset"), "offset", "link_offset_up"))
          << req(enm("ratingType", tr("Rating Curve Type"), "ratingType",
                     "link_outlet_rating_type", outletRatingChoices()))
          << req(when(dbl("coefficient", tr("Coefficient"), "coefficient",
                          "link_discharge_coeff"),
                      "ratingType", {0, 1}))
          << req(when(dbl("expon", tr("Exponent"), "expon", "link_outlet_expon"), "ratingType",
                      {0, 1}))
          << req(when(ref("outletCurve", tr("Rating Curve"), "outletCurve",
                          "link_pump_curve_ref", kRefRatingCurve),
                      "ratingType", {2, 3}))
          << enm("flapGate", tr("Flap Gate"), "flapGate", "link_flap_gate", flapGateChoices())
          << str("tag", tr("Tag"), "tag", "link_tag");
        break;
    }

    if (isNodeKind(kind) || kind == TargetKind::Conduit) {
        const int count = kind == TargetKind::Conduit ? 14 : 6;
        for (int i = 0; i < count; ++i) {
            const QString key =
                QStringLiteral("heat.") + QLatin1String(OpenSWMMVis::heatProperties()[i].key);
            a.append({key,
                      tr("Heat: %1").arg(OpenSWMMVis::heatPropertyLabel(i)),
                      QMetaType::Double,
                      false,
                      key,
                      {}});
        }
    }
    return a;
}

bool ImportTargetRegistry::applies(const TargetAttribute &attr, const QVariantMap &values)
{
    if (attr.whenKey.isEmpty())
        return true;
    const auto it = values.constFind(attr.whenKey);
    if (it == values.constEnd() || !it->isValid() || it->isNull())
        return true; // the object's current engine value decides
    bool ok = false;
    const int code = it->toInt(&ok);
    return ok && attr.whenCodes.contains(code);
}

TargetAttribute ImportTargetRegistry::attribute(TargetKind kind, const QString &key)
{
    const QVector<TargetAttribute> all = attributesFor(kind);
    for (const TargetAttribute &t : all)
        if (t.key == key)
            return t;
    return {};
}

} // namespace openswmmvis::import
