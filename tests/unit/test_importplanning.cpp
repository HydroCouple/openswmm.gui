/**
 * @file      test_importplanning.cpp
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — unit coverage for the pure
 *         planning core: target registry schema, mapping JSON
 *         round-trip, value coercion, and the endpoint-resolution /
 *         conflict-policy matrix of buildImportPlan().
 *
 * Everything under test is Qt-Core-only (no GDAL / engine / widgets) —
 * see importplanning.h. Synthetic SourceFeatures play the role of OGR
 * features already transformed into the model CRS.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <gtest/gtest.h>

#include <QJsonDocument>
#include <QPointF>
#include <QVariantMap>

#include <limits>

#include "core/polylinemeasure.h"
#include "ui/dialogs/import/importmapping.h"
#include "ui/dialogs/import/importplan.h"
#include "ui/dialogs/import/importplanning.h"
#include "ui/dialogs/import/importtargetregistry.h"

using namespace openswmmvis::import;

namespace
{

/**
 *
 * @brief Build one already-transformed point import fixture.
 * @param fid Copied source feature ID, not resolved in a dataset.
 * @param name Copied ID attribute, replacing any ID entry in extra.
 * @param x X in the model CRS coordinate units.
 * @param y Y in the same units.
 * @param extra By-value attributes moved into the result before assigning ID.
 * @return Owned one-point source feature. No coordinate/attribute validation,
 * reprojection or persistent model mutation.
 *
 */
SourceFeature pointFeat(long long fid, const QString &name, double x, double y,
                        QVariantMap extra = {})
{
    SourceFeature f;
    f.fid = fid;
    f.points = {QPointF(x, y)};
    f.attrs = std::move(extra);
    f.attrs.insert(QStringLiteral("ID"), name);
    return f;
}

/**
 *
 * @brief Build an already-transformed line import fixture.
 * @param fid Copied source feature ID.
 * @param name Copied ID attribute, replacing any ID entry in extra.
 * @param pts Borrowed ordered model-CRS coordinates, copied verbatim; invalid/short
 * polylines are deliberately retained for downstream validation.
 * @param extra By-value attributes moved into the feature before assigning ID.
 * @return Owned source feature without dataset access or engine mutation.
 *
 */
SourceFeature lineFeat(long long fid, const QString &name, const QVector<QPointF> &pts,
                       QVariantMap extra = {})
{
    SourceFeature f;
    f.fid = fid;
    f.points = pts;
    f.attrs = std::move(extra);
    f.attrs.insert(QStringLiteral("ID"), name);
    return f;
}

/**
 *
 * @brief Build the minimum mapping a Create needs: name bound to source ID, and a default for
 * every required row that is not a curve / series reference (the first enum choice, 1.0, or
 * "x").
 * @param kind Target element family copied into the mapping.
 * @return Owned mapping; all conflict/endpoint policies retain defaults. Does not validate data
 * or perform an import.
 *
 */
ImportMapping baseMapping(TargetKind kind)
{
    ImportMapping m;
    m.kind = kind;
    AttributeBinding name;
    name.targetKey = QStringLiteral("name");
    name.sourceField = QStringLiteral("ID");
    m.bindings.append(name);
    for (const TargetAttribute &ta : ImportTargetRegistry::attributesFor(kind)) {
        if (!ta.required || ta.key == QLatin1String("name") || ta.refKind >= 0)
            continue;
        AttributeBinding b;
        b.targetKey = ta.key;
        b.defaultValue = !ta.enumChoices.isEmpty()        ? QVariant(ta.enumChoices.first().code)
                         : ta.type == QMetaType::QString ? QVariant(QStringLiteral("x"))
                                                         : QVariant(1.0);
        m.bindings.append(b);
    }
    return m;
}

/**
 * @brief Keys of the required rows of one kind, in registry order.
 * @param kind Target kind.
 * @return Keys whose TargetAttribute::required is set.
 */
QStringList requiredKeys(TargetKind kind)
{
    QStringList keys;
    for (const TargetAttribute &ta : ImportTargetRegistry::attributesFor(kind))
        if (ta.required)
            keys << ta.key;
    return keys;
}

} // namespace

// ===========================================================================
// Registry
// ===========================================================================

TEST(ImportTargetRegistry, NameIsFirstAndRequiredForEveryKind)
{
    for (TargetKind k : ImportTargetRegistry::allKinds()) {
        const auto attrs = ImportTargetRegistry::attributesFor(k);
        ASSERT_FALSE(attrs.isEmpty());
        EXPECT_EQ(attrs.first().key.toStdString(), "name");
        EXPECT_TRUE(attrs.first().required);
    }
}

