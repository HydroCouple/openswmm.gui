/**
 * @file      test_2d_sublayers.cpp
 * @brief     Combined verification for the 2D sublayer classes added in
 *         Slice S5 (RENDERING_OUTPUT_SUBLAYERS_PLAN.md §3 default mix for
 *         SWMM2DResultsLayer).
 *
 *         Single TU because the five classes share an identical structural
 *         contract — splitting into five files would not buy additional
 *         signal. Each class gets a dedicated case for: kind, isDynamic,
 *         JSON round-trip, and legend output shape.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QJsonArray>
#include <QJsonObject>
#include <cmath>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include <qpropertymodel.h>

#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"
#include "render/sublayers/scalarfillsublayer.h"
#include "render/sublayers/velocityvectorsublayer.h"
#include "render/sublayers/watersurfacesublayer.h"

using namespace OpenSWMM::Render;

namespace
{
// QPropertyModel is a class-hierarchy tree: property rows are leaves under a
// class node, with the property name on column 0. Find the leaf row whose
// name column matches, searching recursively.
/**
 *
 * @brief Find the first matching property name in a finite model subtree, depth first.
 * @param m Nonnull borrowed model, stable during GUI-thread traversal.
 * @param parent Root index or valid parent belonging to m.
 * @param name Exact DisplayRole string to match in column zero.
 * @return Matching model index, or invalid index if absent. Does not edit the model;
 * recursion assumes an acyclic finite hierarchy and uses stack proportional to depth.
 *
 */
QModelIndex findPropertyRow(const QAbstractItemModel *m, const QModelIndex &parent,
                            const QString &name)
{
    for (int r = 0; r < m->rowCount(parent); ++r) {
        const QModelIndex idx = m->index(r, 0, parent);
        if (idx.data(Qt::DisplayRole).toString() == name)
            return idx;
        const QModelIndex hit = findPropertyRow(m, idx, name);
        if (hit.isValid())
            return hit;
    }
    return {};
}
} // namespace

class Test2DSublayers : public QObject
{
    Q_OBJECT

private slots:
    /**
     *
     * @brief Require velocity colors to use two actual manual bins despite requested count eight.
     * Checks underflow transparency, endpoint/overflow saturation and class-color override.
     *
     */
    void velocityRangeUsesActualManualClasses()
    {
        VelocityVectorStyle style;
        style.setColorByMagnitude(true);
        auto scheme = style.scheme();
        scheme.setMode(ClassificationScheme::ClassMode::Classified);
        scheme.setUseCustomRange(true);
        scheme.setRangeMin(1);
        scheme.setRangeMax(4);
        scheme.setMethod(BinMethod::Manual);
        scheme.setManualBreaks({2});
        scheme.setClassCount(8);
        style.setScheme(scheme);
        QCOMPARE(style.colorForSpeed(0.9).alpha(), 0);
        QCOMPARE(style.colorForSpeed(1), scheme.colorForClass(0, 2));
        QCOMPARE(style.colorForSpeed(4), scheme.colorForClass(1, 2));
        QCOMPARE(style.colorForSpeed(40), style.colorForSpeed(4));
        scheme.setColorOverride(1, QColor(11, 22, 33, 128));
        style.setScheme(scheme);
        QCOMPARE(style.colorForSpeed(40), QColor(11, 22, 33, 128));
    }
    // MeshFill (static)
    /**
     *
     * @brief Pin mesh-fill FillKind and static classification.
     *
     */
    void meshFill_identity_static();
    /**
     *
     * @brief Round-trip mesh fill RGBA, hillshade strength and disabled elevation ramp.
     *
     */
    void meshFill_json_roundTrip();
    /**
     *
     * @brief Require one mesh-fill legend row linked to its sublayer ID.
     *
     */
    void meshFill_legend_one_row();
    /**
     *
     * @brief Require the default Terrain scheme ramp to name a registered builtin.
     *
     */
    void meshFill_default_names_terrain_ramp();
    /** @brief The pre-catalog JSON key still loads; an unknown key falls back to elevation. */
    void meshFill_legacyJsonKeyLoads();
    /** @brief The display toggles and the embedded band / isoline styles round-trip; a child
     *  edit bumps the row's revision and emits styleChanged once. */
    void meshFill_togglesAndEmbeddedStylesRoundTrip();
    /** @brief A pre-rows style file (no toggles) shows the fill only. */
    void meshFill_legacyJsonWithoutTogglesDrawsFillOnly();
    /** @brief Row display names list the attribute and the displays shown. */
    void displayName_listsShownDisplays();
    /** @brief Category color/label overrides and hidden categories round-trip and resolve. */
    void meshFill_categoryOverridesAndHidden();
    /** @brief Categorical legend rows follow the present categories, labels and hidden set. */
    void meshFill_categoryLegendRows();

    // MeshEdge (static)
    /**
     *
     * @brief Pin mesh-edge LineKind and static classification.
     *
     */
    void meshEdge_identity_static();
    /**
     *
     * @brief Require default classified two-bin Manual scheme with its break equal to slopeBreak.
     *
     */
    void meshEdge_default_scheme_legacy_two_class();
    /**
     *
     * @brief Round-trip mesh edge colors, widths, dash, slope policy/break and customized
     * Quantile scheme.
     *
     */
    void meshEdge_json_roundTrip();
    /**
     *
     * @brief Require old JSON without classification to seed two manual slope classes at the
     * saved break.
     *
     */
    void meshEdge_legacy_json_seedsScheme();

    // D1-a — classification property surfaces as an editable grid leaf
    /**
     *
     * @brief Require the property grid classification leaf to be editable with
     * ClassificationScheme metatype.
     * Constructs a model in the GUI thread; it checks the delegate prerequisite rather
     * than opening the classification editor.
     *
     */
    void meshEdge_classification_isEditableGridLeaf();
    /** @brief Edge color-by / width-by keys round-trip; an empty key keeps the legacy look;
     *  unknown or categorical width keys are dropped. */
    void meshEdge_attributeKeysRoundTrip_legacyLookWhenEmpty();
    /** @brief Vertex color-by / size-by keys round-trip; a pre-rows file loads uniform. */
    void meshNode_attributeKeysRoundTrip();
    /** @brief The attribute block keeps the JSON keys saved fills already carry, on all three
     *  row styles. */
    void attributeStyle_categoryJsonKeysUnchanged();

    // VelocityVector (dynamic)
    /**
     *
     * @brief Pin dynamic VectorGlyphKind and default hidden visibility.
     *
     */
    void velocityVector_identity_dynamic();
    /**
     *
     * @brief Require zero glyph spacing to clamp to one logical pixel.
     *
     */
    void velocityVector_glyph_spacing_floor();
    /**
     *
     * @brief Round-trip pixel-per-m/s glyph scale, head size, color and meter dry-depth cutoff.
     *
     */
    void velocityVector_json_roundTrip();
    /**
     *
     * @brief Require legacy magnitude-ramp fields to seed the saved range, ramp and five classes.
     *
     */
    void velocityVector_legacy_json_seedsScheme();

