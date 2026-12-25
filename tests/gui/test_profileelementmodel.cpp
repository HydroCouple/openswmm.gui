/**
 * @file      test_profileelementmodel.cpp
 * @brief     The Display panel's rows: a second view on the 2D section's options (P3).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include <QtTest>
#include <QJsonArray>
#include <QSignalSpy>

#include "plot/groundwatersectionstyle.h"
#include "plot/meshprofileplotoptions.h"
#include "plot/plotattribute.h"
#include "plot/profileattributetrackoptions.h"
#include "plot/profileplotoptions.h"
#include "plot/profiledisplayrows.h"
#include "plot/profileelementmodel.h"

using ProfileSection::SeriesDefinition;
using ProfileSection::SeriesRole;
using ProfileSection::TimePolicy;
using Pattern = ProfileElementModel::Pattern;

namespace
{
/** @brief One elevation and one scalar series, as a section's definition holds them. */
QVector<SeriesDefinition> twoSeries()
{
    SeriesDefinition other;
    other.id = "s1";
    other.label = "Run B water surface";
    other.role = SeriesRole::Elevation;
    other.pen = QPen(QColor("#b3125e"), 2.0, Qt::DashLine);
    SeriesDefinition velocity;
    velocity.id = "s2";
    velocity.variableKey = "velocity";
    velocity.label = "Velocity";
    velocity.role = SeriesRole::Scalar;
    velocity.timePolicy = TimePolicy::Exact;
    return {other, velocity};
}

struct Fixture {
    MeshProfilePlotOptions options;
    GroundwaterSectionStyle groundwater;
    QVector<SeriesDefinition> series = twoSeries();
    bool marker = true;
    ProfileElementModel model;

    Fixture()
    {
        ProfileDisplayRows::MeshSectionAccess access;
        access.options = &options;
        access.groundwater = &groundwater;
        access.series = [this] { return series; };
        access.setSeries = [this](const QVector<SeriesDefinition> &s) {
            series = s;
            model.refresh();
        };
        access.markerShown = [this] { return marker; };
        access.setMarkerShown = [this](bool on) {
            marker = on;
            model.refresh();
        };
        model.setElements(ProfileDisplayRows::meshSection(access));
        model.watch(&options, &MeshProfilePlotOptions::changed);
        model.watch(&groundwater, &GroundwaterSectionStyle::changed);
    }
};
/** @brief A 1D profile with two compared runs, LIDs, groundwater and two tracks (P4). */
struct NetworkFixture {
    ProfilePlotOptions options;
    GroundwaterSectionStyle groundwater;
    ProfileAttributeTrackOptions tracks;
    QPen runPens[2] = {QPen(QColor("#1f6fb5"), 2.2), QPen(QColor("#b3125e"), 2.2, Qt::DashLine)};
    bool runShown[2] = {true, true};
    bool lidWater = true;
    bool lidHead = false;
    bool marker = false;
    ProfileElementModel model;

    explicit NetworkFixture(bool full = true)
    {
        using openswmmvis::plot::PlotAttribute;
        tracks.setAttributeVisible(PlotAttribute::NodeDepth, true);
        tracks.setSpeciesTrackVisible(QStringLiteral("TSS"), false, true);
        ProfileDisplayRows::NetworkProfileAccess access;
        access.options = &options;
        access.markerShown = [this] { return marker; };
        access.setMarkerShown = [this](bool on) {
            marker = on;
            model.refresh();
        };
        if (full) {
            access.groundwater = &groundwater;
            access.tracks = &tracks;
            for (int i = 0; i < 2; ++i) {
                ProfileDisplayRows::NetworkRun run;
                run.id = i == 0 ? QStringLiteral("base.out") : QStringLiteral("pump2off.out");
                run.name = i == 0 ? QStringLiteral("Base run") : QStringLiteral("Pump 2 off");
                run.shown = [this, i] { return runShown[i]; };
                run.setShown = [this, i](bool on) {
                    runShown[i] = on;
                    model.refresh();
                };
                run.pen = [this, i] { return runPens[i]; };
                run.setPen = [this, i](const QPen &pen) {
                    runPens[i] = pen;
                    model.refresh();
                };
                access.runs << run;
            }
            access.lidWaterShown = [this] { return lidWater; };
            access.setLidWaterShown = [this](bool on) {
                lidWater = on;
                model.refresh();
            };
            access.lidHeadShown = [this] { return lidHead; };
            access.setLidHeadShown = [this](bool on) {
                lidHead = on;
                model.refresh();
            };
        }
        model.setElements(ProfileDisplayRows::networkProfile(access));
        model.watch(&options, &ProfilePlotOptions::changed);
        model.watch(&groundwater, &GroundwaterSectionStyle::changed);
        model.watch(&tracks, &ProfileAttributeTrackOptions::changed);
    }
};
} // namespace