TEST(ImportTargetRegistry, SwmmRequiredRowsPerKind)
{
    const auto keys = [](std::initializer_list<const char *> l) {
        QStringList out;
        for (const char *k : l)
            out << QLatin1String(k);
        return out;
    };
    EXPECT_EQ(requiredKeys(TargetKind::Junction), keys({"name", "invertElev", "maxDepth"}));
    EXPECT_EQ(requiredKeys(TargetKind::Outfall),
              keys({"name", "invertElev", "outfallType", "outfallStage", "outfallTidalCurve",
                    "outfallTimeseries"}));
    EXPECT_EQ(requiredKeys(TargetKind::Storage),
              keys({"name", "invertElev", "maxDepth", "storageShape", "storageCurve",
                    "storageCoeffA", "storageParam1", "storageParam2", "storageParam3"}));
    EXPECT_EQ(requiredKeys(TargetKind::Divider),
              keys({"name", "invertElev", "maxDepth", "dividerType"}));
    EXPECT_EQ(requiredKeys(TargetKind::RainGage),
              keys({"name", "rainType", "dataSource", "seriesName", "filePath", "stationId",
                    "rainUnits"}));
    EXPECT_EQ(requiredKeys(TargetKind::Conduit),
              keys({"name", "length", "roughness", "offsetUp", "offsetDn", "xsectShape", "geom1"}));
    EXPECT_EQ(requiredKeys(TargetKind::Pump), keys({"name", "pumpCurve"}));
    EXPECT_EQ(requiredKeys(TargetKind::Orifice),
              keys({"name", "orificeType", "offset", "dischargeCoeff", "xsectShape", "geom1"}));
    EXPECT_EQ(requiredKeys(TargetKind::Weir),
              keys({"name", "weirType", "crestHeight", "dischargeCoeff", "geom1", "geom2"}));
    EXPECT_EQ(requiredKeys(TargetKind::Outlet),
              keys({"name", "offset", "ratingType", "coefficient", "expon", "outletCurve"}));

    // Every adapter-backed row names the Attribute Table column that gives its editor.
    for (TargetKind k : ImportTargetRegistry::allKinds())
        for (const TargetAttribute &ta : ImportTargetRegistry::attributesFor(k))
            if (!ta.adapterProperty.isEmpty() && !ta.key.startsWith(QLatin1String("heat.")))
                EXPECT_FALSE(ta.setterTag.isEmpty()) << ta.key.toStdString();
}

TEST(ImportTargetRegistry, ConditionalRowsApplyByControllingValue)
{
    const TargetAttribute tidal =
        ImportTargetRegistry::attribute(TargetKind::Outfall, QStringLiteral("outfallTidalCurve"));
    EXPECT_EQ(tidal.refKind, kRefTidalCurve);
    EXPECT_TRUE(ImportTargetRegistry::applies(tidal, {{QStringLiteral("outfallType"), 3}}));
    EXPECT_FALSE(ImportTargetRegistry::applies(tidal, {{QStringLiteral("outfallType"), 0}}));
    // No controlling value (an Update that leaves the type alone): the engine decides.
    EXPECT_TRUE(ImportTargetRegistry::applies(tidal, {}));

    const TargetAttribute geom3 =
        ImportTargetRegistry::attribute(TargetKind::Conduit, QStringLiteral("geom3"));
    EXPECT_TRUE(ImportTargetRegistry::applies(geom3, {{QStringLiteral("xsectShape"), 4}}));
    EXPECT_FALSE(ImportTargetRegistry::applies(geom3, {{QStringLiteral("xsectShape"), 0}}));
}

TEST(ImportTargetRegistry, KindClassificationAndEngineCodes)
{
    EXPECT_TRUE(ImportTargetRegistry::isNodeKind(TargetKind::Junction));
    EXPECT_FALSE(ImportTargetRegistry::isNodeKind(TargetKind::RainGage));
    EXPECT_TRUE(ImportTargetRegistry::isPointKind(TargetKind::RainGage));
    EXPECT_TRUE(ImportTargetRegistry::isLinkKind(TargetKind::Outlet));

    EXPECT_EQ(ImportTargetRegistry::swmmNodeType(TargetKind::Divider), 3);
    EXPECT_EQ(ImportTargetRegistry::swmmNodeType(TargetKind::Conduit), -1);
    EXPECT_EQ(ImportTargetRegistry::swmmLinkType(TargetKind::Weir), 3);
    EXPECT_EQ(ImportTargetRegistry::swmmLinkType(TargetKind::Junction), -1);
}

TEST(ImportTargetRegistry, LinkKindsCarryEndpointRows)
{
    const auto attrs = ImportTargetRegistry::attributesFor(TargetKind::Conduit);
    bool from = false, to = false;
    for (const auto &a : attrs) {
        if (a.key == QLatin1String("fromNode"))
            from = true;
        if (a.key == QLatin1String("toNode"))
            to = true;
        // Endpoint keys are ctor-consumed → no adapter property.
        if (a.key == QLatin1String("fromNode") || a.key == QLatin1String("toNode"))
            EXPECT_TRUE(a.adapterProperty.isEmpty());
    }
    EXPECT_TRUE(from);
    EXPECT_TRUE(to);
}

// ===========================================================================
// Polyline length (shared with SWMMModelLayer auto-length)
// ===========================================================================

TEST(PolylineMeasure, PlanarProjectedAndGeographic)
{
    using namespace openswmmvis::geometry;
    const QVector<QPointF> l = {QPointF(0, 0), QPointF(3, 4), QPointF(3, 10)}; // 5 + 6

    LengthFrame metersSi; // projected in meters, SI model
    metersSi.si = true;
    EXPECT_DOUBLE_EQ(polylineLengthModelUnits(l, metersSi), 11.0);

    LengthFrame feetUs; // projected in US feet, US model → feet back out
    feetUs.toMeters = openswmmvis::core::units::kFtToM;
    EXPECT_NEAR(polylineLengthModelUnits(l, feetUs), 11.0, 1e-12);

    LengthFrame geo; // one degree of longitude on the equator, WGS-84 sphere
    geo.geographic = true;
    geo.si = true;
    EXPECT_NEAR(polylineLengthMeters({QPointF(0, 0), QPointF(1, 0)}, geo),
                6378137.0 * M_PI / 180.0, 1e-6);

    EXPECT_EQ(polylineLengthModelUnits({QPointF(1, 1)}, metersSi), 0.0);
}

// ===========================================================================
// Mapping JSON round-trip
// ===========================================================================