    // Isoline (dynamic)
    /**
     *
     * @brief Pin dynamic IsolineKind and default hidden visibility.
     *
     */
    void isoline_identity_dynamic();
    /**
     *
     * @brief Require requested zero isolines to clamp to one.
     *
     */
    void isoline_count_floor();
    /**
     *
     * @brief Round-trip isoline attribute, count, logical-pixel width, color, dash and labels.
     *
     */
    void isoline_json_roundTrip();

    // ContourBand (dynamic)
    /**
     *
     * @brief Pin dynamic ContourBandKind and default hidden visibility.
     *
     */
    void contourBand_identity_dynamic();
    /**
     *
     * @brief Require a negative band count to clamp to one.
     *
     */
    void contourBand_count_floor();
    /**
     *
     * @brief Round-trip contour attribute/count, endpoint colors and disabled smoothing.
     *
     */
    void contourBand_json_roundTrip();

    // Direct scalar fills (dynamic)
    /**
     *
     * @brief Pin hidden dynamic cell FillKind, full opacity, nonnull style and display name.
     *
     */
    void cellDepthFill_identity_dynamic();
    /**
     *
     * @brief Pin hidden dynamic smooth ColorRampFillKind, 0.6 opacity, nonnull style and name.
     *
     */
    void smoothDepthFill_identity_dynamic();
    /**
     *
     * @brief Round-trip scalar attribute, classified bands, named/inverted ramp and custom
     * bounds.
     *
     */
    void scalarFill_json_roundTrip();
    /**
     *
     * @brief Require six continuous legend samples to match formatted [10,40] values, colors and
     * 0.4 alpha for both scalar fills.
     *
     */
    void scalarFill_continuous_customRange_matches_values();
    /**
     *
     * @brief Require two manual breaks to produce three actual legend bins with label/color
     * overrides despite requested count eight.
     *
     */
    void scalarFill_manual_legend_uses_actual_edges();
    /**
     *
     * @brief Require absent sample-driven or automatic bounds to yield NaN legend ranges and
     * explicit unavailable-data labels.
     *
     */
    void scalarFill_unavailable_bounds_are_not_invented();
    /**
     *
     * @brief Require reversed custom bounds to yield one Invalid classification legend row with
     * NaN range.
     *
     */
    void scalarFill_invalid_custom_range_is_explicit();

    // Shared
    /**
     *
     * @brief Require exactly one invalidation from a representative style edit in each of six
     * sublayer classes.
     * Checks mesh fill, velocity, isoline, bands and two scalar fills; mesh edge is not
     * part of this particular shared-signal loop.
     *
     */
    void all_sublayers_emit_invalidated_on_style_change();

    // 3D globe viewer P5.7: the water surface row (drawn in 3D only)
    void waterSurface_identity_static();
    void waterSurface_presetsWriteTheColors();
    void waterSurface_json_roundTrip();
    void waterSurface_propertyGridRows();
    // Owner look R37: the water's boundary and its emphasis
    void waterSurface_boundaryDefaultsAndBounds();
};

// ── MeshFill ────────────────────────────────────────────────────────────
void Test2DSublayers::meshFill_identity_static()
{
    MeshFillSublayer s(QStringLiteral("m"));
    QCOMPARE(s.kind(), ISublayer::FillKind);
    QCOMPARE(s.isDynamic(), false); // Load-bearing for animation dispatch
}

void Test2DSublayers::meshFill_json_roundTrip()
{
    MeshFillStyle a;
    a.setFillColor(QColor(123, 45, 67, 200));
    a.setHillshadeStrength(0.7);
    a.setUseElevationRamp(false);
    a.setColorByAttributeKey("tag");
    a.setCategoryPalette(QStringLiteral("Plotly"));
    a.setCategoryColor(1, QColor(1, 2, 3));
    a.setCategoryLabel(1, QStringLiteral("Lawn"));
    a.setCategoryHidden(2, true);
    a.setShowLabels(true);
    a.setLabelDecimals(4);
    a.setLabelFontPt(12);
    a.setLabelColor(QColor(9, 8, 7));
    a.setLabelHalo(false);
    a.setNoDataColor(QColor(4, 5, 6, 7));

    MeshFillStyle b;
    b.fromJson(a.toJson());
    QCOMPARE(b.fillColor(), QColor(123, 45, 67, 200));
    QCOMPARE(b.hillshadeStrength(), 0.7);
    QCOMPARE(b.useElevationRamp(), false);
    QCOMPARE(b.colorByAttributeKey(), QByteArray("tag"));
    QCOMPARE(b.noDataColor(), QColor(4, 5, 6, 7));
    QVERIFY(b.showLabels());
    QCOMPARE(b.labelDecimals(), 4);
    QCOMPARE(b.labelFontPt(), 12);
    QCOMPARE(b.labelColor(), QColor(9, 8, 7));
    QVERIFY(!b.labelHalo());
    QCOMPARE(b.categoryPalette(), QStringLiteral("Plotly"));
    QCOMPARE(b.categoryColorOverride(1), QColor(1, 2, 3));
    QCOMPARE(b.categoryLabel(1, QStringLiteral("x")), QStringLiteral("Lawn"));
    QVERIFY(!b.categoryVisible(2));
    QVERIFY(b.categoryVisible(1));
    // A row is one attribute: the remembered-per-attribute bundles of the single-fill design
    // are gone, so nothing is written under "perAttribute".
    QVERIFY(!a.toJson().contains(QStringLiteral("perAttribute")));
}

void Test2DSublayers::meshFill_legacyJsonKeyLoads()
{
    MeshFillStyle st;
    QJsonObject legacy;
    legacy.insert(QStringLiteral("colorByAttribute"), QStringLiteral("mannings"));
    st.fromJson(legacy);
    QCOMPARE(st.colorByAttributeKey(), QByteArray("mannings"));
    QVERIFY(!st.colorsByElevation());
    QVERIFY(!st.colorsByCategory());

    QJsonObject unknown;
    unknown.insert(QStringLiteral("colorByAttribute"), QStringLiteral("no.such.key"));
    st.fromJson(unknown);
    QCOMPARE(st.colorByAttributeKey(), QByteArray("elevation"));
    QVERIFY(st.colorsByElevation());

    // The elevation default keeps the Terrain ramp; the key alone never swaps the scheme (a row
    // is created for one attribute, and the layer installs that attribute's defaults).
    QCOMPARE(st.scheme().rampName(), QStringLiteral("Terrain"));
    st.setColorByAttributeKey("mannings");
    QCOMPARE(st.scheme().rampName(), QStringLiteral("Terrain"));
    // An empty key is refused: a cell row always colors by something.
    st.setColorByAttributeKey(QByteArray());
    QCOMPARE(st.colorByAttributeKey(), QByteArray("mannings"));
    // The embedded contour styles follow the row's attribute.
    QCOMPARE(st.bandStyle()->attribute(), QStringLiteral("mannings"));
    QCOMPARE(st.isolineStyle()->attribute(), QStringLiteral("mannings"));
}

