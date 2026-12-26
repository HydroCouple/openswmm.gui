/**
 * @file      test_profile_groundwater_render.cpp
 * @brief     The profiles' groundwater and drawing additions (2026-12-21 profile mock): the sigma
 *            column's layers, the saturation colors, the 2D section's water table, shading and
 *            color bar, the 1D profile's surcharge band and flow chevrons, its station cursor's
 *            drag signal, the scalar picker's rows and the scalar tracks' Remove button. Each render is saved under tests/output/profile_groundwater_2026-12-21
 *            for review against the mock.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "plot/groundwatersectionpainter.h"
#include "plot/groundwatersectionstyle.h"
#include "plot/meshprofileplotoptions.h"
#include "plot/meshprofileplotwidget.h"
#include "plot/meshprofiletrackswidget.h"
#include "plot/profilebuilder.h"
#include "plot/profileplotoptions.h"
#include "plot/profileplotwidget.h"
#include "results/sigmacolumnmodel.h"
#include "ui/widgets/scalarpickerpopup.h"

#include <QDir>
#include <QImage>
#include <QLineEdit>
#include <QSignalSpy>
#include <QTest>
#include <QToolButton>
#include <QTreeView>
#include <QScrollBar>

#include <cmath>
#include <memory>

using openswmmvis::results::SigmaColumn;

namespace
{
const QString kOut = QStringLiteral(SWMMVIS_PROFILE_GW_OUTPUT);

int near(const QImage &img, const QColor &want, int tolerance, const QRect &area = {})
{
    const QRect r = area.isNull() ? img.rect() : area.intersected(img.rect());
    int count = 0;
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (std::abs(c.red() - want.red()) <= tolerance &&
                std::abs(c.green() - want.green()) <= tolerance &&
                std::abs(c.blue() - want.blue()) <= tolerance)
                ++count;
        }
    return count;
}

/*! \brief A sloping section (ground 12 m to 10 m) over an aquifer whose table sits 1.5 m down,
 *         four sigma layers wetting toward the table. */
void makeSection(MeshProfileSampler::MeshProfile &profile,
                 QVector<GroundwaterSection::Station> &stations)
{
    profile.hasResults = true;
    for (int i = 0; i <= 40; ++i) {
        ProfileSection::Sample s;
        s.chainage = i * 10.0;
        s.ground = 12.0 - 2.0 * i / 40.0;
        s.triIdx = i;
        s.cellHasSurface = true;
        s.scenePt = QPointF(s.chainage, 0.0);
        s.signedDepthNow = -1.0;
        s.signedMaxDepth = -1.0;
        profile.samples << s;
        GroundwaterSection::Station station;
        station.chainage = s.chainage;
        station.column.ground = s.ground;
        station.column.table = s.ground - 1.5;
        station.column.bed = s.ground - 6.0;
        station.column.thetaS = 0.43;
        station.column.thetaR = 0.05;
        station.column.theta = {0.12, 0.20, 0.30, 0.40};
        stations << station;
    }
}
/*! \brief Three junctions 180 m and 200 m apart; J1 1.4 m over its invert surcharges C1. */
void setUp1DProfile(ProfilePlotWidget &w, ProfilePlotOptions &options)
{
    ProfileBuilder::PathStatic path;
    const double inverts[3] = {10.0, 9.6, 9.3};
    for (int i = 0; i < 3; ++i) {
        ProfileBuilder::NodeStatic n;
        n.name = QStringLiteral("J%1").arg(i + 1);
        n.invertElev = inverts[i];
        n.maxDepth = 3.0;
        path.nodes << n;
    }
    for (int i = 0; i < 2; ++i) {
        ProfileBuilder::LinkStatic l;
        l.name = QStringLiteral("C%1").arg(i + 1);
        l.length = i == 0 ? 180.0 : 200.0;
        l.maxDepth = 0.8;
        l.circular = true;
        path.links << l;
    }
    path.chainage = ProfileBuilder::computeChainage(path.links);
    auto derived = std::make_shared<ProfileBuilder::SourceDerived>();
    derived->hglByPeriod = {{11.4, 10.3, 9.7}};
    derived->eglByPeriod = derived->hglByPeriod;
    derived->waterSurfaceByPeriod = derived->hglByPeriod;
    ProfilePlotWidget::SeriesBinding hgl;
    hgl.label = QStringLiteral("HGL");
    hgl.color = QColor(0x0A, 0x30, 0x69);
    hgl.kind = ProfileBuilder::OutputKind::HGL;
    hgl.derived = derived;
    hgl.pen = QPen(QColor(0x0A, 0x30, 0x69), 2.2);
    hgl.brush = QBrush(QColor(0x6D, 0xB3, 0xE8));
    w.setOptions(&options);
    w.resize(1000, 440);
    w.setAxisLabels(QStringLiteral("Distance (m)"), QStringLiteral("Elevation (m)"));
    w.setPath(path);
    w.setSeries({hgl});
    w.setCurrentPeriod(0);
}