TEST(ImportMapping, JsonRoundTripsLosslessly)
{
    ImportMapping m = baseMapping(TargetKind::Conduit);
    m.ensureBinding(QStringLiteral("roughness")).sourceField = QStringLiteral("N_VALUE");
    m.ensureBinding(QStringLiteral("barrels")).defaultValue = 2;
    m.endpointsFromFields = true;
    m.endpointsSnap = false;
    m.snapToleranceMapUnits = 3.5;
    m.autoCreateJunctions = true;
    m.autoNodePrefix = QStringLiteral("N_");
    m.conflict = ImportMapping::Conflict::Update;
    m.updateAttributes = false;
    m.updateGeometry = true;
    m.selectedFeaturesOnly = true;

    const auto back = ImportMapping::fromJson(m.toJson());
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->kind, TargetKind::Conduit);
    EXPECT_EQ(back->binding(QStringLiteral("name"))->sourceField, QStringLiteral("ID"));
    EXPECT_EQ(back->binding(QStringLiteral("roughness"))->sourceField, QStringLiteral("N_VALUE"));
    EXPECT_EQ(back->binding(QStringLiteral("barrels"))->defaultValue.toInt(), 2);
    EXPECT_TRUE(back->endpointsFromFields);
    EXPECT_FALSE(back->endpointsSnap);
    EXPECT_DOUBLE_EQ(back->snapToleranceMapUnits, 3.5);
    EXPECT_TRUE(back->autoCreateJunctions);
    EXPECT_EQ(back->autoNodePrefix, QStringLiteral("N_"));
    EXPECT_EQ(back->conflict, ImportMapping::Conflict::Update);
    EXPECT_FALSE(back->updateAttributes);
    EXPECT_TRUE(back->updateGeometry);
    EXPECT_TRUE(back->selectedFeaturesOnly);
}

TEST(ImportMapping, DeriveFlagRoundTripsAndVersion1PresetsDeriveUnboundRows)
{
    ImportMapping m = baseMapping(TargetKind::Conduit);
    m.ensureBinding(QStringLiteral("length")).derive = true;
    m.ensureBinding(QStringLiteral("offsetUp")).derive = false;
    const QJsonObject j = m.toJson();
    EXPECT_EQ(j.value(QStringLiteral("version")).toInt(), 2);
    const auto back = ImportMapping::fromJson(j);
    ASSERT_TRUE(back.has_value());
    EXPECT_TRUE(back->binding(QStringLiteral("length"))->derive);
    EXPECT_FALSE(back->binding(QStringLiteral("offsetUp"))->derive);

    // A version 1 preset: a field for length, a default for offsetUp, nothing for offsetDn.
    const QJsonObject v1 = QJsonDocument::fromJson(R"({"version": 1, "kind": 5, "bindings": [
        {"target": "name", "field": "ID"},
        {"target": "length", "field": "LEN"},
        {"target": "offsetUp", "default": 0.5}]})")
                               .object();
    const auto old = ImportMapping::fromJson(v1);
    ASSERT_TRUE(old.has_value());
    EXPECT_FALSE(old->binding(QStringLiteral("length"))->derive);
    EXPECT_FALSE(old->binding(QStringLiteral("offsetUp"))->derive);
    ASSERT_NE(old->binding(QStringLiteral("offsetDn")), nullptr);
    EXPECT_TRUE(old->binding(QStringLiteral("offsetDn"))->derive);
    EXPECT_EQ(old->binding(QStringLiteral("roughness")), nullptr); // not derivable
}

TEST(ImportMapping, FromJsonRejectsGarbage)
{
    QString err;
    EXPECT_FALSE(ImportMapping::fromJson(QJsonObject(), &err).has_value());
    EXPECT_FALSE(err.isEmpty());
}

// ===========================================================================
// coerceValue
// ===========================================================================

TEST(CoerceValue, NumbersAndNumericStrings)
{
    const TargetAttribute d =
        ImportTargetRegistry::attribute(TargetKind::Junction, QStringLiteral("invertElev"));
    bool ok = false;
    EXPECT_DOUBLE_EQ(coerceValue(12.5, d, &ok).toDouble(), 12.5);
    EXPECT_TRUE(ok);
    EXPECT_DOUBLE_EQ(coerceValue(QStringLiteral("101.25"), d, &ok).toDouble(), 101.25);
    EXPECT_TRUE(ok);
    coerceValue(QStringLiteral("not-a-number"), d, &ok);
    EXPECT_FALSE(ok);
}

TEST(CoerceValue, EnumAcceptsCodeAndLabel)
{
    const TargetAttribute t =
        ImportTargetRegistry::attribute(TargetKind::Outfall, QStringLiteral("outfallType"));
    ASSERT_FALSE(t.enumChoices.isEmpty());
    bool ok = false;
    EXPECT_EQ(coerceValue(QStringLiteral("fixed"), t, &ok).toInt(), 2);
    EXPECT_TRUE(ok);
    EXPECT_EQ(coerceValue(4, t, &ok).toInt(), 4); // TIMESERIES
    EXPECT_TRUE(ok);
    coerceValue(QStringLiteral("BOGUS"), t, &ok);
    EXPECT_FALSE(ok);
    coerceValue(99, t, &ok); // out-of-range code
    EXPECT_FALSE(ok);
}

TEST(CoerceValue, NullMeansNotProvided)
{
    const TargetAttribute d =
        ImportTargetRegistry::attribute(TargetKind::Junction, QStringLiteral("maxDepth"));
    bool ok = false;
    const QVariant v = coerceValue(QVariant(), d, &ok);
    EXPECT_TRUE(ok);
    EXPECT_FALSE(v.isValid());
}

// ===========================================================================
// buildImportPlan — points
// ===========================================================================