void Test2DSublayers::meshFill_togglesAndEmbeddedStylesRoundTrip()
{
    MeshFillStyle a;
    QVERIFY(a.fill());
    QVERIFY(!a.filledContours());
    QVERIFY(!a.isolines());
    QVERIFY(a.bandStyle() && a.isolineStyle());
    // The embedded styles contour the row's attribute: bed elevation by default.
    QCOMPARE(a.bandStyle()->attribute(), QStringLiteral("elevation"));
    QCOMPARE(a.isolineStyle()->attribute(), QStringLiteral("elevation"));
    const quint64 rev0 = a.revision();
    a.setFill(false);
    a.setFilledContours(true);
    a.setIsolines(true);
    a.bandStyle()->setBandCount(9);
    a.isolineStyle()->setLineWidthPx(2.5);
    QVERIFY(a.revision() > rev0 + 3); // the two child edits bumped the row's revision too
    QVERIFY(a.anyDisplay());

    MeshFillStyle b;
    b.fromJson(a.toJson());
    QVERIFY(!b.fill());
    QVERIFY(b.filledContours());
    QVERIFY(b.isolines());
    QCOMPARE(b.bandStyle()->bandCount(), 9);
    QCOMPARE(b.isolineStyle()->lineWidthPx(), 2.5);

    // A child edit emits the row's styleChanged exactly once.
    QSignalSpy spy(&b, &SublayerStyle::styleChanged);
    b.isolineStyle()->setLineWidthPx(3.0);
    QCOMPARE(spy.count(), 1);

    // The toggles are editable properties (the style dialog's grid and the rule adapters).
    QVERIFY(b.setProperty("filledContours", false));
    QVERIFY(!b.filledContours());
}

void Test2DSublayers::meshFill_legacyJsonWithoutTogglesDrawsFillOnly()
{
    QJsonObject legacy; // a pre-rows file: colors and attribute only
    legacy.insert(QStringLiteral("fillColor"), QStringLiteral("#ff112233"));
    legacy.insert(QStringLiteral("colorByAttribute"), QStringLiteral("mannings"));
    MeshFillStyle fresh;
    fresh.fromJson(legacy);
    QCOMPARE(fresh.fillColor(), QColor(0x11, 0x22, 0x33));
    QCOMPARE(fresh.colorByAttributeKey(), QByteArray("mannings"));
    QVERIFY(fresh.fill());
    QVERIFY(!fresh.filledContours());
    QVERIFY(!fresh.isolines());
    QCOMPARE(fresh.bandStyle()->attribute(), QStringLiteral("mannings"));
}

void Test2DSublayers::displayName_listsShownDisplays()
{
    MeshFillSublayer s(QStringLiteral("mesh.fill"));
    auto *st = s.fillStyle();
    const QString elevation = OpenSWMM::Render::meshCellAttribute("elevation")->label;
    QCOMPARE(s.displayName(), elevation); // a plain fill keeps the bare attribute label
    st->setIsolines(true);
    QVERIFY(s.displayName().startsWith(elevation));
    QVERIFY(s.displayName().contains(QStringLiteral("contours")));
    QVERIFY(s.displayName().contains(QStringLiteral("fill")));
    st->setFill(false);
    QVERIFY(!s.displayName().contains(QStringLiteral("fill")));
    st->setColorByAttributeKey("mannings");
    QVERIFY(s.displayName().startsWith(OpenSWMM::Render::meshCellAttribute("mannings")->label));
    AttributeLegendInputs in;
    in.depthUnitLabel = QStringLiteral("ft");
    st->setColorByAttributeKey("elevation");
    s.setLegendInputs(in);
    QVERIFY(s.displayName().contains(QStringLiteral("[ft]"))); // length-valued attributes

    MeshEdgeSublayer e(QStringLiteral("mesh.edges"));
    QCOMPARE(e.displayName(), QStringLiteral("Mesh Edges"));
    e.edgeStyle()->setColorByAttributeKey("conveyance");
    QVERIFY(e.displayName().contains(QStringLiteral("Conveyance")));
    e.edgeStyle()->setWidthByAttributeKey("Length");
    QVERIFY(e.displayName().contains(QStringLiteral("width by")));

    MeshNodeSublayer n(QStringLiteral("mesh.vertices"));
    QCOMPARE(n.displayName(), QStringLiteral("Mesh Vertices"));
    n.nodeStyle()->setColorByAttributeKey("tag");
    QVERIFY(n.displayName().contains(QStringLiteral("Tag")));
    n.nodeStyle()->setSizeByAttributeKey("couplingCd");
    QVERIFY(n.displayName().contains(QStringLiteral("size by")));
}

void Test2DSublayers::meshFill_categoryOverridesAndHidden()
{
    MeshFillStyle st;
    st.setColorByAttributeKey("tag");
    const QColor palette0 = st.categoryColorForValue(0);
    const QColor palette1 = st.categoryColorForValue(1);
    QVERIFY(palette0 != palette1);

    st.setCategoryColor(0, QColor(200, 0, 0));
    QCOMPARE(st.categoryColorForValue(0), QColor(200, 0, 0));
    QCOMPARE(st.categoryColorForValue(1), palette1);
    st.setCategoryColor(0, QColor()); // invalid clears the override
    QCOMPARE(st.categoryColorForValue(0), palette0);
    st.setCategoryColor(1, QColor(0, 0, 200));
    st.resetCategoryColors();
    QCOMPARE(st.categoryColorForValue(1), palette1);

    QCOMPARE(st.categoryLabel(3, QStringLiteral("fallback")), QStringLiteral("fallback"));
    st.setCategoryLabel(3, QStringLiteral("Roof"));
    QCOMPARE(st.categoryLabel(3, QStringLiteral("fallback")), QStringLiteral("Roof"));
    st.setCategoryLabel(3, QString());
    QCOMPARE(st.categoryLabel(3, QStringLiteral("fallback")), QStringLiteral("fallback"));

    QSignalSpy spy(&st, &SublayerStyle::styleChanged);
    st.setCategoryHidden(2, true);
    QVERIFY(!st.categoryVisible(2));
    st.setCategoryHidden(2, true); // already hidden: silent
    st.setCategoryHidden(2, false);
    QVERIFY(st.categoryVisible(2));
    QCOMPARE(spy.count(), 2);
}

void Test2DSublayers::meshFill_categoryLegendRows()
{
    MeshFillSublayer s(QStringLiteral("m"));
    auto *st = s.fillStyle();
    st->setColorByAttributeKey("tag");
    AttributeLegendInputs in;
    in.names = {QStringLiteral("LAWN"), QStringLiteral("PAD"), QStringLiteral("ROOF")};
    in.present = {0, 2};
    in.hasData = true;
    s.setLegendInputs(in);
    st->setCategoryLabel(2, QStringLiteral("Rooftops"));

    auto rows = s.legendSymbolItems();
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows[0].label, QStringLiteral("LAWN"));
    QCOMPARE(rows[1].label, QStringLiteral("Rooftops"));
    QCOMPARE(rows[0].sublayerId, QStringLiteral("m"));
    QCOMPARE(rows[0].sortIndex, 0);
    QCOMPARE(rows[1].sortIndex, 2);

    st->setCategoryHidden(0, true);
    rows = s.legendSymbolItems();
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows[0].label, QStringLiteral("Rooftops"));
}

void Test2DSublayers::meshFill_legend_one_row()
{
    MeshFillSublayer s(QStringLiteral("m"));
    QCOMPARE(s.legendSymbolItems().size(), 1);
    QCOMPARE(s.legendSymbolItems().first().sublayerId, QStringLiteral("m"));
}