class TestProfileElementModel : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // The options seed their axis formats from the preferences: keep the user's out of it.
        const QString output =
            QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
                .absoluteFilePath(
                    QStringLiteral("../../output/profile_p3_display_2026-12-22/element_model"));
        QVERIFY(QDir().mkpath(output));
        QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMProfileElementModel"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, output + "/settings");
    }

    /** @brief The rows and groups of the mock, in its order, with the series in between. */
    void rowsFollowTheMock()
    {
        Fixture f;
        QCOMPARE(f.model.ids(),
                 QStringList({"ground", "soil", "cells", "surface", "depth", "max", "maxfill",
                              "table", "shade", "colorbar", "series:s1", "series:s2", "marker",
                              "legend", "time"}));
        QCOMPARE(f.model.value("ground", ProfileElementModel::GroupRole).toString(),
                 QString("Section"));
        QCOMPARE(f.model.value("surface", ProfileElementModel::GroupRole).toString(),
                 QString("Water"));
        QCOMPARE(f.model.value("table", ProfileElementModel::GroupRole).toString(),
                 QString("Groundwater"));
        QCOMPARE(f.model.value("series:s1", ProfileElementModel::GroupRole).toString(),
                 QString("Other sources"));
        QCOMPARE(f.model.value("series:s2", ProfileElementModel::GroupRole).toString(),
                 QString("Scalars"));
        QCOMPARE(f.model.value("marker", ProfileElementModel::GroupRole).toString(),
                 QString("Annotations"));
        QCOMPARE(f.model.value("surface", Qt::DisplayRole).toString(), QString("Water surface"));
        QCOMPARE(f.model.value("series:s2", Qt::DisplayRole).toString(), QString("Velocity"));
        QCOMPARE(f.model.value("surface", ProfileElementModel::KindRole).toInt(),
                 int(ProfileElementModel::Kind::Line));
        QCOMPARE(f.model.value("depth", ProfileElementModel::KindRole).toInt(),
                 int(ProfileElementModel::Kind::Fill));
        QCOMPARE(f.model.value("shade", ProfileElementModel::KindRole).toInt(),
                 int(ProfileElementModel::Kind::Shading));
        QCOMPARE(f.model.value("legend", ProfileElementModel::KindRole).toInt(),
                 int(ProfileElementModel::Kind::Toggle));
        QVERIFY(!f.model.value("ground", ProfileElementModel::HasVisibilityRole).toBool());
        QVERIFY(f.model.value("surface", ProfileElementModel::HasVisibilityRole).toBool());
        QVERIFY(f.model.value("series:s2", ProfileElementModel::HasTimeAndRangeRole).toBool());
        QVERIFY(f.model.value("series:s2", ProfileElementModel::RemovableRole).toBool());
        QVERIFY(!f.model.value("surface", ProfileElementModel::RemovableRole).toBool());
        QVERIFY(!f.model.value("shade", ProfileElementModel::MoreLabelRole).toString().isEmpty());

        // Without groundwater or series, those rows are not offered.
        MeshProfilePlotOptions options;
        ProfileDisplayRows::MeshSectionAccess bare;
        bare.options = &options;
        ProfileElementModel model;
        model.setElements(ProfileDisplayRows::meshSection(bare));
        QCOMPARE(model.ids(), QStringList({"ground", "soil", "cells", "surface", "depth", "max",
                                           "maxfill", "marker", "legend", "time"}));
        QVERIFY(!model.value("marker", ProfileElementModel::HasVisibilityRole).toBool());
    }

    /** @brief P4: the 1D profile's rows and groups follow the mock's Network screen. */
    void networkRowsFollowTheMock()
    {
        using openswmmvis::plot::PlotAttribute;
        NetworkFixture f;
        const QString depth = ProfileDisplayRows::trackId(PlotAttribute::NodeDepth);
        const QString tss = ProfileDisplayRows::trackId(QStringLiteral("TSS"), false);
        QCOMPARE(f.model.ids(),
                 QStringList({"ground", "soil", "nodes", "pipes", "hgl", "egl", "water",
                              "surcharge", "flooding", "arrows", "inundation", "maxinundation",
                              "lidwater", "lidhead", "table", "shade", "colorbar", "run:base.out",
                              "run:pump2off.out", depth, tss, "nodenames", "pipelabels", "legend",
                              "time", "marker"}));
        const QList<QPair<QString, QString>> groups = {
            {"ground", "Ground and structures"}, {"hgl", "Hydraulics"},
            {"inundation", "Overland and LID"}, {"table", "Groundwater"},
            {"run:base.out", "Compared runs"},  {depth, "Tracks"},
            {"nodenames", "Labels"}}; // a group's label heads its first row only
        for (const auto &[id, group] : groups)
            QCOMPARE(f.model.value(id, ProfileElementModel::GroupRole).toString(), group);
        QCOMPARE(f.model.value("hgl", Qt::DisplayRole).toString(), QString("Hydraulic grade line"));
        QCOMPARE(f.model.value("surcharge", Qt::DisplayRole).toString(),
                 QString("Pressure above the crown"));
        QCOMPARE(f.model.value("run:pump2off.out", Qt::DisplayRole).toString(),
                 QString("Pump 2 off"));
        QCOMPARE(f.model.value(depth, Qt::DisplayRole).toString(),
                 openswmmvis::plot::labelFor(PlotAttribute::NodeDepth));
        QCOMPARE(f.model.value("water", ProfileElementModel::KindRole).toInt(),
                 int(ProfileElementModel::Kind::Fill));
        QCOMPARE(f.model.value("lidhead", ProfileElementModel::KindRole).toInt(),
                 int(ProfileElementModel::Kind::Toggle));
        QVERIFY(!f.model.value("ground", ProfileElementModel::HasVisibilityRole).toBool());
        QVERIFY(f.model.value("hgl", ProfileElementModel::HasVisibilityRole).toBool());
        QVERIFY(f.model.value("run:base.out", ProfileElementModel::HasVisibilityRole).toBool());
        QVERIFY(f.model.value(depth, ProfileElementModel::RemovableRole).toBool());
        QVERIFY(!f.model.value(depth, ProfileElementModel::HasVisibilityRole).toBool());
        QVERIFY(!f.model.value("run:base.out", ProfileElementModel::InLooksRole).toBool());

        // One run, no LIDs, no groundwater, no tracks: those rows are not offered, and the
        // marker has no eye without the Marker button.
        NetworkFixture bare(false);
        QCOMPARE(bare.model.ids(),
                 QStringList({"ground", "soil", "nodes", "pipes", "hgl", "egl", "water",
                              "surcharge", "flooding", "arrows", "inundation", "maxinundation",
                              "nodenames", "pipelabels", "legend", "time", "marker"}));
        ProfilePlotOptions options;
        ProfileDisplayRows::NetworkProfileAccess noMarker;
        noMarker.options = &options;
        ProfileElementModel model;
        model.setElements(ProfileDisplayRows::networkProfile(noMarker));
        QVERIFY(!model.value("marker", ProfileElementModel::HasVisibilityRole).toBool());
    }

    /** @brief P4: 1D rows read and write the options, the runs, the tracks and the switches. */
    void networkRowsEditTheirModels()
    {
        using openswmmvis::plot::PlotAttribute;
        using R = ProfileElementModel;
        NetworkFixture f;
        QCOMPARE(f.model.value("hgl", R::ColorRole).value<QColor>(),
                 f.options.hglLinePen().color());
        QVERIFY(f.model.setValue("hgl", 4.0, R::WidthRole));
        QCOMPARE(f.options.hglLinePen().widthF(), 4.0);
        QVERIFY(f.model.setValue("egl", false, R::VisibleRole));
        QVERIFY(!f.options.currentEgl());
        QVERIFY(f.model.setValue("water", 0.5, R::OpacityRole));
        QCOMPARE(f.options.hglFillBrush().color().alpha(), 128);
        QVERIFY(f.model.setValue("water", false, R::VisibleRole));
        QVERIFY(!f.options.currentHglFill());
        QVERIFY(f.options.currentHglLine()); // the line has its own row
        QVERIFY(f.model.setValue("nodes", QColor("#0e7c66"), R::ColorRole));
        QCOMPARE(f.options.junctionFill(), QColor("#0e7c66"));
        QCOMPARE(f.options.storageFill(), QColor("#0e7c66"));
        QVERIFY(f.model.setValue("flooding", QColor("#b3125e"), R::ColorRole));
        QCOMPARE(f.options.floodColor(), QColor("#b3125e"));
        QVERIFY(f.model.setValue("surcharge", false, R::VisibleRole));
        QVERIFY(!f.options.showSurchargeBand());
        QVERIFY(f.model.setValue("nodenames", false, R::VisibleRole));
        QVERIFY(!f.options.showNodePills());
        QVERIFY(f.model.setValue("pipelabels", false, R::VisibleRole));
        QVERIFY(!f.options.showLinkStrip());
        QVERIFY(!f.model.value("pipelabels", R::ColorRole).isValid()); // a switch, as in the mock
        QVERIFY(f.model.setValue("maxinundation", false, R::VisibleRole));
        QVERIFY(!f.options.showMax2DInundation());
        QVERIFY(f.model.setValue("marker", true, R::VisibleRole));
        QVERIFY(f.marker);
        QVERIFY(f.model.setValue("lidhead", true, R::VisibleRole));
        QVERIFY(f.lidHead);
        // An option edited elsewhere (the property tree) shows in the row.
        f.options.setCurrentEgl(true);
        QVERIFY(f.model.value("egl", R::VisibleRole).toBool());

        // A run's row is that run's own HGL pen and its checked state.
        QVERIFY(f.model.setValue("run:pump2off.out", QColor("#0e7c66"), R::ColorRole));
        QCOMPARE(f.runPens[1].color(), QColor("#0e7c66"));
        QCOMPARE(f.runPens[1].style(), Qt::DashLine);
        QCOMPARE(f.runPens[0].color(), QColor("#1f6fb5"));
        QCOMPARE(f.model.value("run:pump2off.out", R::PatternRole).toInt(), int(Pattern::Dashed));
        QVERIFY(f.model.setValue("run:base.out", false, R::VisibleRole));
        QVERIFY(!f.runShown[0]);

        // A track's row is its pen.
        const QString depth = ProfileDisplayRows::trackId(PlotAttribute::NodeDepth);
        const QString tss = ProfileDisplayRows::trackId(QStringLiteral("TSS"), false);
        QVERIFY(f.model.setValue(depth, QColor("#c2410c"), R::ColorRole));
        QCOMPARE(f.tracks.penFor(PlotAttribute::NodeDepth).color(), QColor("#c2410c"));
        QVERIFY(f.model.setValue(tss, 2.5, R::WidthRole));
        QCOMPARE(f.tracks.speciesTrackPenFor(QStringLiteral("TSS"), false).widthF(), 2.5);
    }

    /** @brief P4: the 1D looks restyle every row in them and leave what is shown alone. */
    void networkLooksRestyle()
    {
        using R = ProfileElementModel;
        QCOMPARE(ProfileDisplayRows::networkProfileLooks(),
                 QStringList({"Standard", "Presentation", "Print"}));
        NetworkFixture f;
        QVERIFY(f.model.setValue("egl", false, R::VisibleRole));
        QString error;
        QVERIFY2(f.model.applyStyle(ProfileDisplayRows::networkProfileLook("Print"), &error),
                 qPrintable(error));
        const QColor hgl = f.options.hglLinePen().color();
        QCOMPARE(hgl.red(), hgl.green());
        QCOMPARE(hgl.green(), hgl.blue()); // greys
        QVERIFY(!f.options.currentEgl());  // a look leaves visibility alone
        QCOMPARE(f.runPens[1].color(), QColor("#b3125e")); // runs are not in looks
        QVERIFY(f.model.applyStyle(ProfileDisplayRows::networkProfileLook("Standard"), &error));
        QCOMPARE(f.options.hglLinePen(), ProfilePlotOptions().hglLinePen());
        // The defaults carry visibility too (Reset).
        QVERIFY(f.model.applyStyle(ProfileDisplayRows::networkProfileDefaults(), &error));
        QVERIFY(f.options.currentEgl());
        QVERIFY(!f.marker); // a new 1D profile's marker is off
    }

    /** @brief Rows read the options as they are. */
    void rowsReadTheOptions()
    {
        Fixture f;
        QCOMPARE(f.model.value("surface", ProfileElementModel::ColorRole).value<QColor>(),
                 f.options.wseLinePen().color());
        QCOMPARE(f.model.value("surface", ProfileElementModel::WidthRole).toDouble(),
                 f.options.wseLinePen().widthF());
        QCOMPARE(f.model.value("max", ProfileElementModel::PatternRole).toInt(),
                 int(ProfileElementModel::patternOf(f.options.maxEnvelopePen().style())));
        QColor depth = f.options.depthFillBrush().color();
        QCOMPARE(f.model.value("depth", ProfileElementModel::OpacityRole).toDouble(),
                 depth.alphaF());
        depth.setAlpha(255);
        QCOMPARE(f.model.value("depth", ProfileElementModel::ColorRole).value<QColor>(), depth);
        QCOMPARE(f.model.value("depth", ProfileElementModel::VisibleRole).toBool(),
                 f.options.showDepthFill());
        QCOMPARE(f.model.value("table", ProfileElementModel::ColorRole).value<QColor>(),
                 f.groundwater.tableColor());
        QCOMPARE(f.model.value("table", ProfileElementModel::PatternRole).toInt(),
                 int(f.groundwater.tableDashed() ? Pattern::Dashed : Pattern::Solid));
        QCOMPARE(f.model.value("table", ProfileElementModel::PatternsRole).toList(),
                 QVariantList({int(Pattern::Solid), int(Pattern::Dashed)}));
        QCOMPARE(f.model.value("shade", ProfileElementModel::OpacityRole).toDouble(),
                 f.groundwater.shadingOpacity());
        QCOMPARE(f.model.value("shade", ProfileElementModel::VisibleRole).toBool(),
                 f.groundwater.shadeUnsaturated());
        QCOMPARE(f.model.value("legend", ProfileElementModel::VisibleRole).toBool(),
                 f.options.legendVisible());
        QCOMPARE(f.model.value("marker", ProfileElementModel::ColorRole).value<QColor>(),
                 f.options.cursorLinePen().color());
        QVERIFY(f.model.value("marker", ProfileElementModel::VisibleRole).toBool());
        QCOMPARE(f.model.value("series:s1", ProfileElementModel::ColorRole).value<QColor>(),
                 QColor("#b3125e"));
        QCOMPARE(f.model.value("series:s1", ProfileElementModel::PatternRole).toInt(),
                 int(Pattern::Dashed));
        QCOMPARE(f.model.value("series:s2", ProfileElementModel::TimeRuleRole).toInt(),
                 int(ProfileElementModel::TimeRule::Exact));
        QVERIFY(f.model.value("series:s2", ProfileElementModel::AutoRangeRole).toBool());
    }

    /** @brief A row's edit writes the option and keeps what the row does not show. */
    void rowEditsWriteTheOptions()
    {
        Fixture f;
        QPen pen = f.options.wseLinePen();
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        f.options.setWseLinePen(pen);
        QVERIFY(f.model.setValue("surface", QColor("#0e7c66"), ProfileElementModel::ColorRole));
        QCOMPARE(f.options.wseLinePen().color(), QColor("#0e7c66"));
        QCOMPARE(f.options.wseLinePen().widthF(), pen.widthF());
        QCOMPARE(f.options.wseLinePen().capStyle(), Qt::RoundCap);
        QCOMPARE(f.options.wseLinePen().joinStyle(), Qt::RoundJoin);
        QVERIFY(f.model.setValue("surface", 4.0, ProfileElementModel::WidthRole));
        QCOMPARE(f.options.wseLinePen().widthF(), 4.0);
        QVERIFY(f.model.setValue("surface", int(Pattern::Dotted), ProfileElementModel::PatternRole));
        QCOMPARE(f.options.wseLinePen().style(), Qt::DotLine);
        QVERIFY(!f.model.setValue("surface", int(Pattern::Other), ProfileElementModel::PatternRole));
        QVERIFY(!f.model.setValue("surface", 0.0, ProfileElementModel::WidthRole));

        // Fills: the color keeps the opacity, the opacity keeps the color.
        const Qt::BrushStyle depthStyle = f.options.depthFillBrush().style();
        QVERIFY(f.model.setValue("depth", 0.25, ProfileElementModel::OpacityRole));
        QCOMPARE(f.options.depthFillBrush().color().alpha(), 64);
        QVERIFY(f.model.setValue("depth", QColor("#d9580d"), ProfileElementModel::ColorRole));
        QColor depth = f.options.depthFillBrush().color();
        QCOMPARE(depth.alpha(), 64);
        depth.setAlpha(255);
        QCOMPARE(depth, QColor("#d9580d"));
        QCOMPARE(f.options.depthFillBrush().style(), depthStyle);
        QVERIFY(!f.model.setValue("depth", 1.5, ProfileElementModel::OpacityRole));

        QVERIFY(f.model.setValue("depth", false, ProfileElementModel::VisibleRole));
        QVERIFY(!f.options.showDepthFill());
        QVERIFY(!f.model.setValue("ground", false, ProfileElementModel::VisibleRole));
        QVERIFY(f.model.setValue("legend", false, ProfileElementModel::VisibleRole));
        QVERIFY(!f.options.legendVisible());
        QVERIFY(f.model.setValue("cells", QColor("#333333"), ProfileElementModel::ColorRole));
        QCOMPARE(f.options.cellBoundaryColor(), QColor("#333333"));

        // The water table offers Solid and Dashed only.
        QVERIFY(f.model.setValue("table", int(Pattern::Dashed), ProfileElementModel::PatternRole));
        QVERIFY(f.groundwater.tableDashed());
        const bool before = f.groundwater.tableDashed();
        QVERIFY(!f.model.setValue("table", int(Pattern::Dotted), ProfileElementModel::PatternRole));
        QCOMPARE(f.groundwater.tableDashed(), before);
        QVERIFY(f.model.setValue("table", 3.0, ProfileElementModel::WidthRole));
        QCOMPARE(f.groundwater.tableWidth(), 3.0);
        QVERIFY(f.model.setValue("shade", 0.4, ProfileElementModel::OpacityRole));
        QCOMPARE(f.groundwater.shadingOpacity(), 0.4);
        QVERIFY(f.model.setValue("colorbar", false, ProfileElementModel::VisibleRole));
        QVERIFY(!f.groundwater.showColorBar());

        // The marker's eye is the switch it was given.
        QVERIFY(f.model.setValue("marker", false, ProfileElementModel::VisibleRole));
        QVERIFY(!f.marker);
        QVERIFY(f.model.setValue("marker", QColor("#000000"), ProfileElementModel::ColorRole));
        QCOMPARE(f.options.cursorLinePen().color(), QColor("#000000"));
    }

    /** @brief Edits elsewhere (the property tree, a saved view) reach the rows. */
    void optionEditsRefreshRows()
    {
        Fixture f;
        QSignalSpy changed(&f.model, &QAbstractItemModel::dataChanged);
        QPen pen = f.options.wseLinePen();
        pen.setColor(QColor("#123456"));
        f.options.setWseLinePen(pen);
        QVERIFY(!changed.isEmpty());
        const QModelIndex surface = f.model.indexOf("surface");
        const auto first = changed.last().at(0).value<QModelIndex>();
        const auto last = changed.last().at(1).value<QModelIndex>();
        QVERIFY(first.row() <= surface.row() && surface.row() <= last.row());
        QCOMPARE(f.model.value("surface", ProfileElementModel::ColorRole).value<QColor>(),
                 QColor("#123456"));
        changed.clear();
        f.groundwater.setShowTable(!f.groundwater.showTable());
        QVERIFY(!changed.isEmpty());
    }

    /** @brief Series rows edit the section's series by id. */
    void seriesRowsEditTheDefinition()
    {
        Fixture f;
        QVERIFY(f.model.setValue("series:s2", QColor("#d9580d"), ProfileElementModel::ColorRole));
        QCOMPARE(f.series[1].pen.color(), QColor("#d9580d"));
        QCOMPARE(f.series[0].pen.color(), QColor("#b3125e"));
        QVERIFY(f.model.setValue("series:s2", 2.5, ProfileElementModel::WidthRole));
        QCOMPARE(f.series[1].pen.widthF(), 2.5);
        QVERIFY(f.model.setValue("series:s2", false, ProfileElementModel::VisibleRole));
        QVERIFY(!f.series[1].visible);
        QVERIFY(f.model.setValue("series:s1", 0.5, ProfileElementModel::OpacityRole));
        QCOMPARE(f.series[0].opacity, 0.5);
        QVERIFY(f.model.setValue("series:s2", int(ProfileElementModel::TimeRule::Hold),
                                 ProfileElementModel::TimeRuleRole));
        QCOMPARE(f.series[1].timePolicy, TimePolicy::Hold);
        QVERIFY(f.model.setValue("series:s2", 0.5, ProfileElementModel::RangeMaxRole));
        QVERIFY(!f.model.setValue("series:s2", 0.5, ProfileElementModel::RangeMinRole));
        QVERIFY(f.model.setValue("series:s2", -1.0, ProfileElementModel::RangeMinRole));
        QCOMPARE(f.series[1].minimum, -1.0);
        QCOMPARE(f.series[1].maximum, 0.5);
        QVERIFY(f.model.setValue("series:s2", false, ProfileElementModel::AutoRangeRole));
        QVERIFY(f.series[1].customRange);
        QVERIFY(!f.model.value("series:s2", ProfileElementModel::AutoRangeRole).toBool());
        // An elevation series has no time rule or range.
        QVERIFY(!f.model.value("series:s1", ProfileElementModel::HasTimeAndRangeRole).toBool());
        QVERIFY(!f.model.setValue("series:s1", int(ProfileElementModel::TimeRule::Hold),
                                  ProfileElementModel::TimeRuleRole));
        // A series removed elsewhere leaves its row inert until the rows are rebuilt.
        f.series.removeLast();
        QVERIFY(!f.model.setValue("series:s2", QColor("#000000"), ProfileElementModel::ColorRole));
        QVERIFY(!f.model.value("series:s2", ProfileElementModel::ColorRole).isValid());
    }

    /** @brief Looks restyle the rows but not what is shown; Reset restores both. */
    void looksRestyleWithoutTouchingVisibility()
    {
        Fixture f;
        QCOMPARE(ProfileDisplayRows::meshSectionLooks(),
                 QStringList({"Standard", "Presentation", "Print"}));
        const QJsonObject standard = ProfileDisplayRows::meshSectionLook("Standard");
        QVERIFY(ProfileDisplayRows::meshSectionLook("Nope").isEmpty());
        QCOMPARE(standard.value("version").toInt(), 1);
        QVERIFY(standard.value("rows").toObject().contains("surface"));
        QVERIFY(!standard.value("rows").toObject().contains("series:s1"));
        QVERIFY(!standard.value("rows").toObject().value("surface").toObject().contains("visible"));

        // A new section draws the Standard look.
        QCOMPARE(f.model.styleOf(), standard);

        QVERIFY(f.model.setValue("depth", false, ProfileElementModel::VisibleRole));
        QString error;
        QVERIFY2(f.model.applyStyle(ProfileDisplayRows::meshSectionLook("Presentation"), &error),
                 qPrintable(error));
        QCOMPARE(f.options.wseLinePen().color(), QColor("#0b4f8a"));
        QVERIFY(!f.options.showDepthFill());
        QCOMPARE(f.series[0].pen.color(), QColor("#b3125e")); // series keep their own colors
        QVERIFY(f.model.applyStyle(ProfileDisplayRows::meshSectionLook("Print"), &error));
        QCOMPARE(f.options.wseLinePen().color(), QColor("#333333"));
        QVERIFY(f.model.applyStyle(standard, &error));
        QCOMPARE(f.model.styleOf(), standard);
        QVERIFY(!f.options.showDepthFill());

        // Reset brings back what a new section shows too.
        f.marker = false;
        QVERIFY(f.model.applyStyle(ProfileDisplayRows::meshSectionDefaults(), &error));
        QVERIFY(f.options.showDepthFill());
        QVERIFY(f.marker);
        QCOMPARE(f.model.styleOf(true), ProfileDisplayRows::meshSectionDefaults());

        // A style round-trips onto another section.
        QVERIFY(f.model.setValue("surface", QColor("#0e7c66"), ProfileElementModel::ColorRole));
        QVERIFY(f.model.setValue("table", int(Pattern::Dashed), ProfileElementModel::PatternRole));
        QVERIFY(f.model.setValue("shade", 0.3, ProfileElementModel::OpacityRole));
        const QJsonObject mine = f.model.styleOf();
        Fixture other;
        QVERIFY(other.model.applyStyle(mine, &error));
        QCOMPARE(other.model.styleOf(), mine);
        QCOMPARE(other.options.wseLinePen().color(), QColor("#0e7c66"));
    }

    /** @brief A malformed style is refused and changes nothing. */
    void malformedStylesAreRefused_data()
    {
        QTest::addColumn<QByteArray>("json");
        QTest::newRow("version") << QByteArray("{\"version\":2,\"rows\":{}}");
        QTest::newRow("no rows") << QByteArray("{\"version\":1}");
        QTest::newRow("unknown key") << QByteArray("{\"version\":1,\"rows\":{},\"extra\":1}");
        QTest::newRow("row key") << QByteArray(
            "{\"version\":1,\"rows\":{\"surface\":{\"colour\":\"#000000\"}}}");
        QTest::newRow("color") << QByteArray(
            "{\"version\":1,\"rows\":{\"surface\":{\"color\":\"not a color\"}}}");
        QTest::newRow("width") << QByteArray("{\"version\":1,\"rows\":{\"surface\":{\"width\":0}}}");
        QTest::newRow("wide") << QByteArray("{\"version\":1,\"rows\":{\"surface\":{\"width\":25}}}");
        QTest::newRow("pattern") << QByteArray(
            "{\"version\":1,\"rows\":{\"surface\":{\"pattern\":\"wavy\"}}}");
        QTest::newRow("opacity") << QByteArray(
            "{\"version\":1,\"rows\":{\"depth\":{\"opacity\":1.5}}}");
        QTest::newRow("visible") << QByteArray(
            "{\"version\":1,\"rows\":{\"depth\":{\"visible\":\"yes\"}}}");
        QTest::newRow("late fault") << QByteArray(
            "{\"version\":1,\"rows\":{\"surface\":{\"color\":\"#ff0000\"},\"depth\":{\"width\":-1}}}");
    }
    void malformedStylesAreRefused()
    {
        QFETCH(QByteArray, json);
        Fixture f;
        const QJsonObject before = f.model.styleOf(true);
        QString error;
        QVERIFY(!f.model.applyStyle(QJsonDocument::fromJson(json).object(), &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(f.model.styleOf(true), before);
    }
};

QTEST_MAIN(TestProfileElementModel)
#include "test_profileelementmodel.moc"