TEST(BuildImportPlan, CreatesPointNodesWithMappedAttributes)
{
    ImportMapping m = baseMapping(TargetKind::Junction);
    m.ensureBinding(QStringLiteral("invertElev")).sourceField = QStringLiteral("INV");

    ModelSnapshot snap;
    const QVector<SourceFeature> feats = {
        pointFeat(1, QStringLiteral("J1"), 10.0, 20.0, {{QStringLiteral("INV"), 100.5}}),
        pointFeat(2, QStringLiteral("J2"), 30.0, 40.0,
                  {{QStringLiteral("INV"), QStringLiteral("88.25")}}),
    };

    const ImportPlan plan = buildImportPlan(m, snap, feats);
    ASSERT_EQ(plan.items.size(), 2);
    EXPECT_EQ(plan.createCount, 2);
    EXPECT_EQ(plan.errorCount, 0);
    EXPECT_EQ(plan.items[0].action, PlannedItem::Action::Create);
    EXPECT_DOUBLE_EQ(plan.items[0].x, 10.0);
    EXPECT_DOUBLE_EQ(plan.items[0].attributeValues.value(QStringLiteral("invertElev")).toDouble(),
                     100.5);
    EXPECT_DOUBLE_EQ(plan.items[1].attributeValues.value(QStringLiteral("invertElev")).toDouble(),
                     88.25);
}

TEST(BuildImportPlan, DuplicateAndEmptyIdsBecomeErrors)
{
    const ImportMapping m = baseMapping(TargetKind::Junction);
    ModelSnapshot snap;
    const ImportPlan plan =
        buildImportPlan(m, snap,
                        {
                            pointFeat(1, QStringLiteral("A"), 0, 0),
                            pointFeat(2, QStringLiteral("A"), 1, 1), // duplicate
                            pointFeat(3, QString(), 2, 2),           // empty id
                        });
    EXPECT_EQ(plan.createCount, 1);
    EXPECT_EQ(plan.errorCount, 2);
}

TEST(BuildImportPlan, ConflictSkipAndUpdateSplit)
{
    ImportMapping m = baseMapping(TargetKind::Junction);
    m.ensureBinding(QStringLiteral("maxDepth")).sourceField = QStringLiteral("DEPTH");

    ModelSnapshot snap;
    snap.nodes.insert(QStringLiteral("EXISTING"), QPointF(5, 5));
    snap.nodeTypes.insert(QStringLiteral("EXISTING"), 0); // Junction

    const QVector<SourceFeature> feats = {
        pointFeat(1, QStringLiteral("EXISTING"), 5, 5, {{QStringLiteral("DEPTH"), 3.0}}),
        pointFeat(2, QStringLiteral("NEW"), 9, 9, {{QStringLiteral("DEPTH"), 4.0}}),
    };

    // Skip policy.
    m.conflict = ImportMapping::Conflict::Skip;
    ImportPlan plan = buildImportPlan(m, snap, feats);
    EXPECT_EQ(plan.skipCount, 1);
    EXPECT_EQ(plan.createCount, 1);

    // Update policy.
    m.conflict = ImportMapping::Conflict::Update;
    plan = buildImportPlan(m, snap, feats);
    EXPECT_EQ(plan.updateCount, 1);
    EXPECT_EQ(plan.createCount, 1);
    EXPECT_EQ(plan.items[0].action, PlannedItem::Action::Update);
    EXPECT_TRUE(plan.items[0].attributeValues.contains(QStringLiteral("maxDepth")));
}

TEST(BuildImportPlan, TypeMismatchKeepsOnlyCommonAttributes)
{
    // Incoming Outfall matches an existing Junction.
    ImportMapping m = baseMapping(TargetKind::Outfall);
    m.conflict = ImportMapping::Conflict::Update;
    m.ensureBinding(QStringLiteral("invertElev")).sourceField = QStringLiteral("INV");
    m.ensureBinding(QStringLiteral("outfallType")).defaultValue = QStringLiteral("FREE");

    ModelSnapshot snap;
    snap.nodes.insert(QStringLiteral("N1"), QPointF(0, 0));
    snap.nodeTypes.insert(QStringLiteral("N1"), 0); // Junction ≠ Outfall

    const ImportPlan plan = buildImportPlan(
        m, snap,
        {
            pointFeat(1, QStringLiteral("N1"), 0, 0, {{QStringLiteral("INV"), 42.0}}),
        });
    ASSERT_EQ(plan.items.size(), 1);
    EXPECT_EQ(plan.items[0].action, PlannedItem::Action::Update);
    EXPECT_TRUE(
        plan.items[0].attributeValues.contains(QStringLiteral("invertElev"))); // common → kept
    EXPECT_FALSE(plan.items[0].attributeValues.contains(
        QStringLiteral("outfallType"))); // specific → dropped
}

TEST(BuildImportPlan, UpdateGeometryDetection)
{
    ImportMapping m = baseMapping(TargetKind::Junction);
    m.conflict = ImportMapping::Conflict::Update;
    m.updateGeometry = true;
    m.updateAttributes = false;

    ModelSnapshot snap;
    snap.nodes.insert(QStringLiteral("N1"), QPointF(0, 0));
    snap.nodeTypes.insert(QStringLiteral("N1"), 0);
    snap.nodes.insert(QStringLiteral("N2"), QPointF(7, 7));
    snap.nodeTypes.insert(QStringLiteral("N2"), 0);

    const ImportPlan plan =
        buildImportPlan(m, snap,
                        {
                            pointFeat(1, QStringLiteral("N1"), 100, 200), // moved
                            pointFeat(2, QStringLiteral("N2"), 7, 7),     // unchanged
                        });
    EXPECT_EQ(plan.items[0].action, PlannedItem::Action::Update);
    EXPECT_TRUE(plan.items[0].geometryDiffers);
    // Nothing to do for the unchanged one → downgraded to Skip.
    EXPECT_EQ(plan.items[1].action, PlannedItem::Action::Skip);
}

// ===========================================================================
// buildImportPlan — links & endpoint resolution
// ===========================================================================