void Test2DSublayers::meshFill_default_names_terrain_ramp()
{
    // The default mesh-fill scheme names the "Terrain" builtin so the editor's
    // ramp combo and the renderer agree on the default (previously the scheme
    // had an empty ramp name while the renderer hard-coded the palette, so the
    // combo showed blank). It resolves to a real registered builtin.
    MeshFillStyle st;
    QCOMPARE(st.scheme().rampName(), QStringLiteral("Terrain"));
    QVERIFY(RasterColorRamp::builtinNames().contains(st.scheme().rampName()));
}

// ── MeshEdge ────────────────────────────────────────────────────────────
void Test2DSublayers::meshEdge_identity_static()
{
    MeshEdgeSublayer s(QStringLiteral("e"));
    QCOMPARE(s.kind(), ISublayer::LineKind);
    QCOMPARE(s.isDynamic(), false); // edges follow mesh topology, not the clock
}

void Test2DSublayers::meshEdge_default_scheme_legacy_two_class()
{
    // The default scheme reproduces the legacy thin/wide slope split: a 2-class
    // Manual scheme over [0,1] with the single break at slopeBreak. The renderer
    // keeps its dedicated two-tier path while the scheme stays at this default.
    MeshEdgeStyle st;
    const ClassificationScheme &s = st.scheme();
    QCOMPARE(s.mode(), ClassificationScheme::ClassMode::Classified);
    QCOMPARE(s.classCount(), 2);
    QCOMPARE(s.method(), BinMethod::Manual);
    QCOMPARE(s.manualBreaks().size(), 1);
    QCOMPARE(s.manualBreaks().first(), st.slopeBreak());
}

void Test2DSublayers::meshEdge_json_roundTrip()
{
    MeshEdgeStyle a;
    a.setColor(QColor(10, 20, 30, 180));
    a.setLineWidthPx(1.25);
    a.setDashPattern(Qt::DashDotLine);
    a.setUseSlopeDrivenWidth(false);
    a.setSlopeBreak(0.6);
    a.setWideWidthPx(2.5);
    a.setWideColor(QColor(200, 0, 0, 220));
    // Customize the scheme past its legacy seed so the "classification" key path
    // is exercised on round-trip (not just the legacy fallback).
    ClassificationScheme sc = a.scheme();
    sc.setMethod(BinMethod::Quantile);
    sc.setClassCount(4);
    a.setScheme(sc);

    MeshEdgeStyle b;
    b.fromJson(a.toJson());
    QCOMPARE(b.color(), QColor(10, 20, 30, 180));
    QCOMPARE(b.lineWidthPx(), 1.25);
    QCOMPARE(b.dashPattern(), Qt::DashDotLine);
    QCOMPARE(b.useSlopeDrivenWidth(), false);
    QCOMPARE(b.slopeBreak(), 0.6);
    QCOMPARE(b.wideWidthPx(), 2.5);
    QCOMPARE(b.wideColor(), QColor(200, 0, 0, 220));
    QVERIFY(b.scheme() == a.scheme()); // customized scheme survived round-trip
}

void Test2DSublayers::meshEdge_legacy_json_seedsScheme()
{
    // A pre-scheme file (no "classification" key) must reproduce the legacy
    // 2-class slope split via seedSchemeFromLegacy() on load.
    QJsonObject legacy;
    legacy.insert(QStringLiteral("color"), QStringLiteral("#80112233"));
    legacy.insert(QStringLiteral("wideColor"), QStringLiteral("#cc445566"));
    legacy.insert(QStringLiteral("slopeBreak"), 0.42);
    legacy.insert(QStringLiteral("useSlopeDrivenWidth"), true);

    MeshEdgeStyle st;
    st.fromJson(legacy);
    const ClassificationScheme &s = st.scheme();
    QCOMPARE(s.mode(), ClassificationScheme::ClassMode::Classified);
    QCOMPARE(s.classCount(), 2);
    QCOMPARE(s.manualBreaks().size(), 1);
    QCOMPARE(s.manualBreaks().first(), 0.42); // re-seeded from the legacy slopeBreak
}

void Test2DSublayers::meshEdge_classification_isEditableGridLeaf()
{
    // D1-a (the handoff's HIGHEST RISK): the auto-generated property grid must
    // surface the ClassificationScheme-typed Q_PROPERTY as an *editable leaf
    // row* whose value carries the ClassificationScheme metatype. If
    // QPropertyModel hid it or marked it read-only, the delegate's registered
    // ClassificationSchemeCellEditor creator (keyed on that metatype) could
    // never fire and the "Edit…" popup would be unreachable.
    MeshEdgeStyle style;
    QPropertyModel model(&style, nullptr);

    const QModelIndex nameIdx =
        findPropertyRow(&model, QModelIndex(), QStringLiteral("classification"));
    QVERIFY2(nameIdx.isValid(), "QPropertyModel did not surface a 'classification' property row");

    const QModelIndex valueIdx = model.index(nameIdx.row(), 1, nameIdx.parent());
    QVERIFY(valueIdx.isValid());
    QVERIFY2(valueIdx.flags().testFlag(Qt::ItemIsEditable),
             "classification value cell is not editable — the delegate's "
             "ClassificationScheme editor creator can never fire");
    QCOMPARE(valueIdx.data(Qt::EditRole).metaType().id(), qMetaTypeId<ClassificationScheme>());
}

void Test2DSublayers::meshEdge_attributeKeysRoundTrip_legacyLookWhenEmpty()
{
    MeshEdgeStyle a;
    QVERIFY(!a.colorsByAttribute()); // the legacy wireframe: uniform color + slope emphasis
    QVERIFY(a.useSlopeDrivenWidth());
    a.setColorByAttributeKey("bcType");
    QVERIFY(a.colorsByCategory());
    a.setCategoryColor(2, QColor(7, 7, 7));
    a.setWidthByAttributeKey("Length");
    a.setWidthMinPx(0.8);
    a.setWidthMaxPx(4.5);
    a.setNoDataColor(QColor(1, 1, 1, 1));

    MeshEdgeStyle b;
    b.fromJson(a.toJson());
    QCOMPARE(b.colorByAttributeKey(), QByteArray("bcType"));
    QCOMPARE(b.categoryColorOverride(2), QColor(7, 7, 7));
    QCOMPARE(b.widthByAttributeKey(), QByteArray("Length"));
    QCOMPARE(b.widthMinPx(), 0.8);
    QCOMPARE(b.widthMaxPx(), 4.5);
    QCOMPARE(b.noDataColor(), QColor(1, 1, 1, 1));
    // The legacy fields still travel beside the attribute block.
    QCOMPARE(b.slopeBreak(), a.slopeBreak());

    // Unknown keys are dropped on load (a removed column): the row falls back to the uniform
    // look; a categorical key is not a width.
    QJsonObject j = a.toJson();
    j.insert(QStringLiteral("colorByAttribute"), QStringLiteral("no.such"));
    j.insert(QStringLiteral("widthByAttribute"), QStringLiteral("bcType"));
    MeshEdgeStyle c;
    c.fromJson(j);
    QVERIFY(!c.colorsByAttribute());
    QVERIFY(c.widthByAttributeKey().isEmpty());
    c.setWidthByAttributeKey("segment");
    QVERIFY(c.widthByAttributeKey().isEmpty());
    // Every setter bumps the revision the renderer caches on.
    const quint64 rev = c.revision();
    c.setColor(QColor(1, 2, 3));
    QVERIFY(c.revision() > rev);

    // Leaving the uniform look drops the slope-split scheme (a manual two-class split over
    // [0,1]) for the attribute default, so a numeric row classifies its own range; returning
    // to it reseeds the split.
    MeshEdgeStyle d;
    QCOMPARE(d.scheme().method(), BinMethod::Manual);
    QVERIFY(d.scheme().useCustomRange());
    d.setColorByAttributeKey("Length");
    QCOMPARE(d.scheme().method(), BinMethod::EqualInterval);
    QVERIFY(!d.scheme().useCustomRange());
    d.setColorByAttributeKey("conveyance");
    QCOMPARE(d.scheme().method(), BinMethod::EqualInterval);
    d.setColorByAttributeKey(QByteArray());
    QCOMPARE(d.scheme().method(), BinMethod::Manual);
    QCOMPARE(d.scheme().classCount(), 2);
}