/*! \brief The pixel column holding the most cursor-orange pixels; -1 without any. */
int orangeColumn(const QImage &img)
{
    int best = -1, most = 0;
    for (int x = 0; x < img.width(); ++x) {
        const int n = near(img, QColor(0xD9, 0x58, 0x0D), 25, QRect(x, 0, 1, img.height()));
        if (n > most) {
            most = n;
            best = x;
        }
    }
    return most > 50 ? best : -1;
}
} // namespace

class TestProfileGroundwaterRender : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QVERIFY(QDir().mkpath(kOut)); }

    void sigmaColumnLayersAndSaturation()
    {
        SigmaColumn c;
        c.ground = 10.0;
        c.table = 8.0;
        c.thetaS = 0.45;
        c.thetaR = 0.05;
        c.theta = {0.05, 0.25, 0.45, 0.60};
        QVERIFY(c.hasTable());
        QCOMPARE(c.layerTop(0), 10.0);
        QCOMPARE(c.layerBottom(0), 9.5);
        QCOMPARE(c.layerBottom(3), 8.0); // the last layer ends at the water table
        QCOMPARE(c.saturation(0), 0.0);
        QCOMPARE(c.saturation(1), 0.5);
        QCOMPARE(c.saturation(3), 1.0); // clamped
        QVERIFY(std::isnan(c.saturation(4)));
        c.table = SigmaColumn::nan;
        QVERIFY(!c.hasTable());
        QVERIFY(std::isnan(c.layerTop(0)));
    }

    void saturationColorsFollowTheMockRule()
    {
        GroundwaterSectionStyle style;
        style.setColorMap(GroundwaterSectionStyle::ColorMap::Blues);
        style.setRangeMin(0.0);
        style.setRangeMax(1.0);
        style.setClasses(0);
        style.setReversed(false);
        const QColor dry = style.colorFor(0.0), wet = style.colorFor(1.0);
        QVERIFY(dry != wet);
        // Five classes: values in one class share its middle color.
        style.setClasses(5);
        QCOMPARE(style.colorFor(0.05), style.colorFor(0.15));
        QVERIFY(style.colorFor(0.15) != style.colorFor(0.25));
        // Reversed swaps the ends.
        style.setClasses(0);
        style.setReversed(true);
        QCOMPARE(style.colorFor(0.0), wet);
        QCOMPARE(style.colorFor(1.0), dry);
    }

    void groundwaterRunsBetweenCellCentres()
    {
        // Three 10 m cells, two stations each (entry, exit; a break at each cell edge), the
        // table 9, 8 and 6 m, flat ground at 10 m; then a gap off the mesh and one more cell.
        QVector<GroundwaterSection::Station> stations;
        const auto add = [&](double x, int cell, double table, bool breakBefore) {
            GroundwaterSection::Station s;
            s.chainage = x;
            s.cell = cell;
            s.breakBefore = breakBefore;
            s.column.ground = 10.0;
            s.column.table = table;
            s.column.bed = 2.0;
            s.column.thetaS = 0.4;
            s.column.thetaR = 0.0;
            s.column.theta = {0.1 * (cell + 1)};
            stations << s;
        };
        add(0, 0, 9, true);
        add(10, 0, 9, false);
        add(10, 1, 8, true);
        add(20, 1, 8, false);
        add(20, 2, 6, true);
        add(30, 2, 6, false);
        GroundwaterSection::Station off; // off the mesh: no table
        off.chainage = 35;
        off.breakBefore = true;
        stations << off;
        add(40, 3, 5, true);
        add(50, 3, 5, false);
        GroundwaterSectionStyle style;
        style.setBetweenCells(GroundwaterSectionStyle::BetweenCells::CellValues);
        const auto stepped = GroundwaterSection::drawnStations(stations, style);
        QCOMPARE(stepped.size(), stations.size()); // as stored
        QCOMPARE(GroundwaterSection::tableAt(stepped, 5.0), 9.0);
        style.setBetweenCells(GroundwaterSectionStyle::BetweenCells::Interpolated);
        const auto drawn = GroundwaterSection::drawnStations(stations, style);
        // Centres at 5, 15 and 25: flat to the first, linear between, flat after the last.
        QCOMPARE(GroundwaterSection::tableAt(drawn, 2.0), 9.0);
        QCOMPARE(GroundwaterSection::tableAt(drawn, 10.0), 8.5); // the shared edge
        QCOMPARE(GroundwaterSection::tableAt(drawn, 15.0), 8.0);
        QCOMPARE(GroundwaterSection::tableAt(drawn, 20.0), 7.0);
        QCOMPARE(GroundwaterSection::tableAt(drawn, 28.0), 6.0);
        // One station per shared edge, the centres added, ground kept; a break at the gap.
        int breaks = 0;
        for (const auto &s : drawn) {
            QCOMPARE(s.column.ground, 10.0);
            breaks += s.breakBefore;
        }
        QCOMPARE(breaks, 2);
        QVERIFY(std::isnan(GroundwaterSection::tableAt(drawn, 35.0)));
        QCOMPARE(GroundwaterSection::tableAt(drawn, 45.0), 5.0);
        // The water contents run between centres too.
        for (const auto &s : drawn)
            if (s.chainage == 10.0)
                QVERIFY(std::abs(s.column.theta[0] - 0.15) < 1e-12);
    }

    void the2DSectionDrawsTheTableShadingAndColorBar()
    {
        MeshProfileSampler::MeshProfile profile;
        QVector<GroundwaterSection::Station> stations;
        makeSection(profile, stations);
        MeshProfilePlotOptions options;
        GroundwaterSectionStyle style;
        style.setColorMap(GroundwaterSectionStyle::ColorMap::DrySoilToWater);
        style.setShowColorBar(true);
        style.setColorBarInside(false);
        MeshProfilePlotWidget w;
        w.setOptions(&options);
        w.setGroundwaterStyle(&style);
        w.resize(1000, 440);
        w.setProfile(profile);
        w.setGroundwater(stations);
        w.setCursorChainage(200.0);
        QVERIFY(w.hasGroundwater());
        QCOMPARE(w.rightMargin(), GroundwaterSection::kBesideWidth); // the bar beside the plot
        QImage img(w.size(), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        w.render(&img);
        img.save(kOut + QStringLiteral("/2d_section.png"));
        // The dashed water table (#0B5CAD) runs the section's width.
        QVERIFY2(near(img, QColor(0x0B, 0x5C, 0xAD), 40) > 300,
                 "the water table line is missing");
        // The saturated zone under the table: the ramp's wet end fills it.
        QVERIFY2(near(img, style.colorFor(1.0), 12) > 2000, "the saturated zone is not shaded");
        // The bar's gutter holds the ramp.
        const QRect gutter(w.width() - GroundwaterSection::kBesideWidth, 0,
                           GroundwaterSection::kBesideWidth, w.height());
        QVERIFY2(near(img, Qt::white, 3, gutter) < gutter.width() * gutter.height() * 0.95,
                 "the color bar is missing");
        // The marker's orange (#D9580D).
        QVERIFY(near(img, QColor(0xD9, 0x58, 0x0D), 30) > 100);
    }

    void the1DProfileDrawsSurchargeAndFlow()
    {
        ProfilePlotOptions options;
        ProfilePlotWidget w;
        setUp1DProfile(w, options);
        QImage img(w.size(), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        w.render(&img);
        img.save(kOut + QStringLiteral("/1d_profile.png"));
        QVERIFY2(near(img, QColor(0xF4, 0xB6, 0xB9), 10) > 40, "no surcharge band");
        QVERIFY2(near(img, QColor(0xD1, 0x24, 0x2F), 40) > 20, "no surcharge band edge");
    }

    void the1DStylesComeFromTheDisplayOptions()
    {
        ProfilePlotOptions options;
        ProfilePlotWidget w;
        setUp1DProfile(w, options);
        const auto render = [&](const QString &name) {
            QImage img(w.size(), QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::white);
            w.render(&img);
            img.save(kOut + QStringLiteral("/") + name);
            return img;
        };
        // A loud color per element, so each is found by its pixels.
        options.setGroundLinePen(QPen(QColor(0xFF, 0x00, 0xFF), 2.0));
        options.setSurchargeFillBrush(QBrush(QColor(0x00, 0xC0, 0x00)));
        options.setSurchargeEdgePen(QPen(QColor(0x00, 0x60, 0x00), 1.0));
        options.setFlowChevronPen(QPen(QColor(0xFF, 0x80, 0x00), 2.0));
        options.setNodePillFillBrush(QBrush(QColor(0xFF, 0xF0, 0x00)));
        options.setLinkStripFillBrush(QBrush(QColor(0x00, 0xE0, 0xE0)));
        QImage img = render(QStringLiteral("1d_styled.png"));
        QVERIFY2(near(img, QColor(0xFF, 0x00, 0xFF), 30) > 200, "no ground line");
        QVERIFY2(near(img, QColor(0x00, 0xC0, 0x00), 20) > 200, "the band's fill is not styled");
        QVERIFY2(near(img, QColor(0xFF, 0x80, 0x00), 40) > 10, "the chevrons are not styled");
        QVERIFY2(near(img, QColor(0xFF, 0xF0, 0x00), 20) > 100, "the pills are not styled");
        QVERIFY2(near(img, QColor(0x00, 0xE0, 0xE0), 20) > 100, "the pipe labels are not styled");
        // And each can be turned off.
        options.setShowSurchargeBand(false);
        options.setShowFlowChevrons(false);
        options.setShowNodePills(false);
        options.setShowLinkStrip(false);
        options.setGroundLinePen(QPen(Qt::NoPen));
        img = render(QStringLiteral("1d_styled_off.png"));
        QCOMPARE(near(img, QColor(0x00, 0xC0, 0x00), 20), 0);
        QCOMPARE(near(img, QColor(0xFF, 0x80, 0x00), 40), 0);
        QCOMPARE(near(img, QColor(0xFF, 0xF0, 0x00), 20), 0);
        QCOMPARE(near(img, QColor(0x00, 0xE0, 0xE0), 20), 0);
        QCOMPARE(near(img, QColor(0xFF, 0x00, 0xFF), 30), 0);
        // The marker's look.
        options.setCursorLinePen(QPen(QColor(0x80, 0x00, 0xFF), 3.0));
        w.setStationCursorEnabled(true);
        w.setStationCursor(100.0);
        img = render(QStringLiteral("1d_styled_marker.png"));
        QVERIFY2(near(img, QColor(0x80, 0x00, 0xFF), 30) > 300, "the marker line is not styled");
    }

    void the2DGroundwaterInterpolatesBetweenCells()
    {
        // Twenty 20 m cells, two stations each with a break at every edge (as the sampler
        // gives them), the table stepping cell by cell over a sloping ground.
        MeshProfileSampler::MeshProfile profile;
        QVector<GroundwaterSection::Station> stations;
        profile.hasResults = true;
        for (int c = 0; c < 20; ++c)
            for (int end = 0; end < 2; ++end) {
                ProfileSection::Sample s;
                s.chainage = 20.0 * (c + end);
                s.ground = 12.0 - 2.0 * s.chainage / 400.0 + 0.6 * std::sin(s.chainage / 60.0);
                s.triIdx = c;
                s.breakBefore = end == 0;
                s.cellHasSurface = true;
                s.signedDepthNow = s.signedMaxDepth = -1.0;
                profile.samples << s;
                GroundwaterSection::Station st;
                st.chainage = s.chainage;
                st.breakBefore = s.breakBefore;
                st.cell = c;
                st.column.ground = s.ground;
                const double cellGround = 12.0 - 2.0 * (20.0 * c + 10.0) / 400.0;
                st.column.table = cellGround - 1.2 - 0.5 * std::sin(c / 2.5);
                st.column.bed = cellGround - 6.0;
                st.column.thetaS = 0.43;
                st.column.thetaR = 0.05;
                st.column.theta = {0.10 + 0.01 * c, 0.18, 0.28 + 0.005 * c, 0.40};
                stations << st;
            }
        MeshProfilePlotOptions options;
        GroundwaterSectionStyle style;
        MeshProfilePlotWidget w;
        w.setOptions(&options);
        w.setGroundwaterStyle(&style);
        w.resize(1000, 440);
        w.setProfile(profile);
        w.setGroundwater(stations);
        const auto render = [&](const QString &name) {
            QImage img(w.size(), QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::white);
            w.render(&img);
            img.save(kOut + QStringLiteral("/") + name);
            return img;
        };
        style.setBetweenCells(GroundwaterSectionStyle::BetweenCells::CellValues);
        render(QStringLiteral("2d_cells_stepped.png"));
        QCOMPARE(w.drawnGroundwater().size(), stations.size());
        style.setBetweenCells(GroundwaterSectionStyle::BetweenCells::Interpolated);
        const QImage img = render(QStringLiteral("2d_cells_interpolated.png"));
        QVERIFY(w.drawnGroundwater().size() > stations.size() / 2);
        // One continuous table: a single break, at the start.
        int breaks = 0;
        for (const auto &s : w.drawnGroundwater())
            breaks += s.breakBefore;
        QCOMPARE(breaks, 1);
        QVERIFY(near(img, QColor(0x0B, 0x5C, 0xAD), 40) > 300);
        // Layer lines on request.
        style.setLayerLinePen(QPen(QColor(0xFF, 0x00, 0xFF), 1.0));
        QVERIFY(near(render(QStringLiteral("2d_cells_layer_lines.png")), QColor(0xFF, 0x00, 0xFF),
                     40) > 500);
    }

    void the1DStationCursorDragsAndSignals()
    {
        ProfilePlotOptions options;
        ProfilePlotWidget w;
        setUp1DProfile(w, options);
        w.setStationCursorEnabled(true);
        QSignalSpy moved(&w, &ProfilePlotWidget::stationCursorChanged);
        w.setStationCursor(100.0);
        QCOMPARE(moved.count(), 0); // placing it from the map echoes nothing
        QCOMPARE(w.stationCursor(), 100.0);
        QVERIFY(w.stationReadout().startsWith(QStringLiteral("100")));
        QImage img(w.size(), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        w.render(&img);
        img.save(kOut + QStringLiteral("/1d_station_cursor.png"));
        const int x = orangeColumn(img);
        QVERIFY2(x > 0, "the station cursor's line is missing");
        // Drag its line 150 px right: the cursor follows and says where it is.
        const int y = w.height() / 2;
        QTest::mousePress(&w, Qt::LeftButton, {}, QPoint(x, y));
        QMouseEvent move(QEvent::MouseMove, QPointF(x + 150, y), w.mapToGlobal(QPointF(x + 150, y)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&w, &move);
        QTest::mouseRelease(&w, Qt::LeftButton, {}, QPoint(x + 150, y));
        QVERIFY(moved.count() >= 1);
        const double dragged = moved.last().first().toDouble();
        QVERIFY2(dragged > 150.0 && dragged < 380.0, qPrintable(QString::number(dragged)));
        QCOMPARE(w.stationCursor(), dragged);
    }

    void thePickerListsGroupsAndToggles()
    {
        ScalarPickerPopup picker;
        picker.setEntries({{QStringLiteral("results\nMesh2_face_depth"), QStringLiteral("Water depth"),
                            QStringLiteral("m"), {}, ScalarPickerPopup::SurfaceResults},
                           {QStringLiteral("results\nMesh2_face_gw_table_elev"),
                            QStringLiteral("Water table elevation"), QStringLiteral("m"), {},
                            ScalarPickerPopup::Groundwater},
                           {QStringLiteral("mesh-attributes\ngw.Ks"),
                            QStringLiteral("Aquifer conductivity, Ks"), QStringLiteral("mm/hr"),
                            QStringLiteral("static"), ScalarPickerPopup::Attributes}},
                          {QStringLiteral("results\nMesh2_face_depth")});
        picker.show();
        auto *view = picker.findChild<QTreeView *>(QStringLiteral("scalarList"));
        QVERIFY(view);
        // The scalar rows, as listed (under their groups).
        const auto scalarRows = [view] {
            QVector<QModelIndex> rows;
            QAbstractItemModel *m = view->model();
            for (int g = 0; g < m->rowCount(); ++g)
                for (int r = 0; r < m->rowCount(m->index(g, 0)); ++r)
                    rows << m->index(r, 0, m->index(g, 0));
            return rows;
        };
        QCOMPARE(view->model()->rowCount(), 3); // the three groups
        auto rows = scalarRows();
        QCOMPARE(rows.size(), 3);
        QModelIndex depth, ks;
        for (const auto &row : rows) {
            if (row.data().toString() == QStringLiteral("Water depth"))
                depth = row;
            if (row.data().toString() == QStringLiteral("Aquifer conductivity, Ks"))
                ks = row;
        }
        QVERIFY(depth.isValid() && ks.isValid());
        QCOMPARE(depth.data(Qt::CheckStateRole).toInt(), int(Qt::Checked)); // drawn
        QCOMPARE(ks.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        // The full name fits: the name column is as wide as the name.
        QVERIFY(view->visualRect(ks).width() >=
                view->fontMetrics().horizontalAdvance(QStringLiteral("Aquifer conductivity, Ks")) +
                    30); // and its box
        QSignalSpy toggled(&picker, &ScalarPickerPopup::toggled);
        // A click on the row's units ticks it, as on its box.
        const QRect unitsCell = view->visualRect(ks.siblingAtColumn(2));
        QVERIFY(view->viewport()->rect().contains(unitsCell)); // every row in view, unscrolled
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, unitsCell.center());
        QCOMPARE(toggled.count(), 1);
        QCOMPARE(toggled.first().at(0).toString(), QStringLiteral("mesh-attributes\ngw.Ks"));
        QCOMPARE(toggled.first().at(1).toBool(), true);
        // The host's answer only moves the ticks.
        picker.setEntries({{QStringLiteral("results\nMesh2_face_depth"), QStringLiteral("Water depth"),
                            QStringLiteral("m"), {}, ScalarPickerPopup::SurfaceResults},
                           {QStringLiteral("results\nMesh2_face_gw_table_elev"),
                            QStringLiteral("Water table elevation"), QStringLiteral("m"), {},
                            ScalarPickerPopup::Groundwater},
                           {QStringLiteral("mesh-attributes\ngw.Ks"),
                            QStringLiteral("Aquifer conductivity, Ks"), QStringLiteral("mm/hr"),
                            QStringLiteral("static"), ScalarPickerPopup::Attributes}},
                          {QStringLiteral("results\nMesh2_face_depth"),
                           QStringLiteral("mesh-attributes\ngw.Ks")});
        QCOMPARE(toggled.count(), 1);
        QCOMPARE(ks.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        // The search narrows the list by name; groups without a match leave.
        auto *search = picker.findChild<QLineEdit *>(QStringLiteral("scalarSearch"));
        QVERIFY(search);
        search->setText(QStringLiteral("conductivity"));
        QCOMPARE(scalarRows().size(), 1);
        QCOMPARE(view->model()->rowCount(), 1);
        search->setText(QStringLiteral("nothing like it"));
        QCOMPARE(scalarRows().size(), 0);
        QVERIFY(!view->isVisible());
        search->clear();
        QCOMPARE(scalarRows().size(), 3);
        QTRY_COMPARE(picker.size(), picker.sizeHint()); // the window's resize lands
        QImage img(picker.size(), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        picker.render(&img);
        img.save(kOut + QStringLiteral("/scalar_picker.png"));
        // Many long names: one scrolling list, each name whole.
        QVector<ScalarPickerPopup::Entry> many;
        for (int layer = 1; layer <= 20; ++layer)
            many.append({QStringLiteral("results\ntheta%1").arg(layer),
                         QStringLiteral("Volumetric water content, aquifer layer %1 of 20 (Richards)")
                             .arg(layer),
                         QStringLiteral("\u2013"), {}, ScalarPickerPopup::Groundwater});
        many.append({QStringLiteral("results\nhead"), QStringLiteral("Pressure head at the bed"),
                     QStringLiteral("m"), QStringLiteral("max"), ScalarPickerPopup::Groundwater});
        many.append({QStringLiteral("results\ndepth"), QStringLiteral("Water depth"),
                     QStringLiteral("m"), {}, ScalarPickerPopup::SurfaceResults});
        picker.setEntries(many, {QStringLiteral("results\ntheta3")});
        QTRY_COMPARE(picker.width(), picker.sizeHint().width()); // widened to the names
        const QModelIndex longest = scalarRows().at(1);
        QVERIFY(view->visualRect(longest).width() >=
                view->fontMetrics().horizontalAdvance(longest.data().toString()) + 30);
        QTRY_VERIFY(view->verticalScrollBar()->maximum() > 0); // past sixteen rows it scrolls
        QImage many_img(picker.size(), QImage::Format_ARGB32_Premultiplied);
        many_img.fill(Qt::white);
        picker.render(&many_img);
        many_img.save(kOut + QStringLiteral("/scalar_picker_many.png"));
        picker.hide();
    }

    void theTracksDrawAndRemove()
    {
        using namespace ProfileSection;
        Section section;
        SampledSeries s;
        s.definition.id = QStringLiteral("scalar-1");
        s.definition.label = QStringLiteral("Water depth");
        s.definition.role = SeriesRole::Scalar;
        s.definition.pen = QPen(QColor(0x1F, 0x6F, 0xB2), 1.8);
        s.descriptor.temporal = openswmmvis::io::Mesh2DResultVariable::Temporal::Reported;
        s.units = QStringLiteral("m");
        s.unitsKnown = true;
        SampledSeries a = s;
        a.definition.id = QStringLiteral("scalar-2");
        a.definition.label = QStringLiteral("Manning's n");
        a.definition.pen = QPen(QColor(0x7A, 0x5A, 0x1E), 1.8);
        a.descriptor.temporal = openswmmvis::io::Mesh2DResultVariable::Temporal::Static;
        a.units = QStringLiteral("\u2013");
        for (int i = 0; i <= 20; ++i) {
            SeriesPoint p;
            p.chainage = i * 20.0;
            p.value = 0.2 + 0.3 * std::sin(i / 3.0) * std::sin(i / 3.0);
            p.status = openswmmvis::io::Mesh2DValueStatus::Valid;
            s.points << p;
            p.value = i < 8 ? 0.035 : i < 14 ? 0.06 : 0.015;
            a.points << p;
            Sample sample;
            sample.chainage = p.chainage;
            section.samples << sample;
        }
        section.series = {s, a};
        MeshProfileTracksWidget w;
        w.resize(1000, 160);
        w.setLeftMargin(64);
        w.setRightMargin(GroundwaterSection::kBesideWidth);
        w.setSection(section);
        w.setCursorChainage(190.0);
        QCOMPARE(w.trackCount(), 2);
        QImage img(w.size(), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        w.render(&img);
        img.save(kOut + QStringLiteral("/tracks.png"));
        QVERIFY(near(img, QColor(0x1F, 0x6F, 0xB2), 30) > 100);
        QVERIFY(near(img, QColor(0x7A, 0x5A, 0x1E), 30) > 100);
        // The second track's Remove button, in the right gutter beside its box.
        QSignalSpy removed(&w, &MeshProfileTracksWidget::removeRequested);
        const QPoint button(w.width() - GroundwaterSection::kBesideWidth + 12 + 34,
                            4 + 72 + 16 + 12 + 13);
        QTest::mouseClick(&w, Qt::LeftButton, {}, button);
        QCOMPARE(removed.count(), 1);
        QCOMPARE(removed.first().first().toString(), QStringLiteral("scalar-2"));
    }
};

QTEST_MAIN(TestProfileGroundwaterRender)
#include "test_profile_groundwater_render.moc"