TEST(BuildImportPlan, EndpointFieldsStrategy)
{
    ImportMapping m = baseMapping(TargetKind::Conduit);
    m.endpointsFromFields = true;
    m.endpointsSnap = false;
    m.autoCreateJunctions = false;
    m.ensureBinding(QStringLiteral("fromNode")).sourceField = QStringLiteral("US");
    m.ensureBinding(QStringLiteral("toNode")).sourceField = QStringLiteral("DS");

    ModelSnapshot snap;
    snap.nodes.insert(QStringLiteral("A"), QPointF(0, 0));
    snap.nodeTypes.insert(QStringLiteral("A"), 0);
    snap.nodes.insert(QStringLiteral("B"), QPointF(10, 0));
    snap.nodeTypes.insert(QStringLiteral("B"), 0);

    const ImportPlan plan = buildImportPlan(
        m, snap,
        {
            lineFeat(1, QStringLiteral("C1"), {QPointF(0, 0), QPointF(5, 1), QPointF(10, 0)},
                     {{QStringLiteral("US"), QStringLiteral("A")},
                      {QStringLiteral("DS"), QStringLiteral("B")}}),
            lineFeat(2, QStringLiteral("C2"), {QPointF(0, 0), QPointF(10, 0)},
                     {{QStringLiteral("US"), QStringLiteral("MISSING")},
                      {QStringLiteral("DS"), QStringLiteral("B")}}),
        });
    ASSERT_EQ(plan.items.size(), 2);
    EXPECT_EQ(plan.items[0].action, PlannedItem::Action::Create);
    EXPECT_EQ(plan.items[0].fromNode, QStringLiteral("A"));
    EXPECT_EQ(plan.items[0].toNode, QStringLiteral("B"));
    ASSERT_EQ(plan.items[0].interiorVertices.size(), 1);
    EXPECT_DOUBLE_EQ(plan.items[0].interiorVertices[0].x(), 5.0);
    // Unknown column node with no fallback strategy → error.
    EXPECT_EQ(plan.items[1].action, PlannedItem::Action::Error);
}

TEST(BuildImportPlan, EndpointSnapStrategyHonorsTolerance)
{
    ImportMapping m = baseMapping(TargetKind::Conduit);
    m.endpointsFromFields = false;
    m.endpointsSnap = true;
    m.snapToleranceMapUnits = 0.5;
    m.autoCreateJunctions = false;

    ModelSnapshot snap;
    snap.nodes.insert(QStringLiteral("A"), QPointF(0, 0));
    snap.nodeTypes.insert(QStringLiteral("A"), 0);
    snap.nodes.insert(QStringLiteral("B"), QPointF(10, 0));
    snap.nodeTypes.insert(QStringLiteral("B"), 0);

    const ImportPlan plan = buildImportPlan(
        m, snap,
        {
            // Endpoints within 0.5 of A and B → snaps.
            lineFeat(1, QStringLiteral("OK"), {QPointF(0.2, 0.1), QPointF(10.1, -0.2)}),
            // Downstream end 2 units away → unresolved.
            lineFeat(2, QStringLiteral("FAR"), {QPointF(0.0, 0.0), QPointF(12.0, 0.0)}),
        });
    EXPECT_EQ(plan.items[0].action, PlannedItem::Action::Create);
    EXPECT_EQ(plan.items[0].fromNode, QStringLiteral("A"));
    EXPECT_EQ(plan.items[0].toNode, QStringLiteral("B"));
    EXPECT_EQ(plan.items[1].action, PlannedItem::Action::Error);
}

TEST(BuildImportPlan, EndpointAutoCreateStrategy)
{
    ImportMapping m = baseMapping(TargetKind::Conduit);
    m.endpointsFromFields = false;
    m.endpointsSnap = true;
    m.snapToleranceMapUnits = 0.5;
    m.autoCreateJunctions = true;
    m.autoNodePrefix = QStringLiteral("AJ_");

    ModelSnapshot snap;
    snap.nodes.insert(QStringLiteral("A"), QPointF(0, 0));
    snap.nodeTypes.insert(QStringLiteral("A"), 0);

    const ImportPlan plan =
        buildImportPlan(m, snap,
                        {
                            lineFeat(1, QStringLiteral("C1"), {QPointF(0, 0), QPointF(50, 50)}),
                            // Second feature's upstream end coincides with the first's
                            // auto-created node → snaps to it instead of creating another.
                            lineFeat(2, QStringLiteral("C2"), {QPointF(50, 50), QPointF(80, 80)}),
                        });
    ASSERT_EQ(plan.items.size(), 2);
    EXPECT_EQ(plan.items[0].action, PlannedItem::Action::Create);
    ASSERT_EQ(plan.items[0].autoNodeNames.size(), 1);
    EXPECT_TRUE(plan.items[0].autoNodeNames[0].startsWith(QStringLiteral("AJ_")));
    EXPECT_EQ(plan.items[0].toNode, plan.items[0].autoNodeNames[0]);

    EXPECT_EQ(plan.items[1].action, PlannedItem::Action::Create);
    EXPECT_EQ(plan.items[1].fromNode, plan.items[0].autoNodeNames[0]);
    ASSERT_EQ(plan.items[1].autoNodeNames.size(), 1); // only downstream new
}