void Test2DSublayers::meshNode_attributeKeysRoundTrip()
{
    MeshNodeStyle a;
    QVERIFY(!a.colorsByAttribute());
    QCOMPARE(a.scheme().rampName(), QStringLiteral("Viridis"));
    a.setColorByAttributeKey("couplingCd");
    QVERIFY(!a.colorsByCategory());
    ClassificationScheme sc = a.scheme();
    sc.setClassCount(7);
    sc.setMode(ClassificationScheme::ClassMode::Classified);
    a.setScheme(sc);
    a.setSizeByAttributeKey("z");
    a.setSizeMinPx(1.5);
    a.setSizeMaxPx(12.0);

    MeshNodeStyle b;
    b.fromJson(a.toJson());
    QCOMPARE(b.colorByAttributeKey(), QByteArray("couplingCd"));
    QCOMPARE(b.scheme().classCount(), 7);
    QCOMPARE(b.scheme().mode(), ClassificationScheme::ClassMode::Classified);
    QCOMPARE(b.sizeByAttributeKey(), QByteArray("z"));
    QCOMPARE(b.sizeMinPx(), 1.5);
    QCOMPARE(b.sizeMaxPx(), 12.0);

    // A pre-rows vertex style (no classification, no key) loads as the uniform marker.
    QJsonObject legacy;
    legacy.insert(QStringLiteral("markerSizePx"), 4.0);
    MeshNodeStyle c;
    c.fromJson(legacy);
    QVERIFY(!c.colorsByAttribute());
    QCOMPARE(c.markerSizePx(), 4.0);
    QCOMPARE(c.scheme().rampName(), QStringLiteral("Viridis"));

    // Categorical rows list their legend by present value with marker swatches.
    MeshNodeSublayer sub(QStringLiteral("v"));
    sub.nodeStyle()->setColorByAttributeKey("tag");
    AttributeLegendInputs in;
    in.names = {QStringLiteral("A"), QStringLiteral("B")};
    in.present = {0, 1};
    sub.setLegendInputs(in);
    const auto rows = sub.legendSymbolItems();
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows[1].label, QStringLiteral("B"));
    QCOMPARE(rows[0].symbol.layers.first().kind, SymbolLayerKind::SimpleMarker);
}

void Test2DSublayers::attributeStyle_categoryJsonKeysUnchanged()
{
    // Saved fills keep loading: the attribute block writes the keys the single-fill design did.
    MeshFillStyle st;
    st.setColorByAttributeKey("tag");
    st.setCategoryColor(1, QColor(1, 2, 3));
    st.setCategoryLabel(1, QStringLiteral("Lawn"));
    st.setCategoryHidden(2, true);
    const QJsonObject j = st.toJson();
    for (const char *key : {"colorByAttribute", "classification", "noDataColor", "categoryPalette",
                            "categoryColors", "categoryLabels", "hiddenCategories"})
        QVERIFY2(j.contains(QLatin1String(key)), key);
    QCOMPARE(
        j.value(QStringLiteral("categoryColors")).toObject().value(QStringLiteral("1")).toString(),
        QColor(1, 2, 3).name(QColor::HexArgb));
    QCOMPARE(j.value(QStringLiteral("hiddenCategories")).toArray().first().toInt(), 2);
    // Edge and vertex styles share the block.
    MeshEdgeStyle e;
    e.setColorByAttributeKey("group");
    e.setCategoryHidden(0, true);
    QVERIFY(e.toJson().contains(QStringLiteral("hiddenCategories")));
    QCOMPARE(e.toJson().value(QStringLiteral("colorByAttribute")).toString(),
             QStringLiteral("group"));
    MeshNodeStyle n;
    QVERIFY(n.toJson().contains(QStringLiteral("classification")));
}

// ── VelocityVector ──────────────────────────────────────────────────────
void Test2DSublayers::velocityVector_identity_dynamic()
{
    VelocityVectorSublayer s(QStringLiteral("v"));
    QCOMPARE(s.kind(), ISublayer::VectorGlyphKind);
    QCOMPARE(s.isDynamic(), true);
    QCOMPARE(s.isVisible(), false); // off by default per plan
}

void Test2DSublayers::velocityVector_glyph_spacing_floor()
{
    VelocityVectorStyle st;
    st.setGlyphSpacingPx(0.0);
    QCOMPARE(st.glyphSpacingPx(), 1.0); // floor — defends renderer's loop
}

void Test2DSublayers::velocityVector_json_roundTrip()
{
    VelocityVectorStyle a;
    a.setGlyphLengthScalePxPerMps(30.0);
    a.setHeadSizePx(8.0);
    a.setColor(QColor(99, 0, 99));
    a.setDryDepthCutoff(0.05);

    VelocityVectorStyle b;
    b.fromJson(a.toJson());
    QCOMPARE(b.glyphLengthScalePxPerMps(), 30.0);
    QCOMPARE(b.headSizePx(), 8.0);
    QCOMPARE(b.color(), QColor(99, 0, 99));
    QCOMPARE(b.dryDepthCutoff(), 0.05);
}

void Test2DSublayers::velocityVector_legacy_json_seedsScheme()
{
    // Old files have no "classification" key — the loose legacy color keys must
    // seed the embedded scheme through the forwarders so saved styles load.
    QJsonObject legacy;
    legacy.insert(QStringLiteral("colorByMagnitude"), true);
    legacy.insert(QStringLiteral("colorRampName"), QStringLiteral("viridis"));
    legacy.insert(QStringLiteral("speedMinMps"), 0.1);
    legacy.insert(QStringLiteral("speedMaxMps"), 2.5);
    legacy.insert(QStringLiteral("colorClassCount"), 5);

    VelocityVectorStyle st;
    st.fromJson(legacy);
    QCOMPARE(st.colorByMagnitude(), true);
    QCOMPARE(st.colorRampName(), QStringLiteral("viridis"));
    QCOMPARE(st.speedMinMps(), 0.1);
    QCOMPARE(st.speedMaxMps(), 2.5);
    QCOMPARE(st.colorClassCount(), 5); // >= 2 → scheme switched to Classified
}