TEST(BuildImportPlan, EndpointSnapMatchesBruteForceNearest)
{
    // Nodes on an integer lattice, endpoints at eighth-unit offsets: every coordinate and every
    // squared distance is exact in binary, so the expected nearest node is unambiguous and ties
    // (equal distances) are real ties, resolved by the smaller name.
    ImportMapping m = baseMapping(TargetKind::Conduit);
    m.endpointsFromFields = false;
    m.endpointsSnap = true;
    m.snapToleranceMapUnits = 0.75;
    m.autoCreateJunctions = false;

    ModelSnapshot snap;
    QVector<QPair<QString, QPointF>> nodes;
    for (int x = 0; x < 12; ++x)
        for (int y = 0; y < 12; ++y) {
            const QString name = QStringLiteral("N%1_%2").arg(x).arg(y);
            nodes.append({name, QPointF(x, y)});
            snap.nodes.insert(name, QPointF(x, y));
            snap.nodeTypes.insert(name, 0);
        }

    const auto bruteForce = [&](const QPointF &p) {
        const double tol2 = m.snapToleranceMapUnits * m.snapToleranceMapUnits;
        QString best;
        double bestD2 = std::numeric_limits<double>::max();
        for (const auto &[name, q] : nodes) {
            const double dx = q.x() - p.x(), dy = q.y() - p.y();
            const double d2 = dx * dx + dy * dy;
            if (d2 < bestD2 || (d2 == bestD2 && name < best)) {
                bestD2 = d2;
                best = name;
            }
        }
        return bestD2 <= tol2 ? best : QString();
    };

    // Deterministic eighth-unit endpoints from a small LCG (integer arithmetic only).
    quint32 state = 12345u;
    const auto next = [&state](int range) {
        state = state * 1103515245u + 12345u;
        return int((state >> 16) % quint32(range));
    };
    QVector<SourceFeature> features;
    for (int i = 0; i < 400; ++i) {
        const QPointF a(next(12 * 8) / 8.0, next(12 * 8) / 8.0);
        const QPointF b(next(12 * 8) / 8.0, next(12 * 8) / 8.0);
        features.append(lineFeat(i, QStringLiteral("L%1").arg(i), {a, b}));
    }

    const ImportPlan plan = buildImportPlan(m, snap, features);
    ASSERT_EQ(plan.items.size(), features.size());
    int resolved = 0;
    for (int i = 0; i < features.size(); ++i) {
        const QString from = bruteForce(features[i].points.first());
        const QString to = bruteForce(features[i].points.last());
        const PlannedItem &it = plan.items[i];
        if (from.isEmpty() || to.isEmpty() || from == to) {
            EXPECT_EQ(it.action, PlannedItem::Action::Error) << i;
            continue;
        }
        ASSERT_EQ(it.action, PlannedItem::Action::Create) << i;
        EXPECT_EQ(it.fromNode, from) << i;
        EXPECT_EQ(it.toNode, to) << i;
        ++resolved;
    }
    EXPECT_GT(resolved, 50); // the fixture exercises real snaps, not only misses
}

TEST(BuildImportPlan, SelfLoopAndShortLinesAreErrors)
{
    ImportMapping m = baseMapping(TargetKind::Conduit);
    m.endpointsSnap = true;
    m.snapToleranceMapUnits = 5.0;

    ModelSnapshot snap;
    snap.nodes.insert(QStringLiteral("A"), QPointF(0, 0));
    snap.nodeTypes.insert(QStringLiteral("A"), 0);

    SourceFeature bad = lineFeat(2, QStringLiteral("SHORT"), {QPointF(1, 1)}); // 1 vertex

    const ImportPlan plan = buildImportPlan(
        m, snap,
        {
            // Both ends within tolerance of the SAME node → self loop.
            lineFeat(1, QStringLiteral("LOOP"), {QPointF(0.5, 0.0), QPointF(0.0, 0.5)}),
            bad,
        });
    EXPECT_EQ(plan.items[0].action, PlannedItem::Action::Error);
    EXPECT_EQ(plan.items[1].action, PlannedItem::Action::Error);
    EXPECT_EQ(plan.errorCount, 2);
}

// ===========================================================================
// buildImportPlan — required, derived and default values
// ===========================================================================

TEST(BuildImportPlan, DerivedConduitLengthFollowsTheDrawnPolyline)
{
    ImportMapping m = baseMapping(TargetKind::Conduit);
    m.ensureBinding(QStringLiteral("length")).derive = true;
    m.endpointsSnap = true;
    m.snapToleranceMapUnits = 1.0;

    ModelSnapshot snap;
    snap.nodes.insert(QStringLiteral("A"), QPointF(0, 0));
    snap.nodes.insert(QStringLiteral("B"), QPointF(30, 40));
    snap.nodeTypes.insert(QStringLiteral("A"), 0);
    snap.nodeTypes.insert(QStringLiteral("B"), 0);
    snap.lengthFrame.si = true; // projected meters, SI model

    // The feature ends 0.5 off the nodes; the link is drawn node to node: 40 + 30.
    const QVector<SourceFeature> feats = {
        lineFeat(1, QStringLiteral("C1"),
                 {QPointF(0.5, 0), QPointF(0, 40), QPointF(30, 40.5)})};
    ImportPlan plan = buildImportPlan(m, snap, feats);
    ASSERT_EQ(plan.items[0].action, PlannedItem::Action::Create);
    EXPECT_DOUBLE_EQ(plan.items[0].attributeValues.value(QStringLiteral("length")).toDouble(),
                     70.0);

    snap.lengthFrame.si = false; // the same meters reported in feet
    plan = buildImportPlan(m, snap, feats);
    EXPECT_NEAR(plan.items[0].attributeValues.value(QStringLiteral("length")).toDouble(),
                70.0 / 0.3048, 1e-9);

    // A mapped cell wins over the derived value; a blank cell falls back to it.
    m.ensureBinding(QStringLiteral("length")).sourceField = QStringLiteral("LEN");
    plan = buildImportPlan(
        m, snap,
        {lineFeat(1, QStringLiteral("C1"), {QPointF(0, 0), QPointF(30, 40)},
                  {{QStringLiteral("LEN"), 123.0}}),
         lineFeat(2, QStringLiteral("C2"), {QPointF(0, 0), QPointF(30, 40)},
                  {{QStringLiteral("LEN"), QVariant()}})});
    EXPECT_DOUBLE_EQ(plan.items[0].attributeValues.value(QStringLiteral("length")).toDouble(),
                     123.0);
    EXPECT_NEAR(plan.items[1].attributeValues.value(QStringLiteral("length")).toDouble(),
                50.0 / 0.3048, 1e-9);
}