// ── Isoline ─────────────────────────────────────────────────────────────
void Test2DSublayers::isoline_identity_dynamic()
{
    IsolineSublayer s(QStringLiteral("i"));
    QCOMPARE(s.kind(), ISublayer::IsolineKind);
    QCOMPARE(s.isDynamic(), true);
    QCOMPARE(s.isVisible(), false);
}

void Test2DSublayers::isoline_count_floor()
{
    IsolineStyle st;
    st.setIsoValueCount(0);
    QCOMPARE(st.isoValueCount(), 1);
}

void Test2DSublayers::isoline_json_roundTrip()
{
    IsolineStyle a;
    a.setAttribute(QStringLiteral("WSE"));
    a.setIsoValueCount(12);
    a.setLineWidthPx(2.0);
    a.setColor(QColor(0, 0, 0));
    a.setDashPattern(Qt::DashLine);
    a.setLabels(true);

    IsolineStyle b;
    b.fromJson(a.toJson());
    QCOMPARE(b.attribute(), QStringLiteral("WSE"));
    QCOMPARE(b.isoValueCount(), 12);
    QCOMPARE(b.lineWidthPx(), 2.0);
    QCOMPARE(b.color(), QColor(0, 0, 0));
    QCOMPARE(b.dashPattern(), Qt::DashLine);
    QCOMPARE(b.labels(), true);
}

// ── ContourBand ─────────────────────────────────────────────────────────
void Test2DSublayers::contourBand_identity_dynamic()
{
    ContourBandSublayer s(QStringLiteral("b"));
    QCOMPARE(s.kind(), ISublayer::ContourBandKind);
    QCOMPARE(s.isDynamic(), true);
    QCOMPARE(s.isVisible(), false);
}

void Test2DSublayers::contourBand_count_floor()
{
    ContourBandStyle st;
    st.setBandCount(-3);
    QCOMPARE(st.bandCount(), 1);
}

void Test2DSublayers::contourBand_json_roundTrip()
{
    ContourBandStyle a;
    a.setAttribute(QStringLiteral("depth"));
    a.setBandCount(16);
    a.setLowColor(QColor(20, 30, 40));
    a.setHighColor(QColor(220, 240, 250));
    a.setSmoothBands(false);

    ContourBandStyle b;
    b.fromJson(a.toJson());
    QCOMPARE(b.attribute(), QStringLiteral("depth"));
    QCOMPARE(b.bandCount(), 16);
    QCOMPARE(b.lowColor(), QColor(20, 30, 40));
    QCOMPARE(b.highColor(), QColor(220, 240, 250));
    QCOMPARE(b.smoothBands(), false);
}

// ── Direct Scalar Fills ─────────────────────────────────────────────────
void Test2DSublayers::cellDepthFill_identity_dynamic()
{
    CellDepthFillSublayer s(QStringLiteral("cell"));
    QCOMPARE(s.kind(), ISublayer::FillKind);
    QCOMPARE(s.isDynamic(), true);
    QCOMPARE(s.isVisible(), false);
    QCOMPARE(s.opacity(), qreal(1.0));
    QVERIFY(s.fillStyle());
    QCOMPARE(s.displayName(), QStringLiteral("Cell Depth Fill"));
}

void Test2DSublayers::smoothDepthFill_identity_dynamic()
{
    SmoothDepthFillSublayer s(QStringLiteral("smooth"));
    QCOMPARE(s.kind(), ISublayer::ColorRampFillKind);
    QCOMPARE(s.isDynamic(), true);
    QCOMPARE(s.isVisible(), false);
    QCOMPARE(s.opacity(), qreal(0.60));
    QVERIFY(s.fillStyle());
    QCOMPARE(s.displayName(), QStringLiteral("Smooth Depth Fill"));
}

void Test2DSublayers::scalarFill_json_roundTrip()
{
    ScalarFillStyle a;
    a.setAttribute(QStringLiteral("velocity_magnitude"));
    a.setClassified(true);
    a.setBandCount(7);
    a.setColorRampName(QStringLiteral("magma"));
    a.setInvertRamp(true);
    a.setUseCustomRange(true);
    a.setRangeMin(0.2);
    a.setRangeMax(4.5);

    ScalarFillStyle b;
    b.fromJson(a.toJson());
    QCOMPARE(b.attribute(), QStringLiteral("velocity_magnitude"));
    QCOMPARE(b.classified(), true);
    QCOMPARE(b.bandCount(), 7);
    QCOMPARE(b.colorRampName(), QStringLiteral("magma"));
    QCOMPARE(b.invertRamp(), true);
    QCOMPARE(b.useCustomRange(), true);
    QCOMPARE(b.rangeMin(), 0.2);
    QCOMPARE(b.rangeMax(), 4.5);
}

// ── Shared contract ─────────────────────────────────────────────────────
void Test2DSublayers::all_sublayers_emit_invalidated_on_style_change()
{
    // The style → invalidated re-emit pattern is identical across these
    // sublayers; exercise it once per class to catch any constructor
    // wiring regression.
    MeshFillSublayer mf(QStringLiteral("m"));
    QSignalSpy mfSpy(&mf, &ISublayer::invalidated);
    mf.fillStyle()->setHillshadeStrength(0.9);
    QCOMPARE(mfSpy.count(), 1);

    VelocityVectorSublayer v(QStringLiteral("v"));
    QSignalSpy vSpy(&v, &ISublayer::invalidated);
    v.vectorStyle()->setHeadSizePx(7.0);
    QCOMPARE(vSpy.count(), 1);

    IsolineSublayer i(QStringLiteral("i"));
    QSignalSpy iSpy(&i, &ISublayer::invalidated);
    i.isolineStyle()->setIsoValueCount(20);
    QCOMPARE(iSpy.count(), 1);

    ContourBandSublayer b(QStringLiteral("b"));
    QSignalSpy bSpy(&b, &ISublayer::invalidated);
    b.bandStyle()->setBandCount(10);
    QCOMPARE(bSpy.count(), 1);

    CellDepthFillSublayer c(QStringLiteral("c"));
    QSignalSpy cSpy(&c, &ISublayer::invalidated);
    c.fillStyle()->setBandCount(4);
    QCOMPARE(cSpy.count(), 1);

    SmoothDepthFillSublayer s(QStringLiteral("s"));
    QSignalSpy sSpy(&s, &ISublayer::invalidated);
    s.fillStyle()->setColorRampName(QStringLiteral("plasma"));
    QCOMPARE(sSpy.count(), 1);
}

void Test2DSublayers::scalarFill_continuous_customRange_matches_values()
{
    CellDepthFillSublayer cell(QStringLiteral("cell"));
    SmoothDepthFillSublayer smooth(QStringLiteral("smooth"));
    for (auto *s : {static_cast<ISublayer *>(&cell), static_cast<ISublayer *>(&smooth)}) {
        auto *style = qobject_cast<ScalarFillStyle *>(s->style());
        auto scheme = style->scheme();
        scheme.setMode(ClassificationScheme::ClassMode::Continuous);
        scheme.setUseCustomRange(true);
        scheme.setRangeMin(10);
        scheme.setRangeMax(40);
        scheme.setRampName(QString());
        scheme.setLowColor(Qt::red);
        scheme.setHighColor(Qt::blue);
        scheme.setLabelPrecision(2);
        style->setScheme(scheme);
        s->setOpacity(0.4);
        const auto legend = s->legendSymbolItems();
        QCOMPARE(legend.size(), 6);
        for (int i = 0; i < legend.size(); ++i) {
            const double value = 10 + 30 * double(i) / 5;
            QCOMPARE(legend[i].label, scheme.formatValue(value));
            QCOMPARE(SymbolProps::readColor(legend[i].symbol.layers.front().props, "color"),
                     scheme.colorForValue(value, 10, 40));
            QCOMPARE(legend[i].range.first, value);
            QCOMPARE(legend[i].range.second, value);
            QCOMPARE(legend[i].symbol.opacity, 0.4);
        }
    }
}

void Test2DSublayers::scalarFill_manual_legend_uses_actual_edges()
{
    CellDepthFillSublayer cell(QStringLiteral("cell"));
    auto scheme = cell.fillStyle()->scheme();
    scheme.setMode(ClassificationScheme::ClassMode::Classified);
    scheme.setUseCustomRange(true);
    scheme.setRangeMin(10);
    scheme.setRangeMax(40);
    scheme.setClassCount(8);
    scheme.setMethod(BinMethod::Manual);
    scheme.setManualBreaks({12, 30});
    scheme.setLabelOverride(1, "Important interval");
    scheme.setColorOverride(1, Qt::magenta);
    cell.fillStyle()->setScheme(scheme);
    const auto expected = scheme.legendItems(10, 40);
    const auto legend = cell.legendSymbolItems();
    QCOMPARE(legend.size(), 3);
    for (int i = 0; i < legend.size(); ++i) {
        QCOMPARE(legend[i].label, expected[i].label);
        QCOMPARE(legend[i].range, expected[i].range);
        QCOMPARE(legend[i].userLabel, expected[i].userLabel);
        QCOMPARE(legend[i].symbol.toJson(), expected[i].symbol.toJson());
    }
}

void Test2DSublayers::scalarFill_unavailable_bounds_are_not_invented()
{
    CellDepthFillSublayer cell(QStringLiteral("cell"));
    auto scheme = cell.fillStyle()->scheme();
    scheme.setMode(ClassificationScheme::ClassMode::Classified);
    scheme.setMethod(BinMethod::Quantile);
    scheme.setClassCount(3);
    scheme.setUseCustomRange(true);
    scheme.setRangeMin(10);
    scheme.setRangeMax(40);
    cell.fillStyle()->setScheme(scheme);
    auto legend = cell.legendSymbolItems();
    QCOMPARE(legend.size(), 3);
    for (const auto &item : legend) {
        QVERIFY(std::isnan(item.range.first));
        QVERIFY(item.label.contains("data", Qt::CaseInsensitive));
    }
    scheme.setUseCustomRange(false);
    scheme.setMethod(BinMethod::EqualInterval);
    cell.fillStyle()->setScheme(scheme);
    legend = cell.legendSymbolItems();
    for (const auto &item : legend) {
        QVERIFY(std::isnan(item.range.first));
        QVERIFY(item.label.contains("unavailable", Qt::CaseInsensitive));
    }
}

void Test2DSublayers::scalarFill_invalid_custom_range_is_explicit()
{
    CellDepthFillSublayer cell(QStringLiteral("cell"));
    auto scheme = cell.fillStyle()->scheme();
    scheme.setUseCustomRange(true);
    scheme.setRangeMin(40);
    scheme.setRangeMax(10);
    cell.fillStyle()->setScheme(scheme);
    const auto legend = cell.legendSymbolItems();
    QCOMPARE(legend.size(), 1);
    QVERIFY(legend.front().label.contains("Invalid classification"));
    QVERIFY(std::isnan(legend.front().range.first));
}

// ── WaterSurface (3D globe viewer P5.7) ─────────────────────────────────
void Test2DSublayers::waterSurface_identity_static()
{
    WaterSurfaceSublayer s(QStringLiteral("results2d.waterSurface"));
    QCOMPARE(s.kind(), ISublayer::FillKind);
    QCOMPARE(s.isDynamic(), false);
    QCOMPARE(s.id(), QStringLiteral("results2d.waterSurface"));
    QCOMPARE(s.displayName(), QStringLiteral("Water surface (3D)"));
    QVERIFY(s.isVisible());
    QCOMPARE(s.opacity(), 1.0);
    QVERIFY(s.waterStyle());
    QCOMPARE(s.style(), static_cast<SublayerStyle *>(s.waterStyle()));
    // The 2D renderers draw nothing for it, and the legend has no row.
    QCOMPARE(s.buildOrUpdateNode(nullptr, SublayerContext{}), nullptr);
    QVERIFY(s.legendSymbolItems().isEmpty());
    // A style edit, a visibility and an opacity change each invalidate the row once.
    QSignalSpy invalidated(&s, &ISublayer::invalidated);
    s.waterStyle()->setWaves(0.5);
    s.setVisible(false);
    s.setOpacity(0.5);
    QCOMPARE(invalidated.count(), 3);
}

void Test2DSublayers::waterSurface_presetsWriteTheColors()
{
    WaterSurfaceStyle st;
    QCOMPARE(st.waterType(), WaterSurfaceStyle::River);
    QCOMPARE(st.shallowColor(), QColor(115, 158, 140));
    QCOMPARE(st.deepColor(), QColor(13, 51, 64));
    QCOMPARE(st.clarity(), 1.0);
    QCOMPARE(st.waves(), 1.0);
    QCOMPARE(st.glint(), 1.0);
    QVERIFY(!st.shoreline()); // R37: the foam blurred the edge; off by default
    QCOMPARE(st.shorelineWidth(), 0.05);
    QVERIFY(st.animate());

    QSignalSpy changed(&st, &SublayerStyle::styleChanged);
    st.setWaterType(WaterSurfaceStyle::Floodwater);
    QCOMPARE(st.waterType(), WaterSurfaceStyle::Floodwater);
    QCOMPARE(st.shallowColor(), QColor(158, 133, 97));
    QCOMPARE(st.deepColor(), QColor(77, 56, 31));
    QCOMPARE(st.clarity(), 0.25);
    QCOMPARE(changed.count(), 1);
    st.setWaterType(WaterSurfaceStyle::Clear);
    QCOMPARE(st.shallowColor(), QColor(140, 217, 217));
    QCOMPARE(st.deepColor(), QColor(5, 46, 89));
    QCOMPARE(st.clarity(), 3.0);

    // A preset's own value leaves it; another value makes the water Custom, keeping the rest.
    st.setDeepColor(QColor(5, 46, 89));
    QCOMPARE(st.waterType(), WaterSurfaceStyle::Clear);
    st.setDeepColor(QColor(1, 2, 3));
    QCOMPARE(st.waterType(), WaterSurfaceStyle::Custom);
    QCOMPARE(st.shallowColor(), QColor(140, 217, 217));
    QCOMPARE(st.clarity(), 3.0);
    st.setWaterType(WaterSurfaceStyle::Custom); // choosing Custom writes nothing
    QCOMPARE(st.deepColor(), QColor(1, 2, 3));
    st.setWaterType(WaterSurfaceStyle::River);
    st.setClarity(2.0);
    QCOMPARE(st.waterType(), WaterSurfaceStyle::Custom);
}