TEST(BuildImportPlan, DefaultsApplyToCreatesOnly)
{
    ImportMapping m = baseMapping(TargetKind::Junction);
    m.ensureBinding(QStringLiteral("maxDepth")).defaultValue = 5.0;
    m.ensureBinding(QStringLiteral("initialDepth")).sourceField = QStringLiteral("Y0");
    m.conflict = ImportMapping::Conflict::Update;

    ModelSnapshot snap;
    snap.nodes.insert(QStringLiteral("OLD"), QPointF(0, 0));
    snap.nodeTypes.insert(QStringLiteral("OLD"), 0);

    const ImportPlan plan =
        buildImportPlan(m, snap,
                        {pointFeat(1, QStringLiteral("NEW"), 1, 1, {{QStringLiteral("Y0"), 0.5}}),
                         pointFeat(2, QStringLiteral("OLD"), 0, 0, {{QStringLiteral("Y0"), 0.7}})});
    ASSERT_EQ(plan.items[0].action, PlannedItem::Action::Create);
    EXPECT_DOUBLE_EQ(plan.items[0].attributeValues.value(QStringLiteral("maxDepth")).toDouble(),
                     5.0);
    EXPECT_DOUBLE_EQ(plan.items[0].attributeValues.value(QStringLiteral("invertElev")).toDouble(),
                     1.0);
    // The update writes the mapped column only: the defaults would overwrite the model.
    ASSERT_EQ(plan.items[1].action, PlannedItem::Action::Update);
    EXPECT_EQ(plan.items[1].attributeValues.keys(), QStringList{QStringLiteral("initialDepth")});
}

TEST(BuildImportPlan, RequiredRowWithoutValueIsAnErrorOnCreate)
{
    ImportMapping m = baseMapping(TargetKind::Conduit);
    m.ensureBinding(QStringLiteral("roughness")).defaultValue = QVariant();
    m.endpointsSnap = false;
    m.autoCreateJunctions = true;

    const ImportPlan plan = buildImportPlan(
        m, ModelSnapshot(), {lineFeat(1, QStringLiteral("C1"), {QPointF(0, 0), QPointF(5, 0)})});
    ASSERT_EQ(plan.items[0].action, PlannedItem::Action::Error);
    EXPECT_TRUE(plan.items[0].messages.join(QLatin1Char(' ')).contains(QStringLiteral("Roughness")));
    EXPECT_TRUE(plan.items[0].autoNodeNames.isEmpty()); // no junction planned for a failed row
}

TEST(BuildImportPlan, ConditionalRowsFollowTheTypeOfEachObject)
{
    ImportMapping m = baseMapping(TargetKind::Outfall);
    m.ensureBinding(QStringLiteral("outfallType")).sourceField = QStringLiteral("TYPE");
    m.ensureBinding(QStringLiteral("outfallStage")).defaultValue = 12.0;
    m.ensureBinding(QStringLiteral("outfallTidalCurve")).sourceField = QStringLiteral("TIDE");

    ModelSnapshot snap;
    snap.refNames.insert(kRefTidalCurve, {QStringLiteral("TIDE1")});

    const ImportPlan plan = buildImportPlan(
        m, snap,
        {pointFeat(1, QStringLiteral("O_FIXED"), 0, 0, {{QStringLiteral("TYPE"), "FIXED"}}),
         pointFeat(2, QStringLiteral("O_FREE"), 1, 0, {{QStringLiteral("TYPE"), "FREE"}}),
         pointFeat(3, QStringLiteral("O_TIDAL"), 2, 0,
                   {{QStringLiteral("TYPE"), "TIDAL"}, {QStringLiteral("TIDE"), "TIDE1"}}),
         pointFeat(4, QStringLiteral("O_NOCURVE"), 3, 0, {{QStringLiteral("TYPE"), "TIDAL"}}),
         pointFeat(5, QStringLiteral("O_BADCURVE"), 4, 0,
                   {{QStringLiteral("TYPE"), "TIDAL"}, {QStringLiteral("TIDE"), "NOPE"}})});

    const auto &fixed = plan.items[0].attributeValues;
    EXPECT_DOUBLE_EQ(fixed.value(QStringLiteral("outfallStage")).toDouble(), 12.0);
    // The stage would turn a FREE outfall FIXED: it is not written there.
    EXPECT_FALSE(plan.items[1].attributeValues.contains(QStringLiteral("outfallStage")));
    EXPECT_EQ(plan.items[2].attributeValues.value(QStringLiteral("outfallTidalCurve")).toString(),
              QStringLiteral("TIDE1"));
    // A missing curve only warns (the property grid can assign one later)…
    EXPECT_EQ(plan.items[3].action, PlannedItem::Action::Create);
    EXPECT_TRUE(
        plan.items[3].messages.join(QLatin1Char(' ')).contains(QStringLiteral("Tidal Curve")));
    // …but a name that is not a tidal curve of the project is an error.
    EXPECT_EQ(plan.items[4].action, PlannedItem::Action::Error);
}

TEST(BuildImportPlan, IdealPumpNeedsNoCurve)
{
    ImportMapping m = baseMapping(TargetKind::Pump);
    m.endpointsSnap = false;
    m.autoCreateJunctions = true;
    m.ensureBinding(QStringLiteral("pumpCurve")).defaultValue = QStringLiteral("*");

    const ImportPlan plan = buildImportPlan(
        m, ModelSnapshot(), {lineFeat(1, QStringLiteral("P1"), {QPointF(0, 0), QPointF(5, 0)})});
    ASSERT_EQ(plan.items[0].action, PlannedItem::Action::Create);
    EXPECT_EQ(plan.items[0].attributeValues.value(QStringLiteral("pumpCurve")).toString(),
              QStringLiteral("*"));
    EXPECT_TRUE(plan.items[0].messages.filter(QStringLiteral("Pump Curve")).isEmpty());
}

// ===========================================================================
// applyTerrainDerivations
// ===========================================================================

TEST(TerrainDerivations, NodeInvertAndMaxDepthWithNodataFallback)
{
    ImportMapping m = baseMapping(TargetKind::Junction);
    m.ensureBinding(QStringLiteral("invertElev")).derive = true;
    m.ensureBinding(QStringLiteral("maxDepth")).derive = true;
    m.ensureBinding(QStringLiteral("maxDepth")).defaultValue = 4.0;

    const ModelSnapshot snap;
    ImportPlan plan = buildImportPlan(m, snap,
                                      {pointFeat(1, QStringLiteral("ON"), 10, 0),
                                       pointFeat(2, QStringLiteral("OFF"), 99, 0)});
    ASSERT_EQ(plan.createCount, 2);
    EXPECT_EQ(plan.items[0].terrainKeys,
              (QStringList{QStringLiteral("invertElev"), QStringLiteral("maxDepth")}));

    // Terrain z = 50 + x, in feet over a meter model (factor 0.3048); nodata past x = 50.
    const TerrainSampler sample = [](const QPointF &p) -> std::optional<double> {
        if (p.x() > 50)
            return std::nullopt;
        return 50.0 + p.x();
    };
    TerrainParams params;
    params.vertFactor = 0.3048;
    params.nodeOffset = -2.0;
    params.terrainName = QStringLiteral("DEM");
    applyTerrainDerivations(plan, TargetKind::Junction, snap, sample, params);

    const double ground = 60.0 * 0.3048;
    EXPECT_DOUBLE_EQ(plan.items[0].attributeValues.value(QStringLiteral("invertElev")).toDouble(),
                     ground - 2.0);
    EXPECT_DOUBLE_EQ(plan.items[0].attributeValues.value(QStringLiteral("maxDepth")).toDouble(),
                     2.0);
    // Off the raster: the defaults stay, and the item says why.
    EXPECT_DOUBLE_EQ(plan.items[1].attributeValues.value(QStringLiteral("invertElev")).toDouble(),
                     1.0);
    EXPECT_DOUBLE_EQ(plan.items[1].attributeValues.value(QStringLiteral("maxDepth")).toDouble(),
                     4.0);
    EXPECT_EQ(plan.items[1].messages.filter(QStringLiteral("DEM")).size(), 2);

    // Without a terrain every derived row falls back too.
    ImportPlan none = buildImportPlan(m, snap, {pointFeat(1, QStringLiteral("ON"), 10, 0)});
    applyTerrainDerivations(none, TargetKind::Junction, snap, {}, params);
    EXPECT_DOUBLE_EQ(none.items[0].attributeValues.value(QStringLiteral("invertElev")).toDouble(),
                     1.0);
    EXPECT_FALSE(none.items[0].messages.filter(QStringLiteral("no terrain")).isEmpty());
}

TEST(TerrainDerivations, LinkOffsetsAndAutoJunctions)
{
    ImportMapping m = baseMapping(TargetKind::Conduit);
    m.ensureBinding(QStringLiteral("offsetUp")).derive = true;
    m.ensureBinding(QStringLiteral("offsetDn")).derive = true;
    m.endpointsSnap = true;
    m.snapToleranceMapUnits = 1.0;
    m.autoCreateJunctions = true;

    ModelSnapshot snap;
    snap.nodes.insert(QStringLiteral("A"), QPointF(0, 0));
    snap.nodeTypes.insert(QStringLiteral("A"), 0);
    snap.nodeInverts.insert(QStringLiteral("A"), 90.0);

    // From A to a new junction at (20, 0); the terrain is flat at 100.
    ImportPlan plan = buildImportPlan(
        m, snap, {lineFeat(1, QStringLiteral("C1"), {QPointF(0, 0), QPointF(20, 0)})});
    ASSERT_EQ(plan.items[0].action, PlannedItem::Action::Create);
    ASSERT_EQ(plan.items[0].autoNodeNames.size(), 1);

    TerrainParams params;
    params.nodeOffset = -3.0;
    params.linkOffset = -1.0;
    applyTerrainDerivations(plan, TargetKind::Conduit, snap,
                            [](const QPointF &) { return std::optional<double>(100.0); }, params);
    const PlannedItem &it = plan.items[0];
    // Up end: link invert 99 over node A's invert 90.
    EXPECT_DOUBLE_EQ(it.attributeValues.value(QStringLiteral("offsetUp")).toDouble(), 9.0);
    // Down end: the new junction sits at 97 with max depth 3; link invert 99 → offset 2.
    ASSERT_EQ(it.autoNodeInverts.size(), 1);
    EXPECT_DOUBLE_EQ(it.autoNodeInverts[0], 97.0);
    EXPECT_DOUBLE_EQ(it.autoNodeMaxDepths[0], 3.0);
    EXPECT_DOUBLE_EQ(it.attributeValues.value(QStringLiteral("offsetDn")).toDouble(), 2.0);
}

TEST(BuildImportPlan, GageNamespaceIsIndependentOfNodes)
{
    ImportMapping m = baseMapping(TargetKind::RainGage);
    ModelSnapshot snap;
    // A node named G1 exists; a gage named G1 does NOT → gage import
    // of "G1" is a Create, not a conflict.
    snap.nodes.insert(QStringLiteral("G1"), QPointF(0, 0));
    snap.nodeTypes.insert(QStringLiteral("G1"), 0);

    const ImportPlan plan = buildImportPlan(m, snap,
                                            {
                                                pointFeat(1, QStringLiteral("G1"), 3, 3),
                                            });
    EXPECT_EQ(plan.items[0].action, PlannedItem::Action::Create);
}