void Test2DSublayers::waterSurface_json_roundTrip()
{
    WaterSurfaceStyle a;
    a.setWaterType(WaterSurfaceStyle::Clear);
    a.setWaves(0.4);
    a.setGlint(1.6);
    a.setShoreline(false);
    a.setShorelineWidth(0.12);
    a.setAnimate(false);
    a.setDrawOverTerrain(true);
    a.setMinimumDepth(0.2);
    a.setEdgeWidth(3.0);
    a.setEdgeColor(QColor(200, 10, 20, 128));
    a.setMinimumOpacity(0.8);
    WaterSurfaceStyle b;
    b.fromJson(a.toJson());
    QCOMPARE(b.waterType(), WaterSurfaceStyle::Clear);
    QCOMPARE(b.shallowColor(), QColor(140, 217, 217));
    QCOMPARE(b.deepColor(), QColor(5, 46, 89));
    QCOMPARE(b.clarity(), 3.0);
    QCOMPARE(b.waves(), 0.4);
    QCOMPARE(b.glint(), 1.6);
    QVERIFY(!b.shoreline());
    QCOMPARE(b.shorelineWidth(), 0.12);
    QVERIFY(!b.animate());
    QVERIFY(b.drawOverTerrain());
    QCOMPARE(b.minimumDepth(), 0.2);
    QCOMPARE(b.edgeWidth(), 3.0);
    QCOMPARE(b.edgeColor(), QColor(200, 10, 20, 128));
    QCOMPARE(b.minimumOpacity(), 0.8);
    // A saved shoreline comes back on.
    WaterSurfaceStyle foamy;
    foamy.setShoreline(true);
    WaterSurfaceStyle foamyBack;
    foamyBack.fromJson(foamy.toJson());
    QVERIFY(foamyBack.shoreline());

    // A custom color comes back as Custom with the preset's other values.
    WaterSurfaceStyle c;
    c.setShallowColor(QColor(10, 200, 30));
    WaterSurfaceStyle d;
    d.fromJson(c.toJson());
    QCOMPARE(d.waterType(), WaterSurfaceStyle::Custom);
    QCOMPARE(d.shallowColor(), QColor(10, 200, 30));
    QCOMPARE(d.deepColor(), QColor(13, 51, 64));
    QCOMPARE(d.clarity(), 1.0);

    // Nothing saved keeps the defaults.
    WaterSurfaceStyle e;
    e.fromJson(QJsonObject());
    QCOMPARE(e.waterType(), WaterSurfaceStyle::River);
    QCOMPARE(e.shallowColor(), QColor(115, 158, 140));
    QVERIFY(e.animate());
    QVERIFY(!e.drawOverTerrain());
    QCOMPARE(e.minimumDepth(), 0.05);
    QCOMPARE(e.edgeWidth(), 0.0);
    QCOMPARE(e.minimumOpacity(), 0.55);
}

void Test2DSublayers::waterSurface_propertyGridRows()
{
    // The generic property grid edits the style: every setting is a row.
    WaterSurfaceStyle style;
    QPropertyModel model(&style, nullptr);
    for (const char *name : {"waterType", "shallowColor", "deepColor", "clarity", "waves", "glint",
                             "shoreline", "shorelineWidth", "animate", "drawOverTerrain",
                             "minimumDepth", "edgeWidth", "edgeColor", "minimumOpacity"}) {
        const QModelIndex row = findPropertyRow(&model, QModelIndex(), QString::fromLatin1(name));
        QVERIFY2(row.isValid(), name);
        // Edited in place, or (a bool) through its check box.
        const Qt::ItemFlags flags = model.index(row.row(), 1, row.parent()).flags();
        QVERIFY2(flags.testFlag(Qt::ItemIsEditable) || flags.testFlag(Qt::ItemIsUserCheckable),
                 name);
    }
}

void Test2DSublayers::waterSurface_boundaryDefaultsAndBounds()
{
    // Owner look R37 (P5 sub-plan): the water draws where it is deeper than minimumDepth (meters;
    // the owner's 0.05, configurable), a line of edgeColor edgeWidth logical pixels wide marks
    // that boundary, and the water hides at least minimumOpacity of what is under it. Owner
    // 2026-12-27 (the outline read as too definite): no line unless asked for.
    WaterSurfaceStyle st;
    QCOMPARE(st.minimumDepth(), 0.05);
    QCOMPARE(st.edgeWidth(), 0.0);
    QVERIFY(st.edgeColor().isValid());
    QCOMPARE(st.edgeColor().alpha(), 255);
    QVERIFY2(st.edgeColor().blue() > st.edgeColor().red() + 60 &&
                 st.edgeColor().blue() > st.edgeColor().green() + 30 &&
                 st.edgeColor().lightness() < 128,
             qPrintable(st.edgeColor().name())); // a strong dark blue
    QCOMPARE(st.minimumOpacity(), 0.55);

    QSignalSpy changed(&st, &SublayerStyle::styleChanged);
    st.setMinimumDepth(0.3);
    st.setEdgeWidth(4.0);
    st.setEdgeColor(QColor(1, 2, 3));
    st.setMinimumOpacity(0.25);
    QCOMPARE(changed.count(), 4);
    QCOMPARE(st.minimumDepth(), 0.3);
    QCOMPARE(st.edgeWidth(), 4.0);
    QCOMPARE(st.edgeColor(), QColor(1, 2, 3));
    QCOMPARE(st.minimumOpacity(), 0.25);
    // The same values again, NaN and an invalid color change nothing.
    st.setMinimumDepth(0.3);
    st.setEdgeWidth(4.0);
    st.setEdgeColor(QColor(1, 2, 3));
    st.setMinimumOpacity(0.25);
    st.setMinimumDepth(std::nan(""));
    st.setEdgeWidth(std::nan(""));
    st.setMinimumOpacity(std::nan(""));
    st.setEdgeColor(QColor());
    QCOMPARE(changed.count(), 4);
    QCOMPARE(st.edgeColor(), QColor(1, 2, 3));
    // Bounded: depth 0 to 10 m, width 0 (no line) to 8 px, opacity 0 to 1.
    st.setMinimumDepth(-1.0);
    QCOMPARE(st.minimumDepth(), 0.0);
    st.setMinimumDepth(50.0);
    QCOMPARE(st.minimumDepth(), 10.0);
    st.setEdgeWidth(-2.0);
    QCOMPARE(st.edgeWidth(), 0.0);
    st.setEdgeWidth(20.0);
    QCOMPARE(st.edgeWidth(), 8.0);
    st.setMinimumOpacity(-0.5);
    QCOMPARE(st.minimumOpacity(), 0.0);
    st.setMinimumOpacity(1.5);
    QCOMPARE(st.minimumOpacity(), 1.0);
    // None of them is a preset's value: the water type stays.
    QCOMPARE(st.waterType(), WaterSurfaceStyle::River);
}

QTEST_MAIN(Test2DSublayers)
#include "test_2d_sublayers.moc"
