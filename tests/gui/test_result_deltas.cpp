/**
 * @file      test_result_deltas.cpp
 * @brief     Result deltas (scenario management G11): the automatic baseline, the deltas of two
 *            runs in display units, the map overlay and the bar.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The project is built with the engine from site_drainage_model.inp, and its runs name their
 * writers as SWMMVis does (swmm_engine_set_run_writers): R1 run A, R2 no run, R3 run B, then a
 * run C of uncommitted changes (a run-snapshot whose parent is R3). The project, the run files,
 * the overlay renders and the light and dark captures stay in tests/output/result_deltas for
 * review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/engineobjectdescriber.h"
#include "history/resultdeltamodel.h"
#include "history/scenarioservice.h"
#include "map/resultdeltasoverlay.h"
#include "plot/gpkgrunlayer.h"
#include "scenario_fixture.h"
#include "ui/panels/resultdeltasbar.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QImage>
#include <QPainter>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>
#include <QToolButton>

#include <openswmm/engine/openswmm_output.h>

#include <cmath>

using openswmmvis::history::ResultDeltaModel;
using openswmmvis::history::Run;
using openswmmvis::history::ScenarioService;
using openswmmvis::history::State;
using openswmmvis::ui::ResultDeltasBar;
using openswmmvis::ui::ThemeManager;
using Quantity = ResultDeltaModel::Quantity;
using scenario_fixture::Edit;

namespace
{

const QString kOutput = QStringLiteral(RESULT_DELTAS_OUTPUT);

QImage render(const ResultDeltasOverlay &overlay, QSize size = {760, 420})
{
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(ThemeManager::instance()->colors().surfaceRaised);
    QPainter p(&image);
    overlay.paintOverlay(p, [](const QPointF &scene) { return QPointF(scene.x(), -scene.y()); });
    p.end();
    return image;
}

bool reddish(const QColor &c)
{
    return c.red() > c.blue() + 60;
}

bool bluish(const QColor &c)
{
    return c.blue() > c.red() + 60;
}

/// The IDs of the project's nodes or links, read through the engine as the window reads them.
QStringList idsOf(const QString &project, const QString &kind)
{
    SWMM_Engine e = swmm_engine_create();
    QStringList ids;
    if (swmm_engine_open(e, project.toUtf8().constData(), nullptr, nullptr,
                         scenario_fixture::kGeoPackagePlugin) == SWMM_OK)
        ids = openswmmvis::history::engineObjectIds(e, kind);
    swmm_engine_close(e);
    swmm_engine_destroy(e);
    return ids;
}

} // namespace

class TestResultDeltas : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void baselineIsTheNearestEarlierRun();
    void aKeptRunIsTheBaseline();
    void modelConvertsAndSortsDeltas();
    void overlayColorsRisesAndFalls();
    void barShowsTheLatestRunAgainstItsBaseline();
    void hiddenBarReadsNothing();
    void aKeptRunIsAPlotSource();
    void accessibilityAndCaptures();

private:
    /// The service on the project, after its first read.
    bool openService(ScenarioService &service);

    QString mProject;
    QString mR[4];
    QString mRunA, mRunB, mRunC;
};

void TestResultDeltas::initTestCase()
{
    QVERIFY(QDir().mkpath(kOutput));
    // The baseline a user keeps is a setting: keep this test's settings with its output.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, kOutput + "/settings");
    QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMGuiTests"));
    QCoreApplication::setApplicationName(QStringLiteral("test_result_deltas"));
    QSettings().clear();
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);

    scenario_fixture::Builder b(kOutput + QStringLiteral("/project"),
                                QStringLiteral(SCENARIO_TEST_MODEL));
    QVERIFY2(b.ok(), qPrintable(b.error()));
    QVERIFY2(b.save(), qPrintable(b.error()));
    mR[1] = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    QVERIFY2(!mR[1].isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(true), qPrintable(b.error())); // Run A

    QVERIFY2(b.save({{QStringLiteral("^(C8\\s+J8\\s+J9\\s+166\\.00\\s+)0\\.05"),
                      QStringLiteral("\\10.045")},
                     {QStringLiteral("^(C9\\s+J9\\s+J10\\s+320\\.00\\s+)0\\.05"),
                      QStringLiteral("\\10.045")}}),
             qPrintable(b.error()));
    mR[2] = b.commit(QStringLiteral("Calibrated roughness"));
    QVERIFY2(!mR[2].isEmpty(), qPrintable(b.error()));

    QVERIFY2(
        b.save({{QStringLiteral("^(C4\\s+TRAPEZOIDAL\\s+)3(\\s)"), QStringLiteral("\\14\\2")},
                {QStringLiteral("^(C5\\s+TRAPEZOIDAL\\s+)3(\\s)"), QStringLiteral("\\14\\2")}}),
        qPrintable(b.error()));
    mR[3] = b.commit(QStringLiteral("Deepen C4 and C5 to 4 ft"));
    QVERIFY2(!mR[3].isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(true), qPrintable(b.error())); // Run B

    // Uncommitted: C7 upsized.
    QVERIFY2(
        b.save({{QStringLiteral("^(C7\\s+CIRCULAR\\s+)3\\.5(\\s)"), QStringLiteral("\\14.0\\2")}}),
        qPrintable(b.error()));
    QVERIFY2(b.run(true), qPrintable(b.error())); // Run C, a run-snapshot

    mProject = b.project();
    const State state = openswmmvis::history::engine::readState(mProject);
    QVERIFY2(state.ok(), qPrintable(state.error));
    QCOMPARE(state.runs.size(), 3);
    mRunA = state.runs[0].id;
    mRunB = state.runs[1].id;
    mRunC = state.runs[2].id;
    // The runs that named their writers are kept, each at the revision it ran.
    QCOMPARE(state.runs[0].revisionId, mR[1]);
    QCOMPARE(state.runs[1].revisionId, mR[3]);
    QVERIFY(!state.runs[2].revisionId.isEmpty());
    QVERIFY(!state.revision(state.runs[2].revisionId));
    QCOMPARE(state.runs[2].parentRevisionId, mR[3]);
    QCOMPARE(state.runs[1].parentRevisionId, mR[2]);
    // The model names no writer: the runs left it as it was saved.
    QCOMPARE(state.status.baseRevisionId, mR[3]);
}

bool TestResultDeltas::openService(ScenarioService &service)
{
    QSignalSpy changed(&service, &ScenarioService::stateChanged);
    service.setProjectPath(mProject);
    return changed.wait(20000) || changed.count() > 0;
}

void TestResultDeltas::baselineIsTheNearestEarlierRun()
{
    ScenarioService service;
    QVERIFY(openService(service));
    QCOMPARE(service.state().runs.size(), 3);

    // The newest run of the working copy's line, a run of its uncommitted changes included.
    QCOMPARE(service.latestRun(), mRunC);
    // A run of uncommitted changes is compared with the newest run of the revision it started
    // from; a committed run with the nearest earlier revision that has one (R2 has none).
    QCOMPARE(service.baselineFor(mRunC), mRunB);
    QCOMPARE(service.baselineFor(mRunB), mRunA);
    QCOMPARE(service.baselineFor(mRunA), QString());
    QCOMPARE(service.baselineFor(QStringLiteral("no-such-run")), QString());
}

void TestResultDeltas::aKeptRunIsTheBaseline()
{
    ScenarioService service;
    QVERIFY(openService(service));
    const QString scenario = service.state().status.scenario;
    service.setBaselineRun(scenario, mRunA);
    QCOMPARE(service.baselineRun(scenario), mRunA);
    QCOMPARE(service.baselineFor(mRunC), mRunA);
    // A run is not its own baseline: the kept one gives way to the nearest earlier run.
    service.setBaselineRun(scenario, mRunB);
    QCOMPARE(service.baselineFor(mRunB), mRunA);
    service.setBaselineRun(scenario, {});
    QCOMPARE(service.baselineFor(mRunC), mRunB);
}

void TestResultDeltas::modelConvertsAndSortsDeltas()
{
    ResultDeltaModel model;
    QSignalSpy changed(&model, &ResultDeltaModel::changed);
    model.setQuantity(Quantity::PeakFlow);
    model.setFlowUnits(3); // CMS
    model.setRuns(QStringLiteral("c"), QStringLiteral("Run C"), QStringLiteral("a"),
                  QStringLiteral("Run A"));
    // Internal cfs; C3 and C4 are in one run only and are left out.
    model.setValues({{"C2", 5.0}, {"C1", 10.0}, {"C3", 1.0}},
                    {{"C2", 5.0}, {"C1", 12.0}, {"C4", 3.0}});
    QVERIFY(changed.count() >= 1);
    QCOMPARE(model.deltas().size(), 2);
    QCOMPARE(model.deltas()[0].id, QStringLiteral("C1"));
    QCOMPARE(model.deltas()[1].id, QStringLiteral("C2"));
    QVERIFY(std::abs(model.delta("C1")->change() - 2.0 * 0.02832) < 1e-12);
    QVERIFY(std::abs(model.maxAbsChange() - 2.0 * 0.02832) < 1e-12);
    QCOMPARE(model.changedCount(), 1);
    QCOMPARE(model.unitsText(), QStringLiteral("CMS"));
    QCOMPARE(model.title(), QStringLiteral("Peak flow change (CMS)"));
    QCOMPARE(model.subtitle(), QStringLiteral("Run C against Run A"));
    QVERIFY(!model.delta("C3"));

    // Another quantity clears the values until they are read again.
    model.setQuantity(Quantity::PeakDepth);
    QVERIFY(model.deltas().isEmpty());
    QCOMPARE(ResultDeltaModel::objectKind(Quantity::PeakDepth), QStringLiteral("node"));
    QCOMPARE(ResultDeltaModel::summaryVariable(Quantity::PeakDepth), QStringLiteral("max_depth"));
    model.setValues({{"J1", 1.0}}, {{"J1", 2.0}});
    QVERIFY(std::abs(model.delta("J1")->change() - 0.3048) < 1e-12);
    QCOMPARE(model.unitsText(), QStringLiteral("m"));

    // Flood volume as SWMM's Node Flooding Summary: ft3 to 10^6 gal in a US model.
    model.setQuantity(Quantity::FloodVolume);
    model.setFlowUnits(0);
    QCOMPARE(ResultDeltaModel::summaryVariable(Quantity::FloodVolume),
             QStringLiteral("volume_flooded"));
    model.setValues({{"J1", 0.0}}, {{"J1", 1.0e6}});
    QVERIFY(std::abs(model.delta("J1")->change() - 7.48) < 1e-9);
    QCOMPARE(model.unitsText(), QStringLiteral("10⁶ gal"));

    // Surcharge time is counted in seconds and shown in hours.
    model.setQuantity(Quantity::SurchargeHours);
    QCOMPARE(ResultDeltaModel::objectKind(Quantity::SurchargeHours), QStringLiteral("link"));
    model.setValues({{"C1", 0.0}}, {{"C1", 5400.0}});
    QVERIFY(std::abs(model.delta("C1")->change() - 1.5) < 1e-12);

    // A rounding difference is no change.
    model.setValues({{"C1", 1000.0}}, {{"C1", 1000.0000001}});
    QCOMPARE(model.changedCount(), 0);
}

void TestResultDeltas::overlayColorsRisesAndFalls()
{
    ResultDeltaModel model;
    model.setQuantity(Quantity::PeakFlow);
    model.setRuns(QStringLiteral("c"), QStringLiteral("Run C"), QStringLiteral("a"),
                  QStringLiteral("Run A"));
    model.setValues({{"UP", 1.0}, {"DOWN", 3.0}, {"SAME", 2.0}},
                    {{"UP", 3.0}, {"DOWN", 2.0}, {"SAME", 2.0}});
    ResultDeltasOverlay overlay(&model);
    // Model coordinates are pixels here: scene is (x, -y) and the render maps it back.
    overlay.setGeometry([](const QString &kind, const QString &id) -> QPolygonF {
        if (kind != QLatin1String("link"))
            return {};
        const double y = id == QLatin1String("UP") ? 60 : id == QLatin1String("DOWN") ? 120 : 180;
        return QPolygonF({QPointF(300, y), QPointF(600, y)});
    });
    overlay.setModelToScene([](const QPointF &p) { return QPointF(p.x(), -p.y()); });
    overlay.rebuild();
    QCOMPARE(overlay.shapes().size(), 3);
    // The biggest change is drawn last, on top.
    QCOMPARE(overlay.shapes().last().id, QStringLiteral("UP"));

    QVERIFY(reddish(overlay.colorFor(2.0)));
    QVERIFY(bluish(overlay.colorFor(-1.0)));
    QCOMPARE(overlay.colorFor(0.0), ThemeManager::instance()->colors().hintText);

    const QImage image = render(overlay);
    QVERIFY(image.save(kOutput + QStringLiteral("/overlay-rise-fall.png")));
    QVERIFY(reddish(image.pixelColor(450, 60)));
    QVERIFY(bluish(image.pixelColor(450, 120)));
    const QColor same = image.pixelColor(450, 180);
    QVERIFY(!reddish(same) && !bluish(same));
    // The legend is a card over the map (MapLegendCard, issue #26): the overlay leaves the
    // bottom-left corner it took empty, and paints the card where the card asks.
    const QColor background = ThemeManager::instance()->colors().surfaceRaised;
    int marked = 0;
    for (int x = 12; x < 220; x += 4)
        for (int y = 330; y < 408; y += 4)
            marked += image.pixelColor(x, y) != background;
    QCOMPARE(marked, 0);
    const QSizeF box = overlay.legendSize(QFont());
    QVERIFY(box.width() >= 200 && box.height() > 0); // the ramp alone is 200 px
    QImage legend(int(std::ceil(box.width())) + 1, int(std::ceil(box.height())) + 1,
                  QImage::Format_ARGB32_Premultiplied);
    legend.fill(background);
    QPainter painter(&legend);
    painter.setFont(QFont());
    overlay.paintLegend(painter, QPointF(0.5, 0.5));
    painter.end();
    QVERIFY(legend.save(kOutput + QStringLiteral("/legend-card-light.png")));
    int marks = 0, reds = 0, blues = 0;
    for (int x = 0; x < legend.width(); x += 2)
        for (int y = 0; y < legend.height(); y += 2) {
            const QColor at = legend.pixelColor(x, y);
            marks += at != background;
            reds += reddish(at);
            blues += bluish(at);
        }
    QVERIFY(marks > 50);
    QVERIFY(reds > 0 && blues > 0); // the ramp runs from blue to red

    // Hidden, it draws nothing and has no legend.
    overlay.setVisible(false);
    const QImage hidden = render(overlay);
    QCOMPARE(hidden.pixelColor(450, 60), background);
    QVERIFY(overlay.legendSize(QFont()).isEmpty());
}

void TestResultDeltas::barShowsTheLatestRunAgainstItsBaseline()
{
    ScenarioService service;
    QVERIFY(openService(service));
    const QString project = mProject;
    ResultDeltasBar bar;
    bar.setObjectIds([project](const QString &kind) { return idsOf(project, kind); });
    bar.setFlowUnits([] { return 0; });
    bar.setService(&service);
    bar.resize(1000, 44);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));
    ResultDeltaModel *model = bar.model();

    QCOMPARE(bar.comparedCombo()->currentData().toString(), mRunC);
    QCOMPARE(bar.baselineCombo()->currentData().toString(), mRunB);
    QVERIFY(bar.baselineCombo()->currentText().endsWith(QStringLiteral("(baseline)")));
    QVERIFY(bar.comparedCombo()->currentText().contains(QStringLiteral("with changes")));
    QTRY_VERIFY_WITH_TIMEOUT(!model->deltas().isEmpty(), 20000);
    QCOMPARE(model->subtitle(), QStringLiteral("Run C against Run B"));
    QVERIFY(model->message().isEmpty());
    // C7 was upsized: its peak flow changed.
    QVERIFY(model->delta(QStringLiteral("C7")));
    QVERIFY(model->changedCount() > 0);
    QCOMPARE(model->deltas().size(), idsOf(mProject, QStringLiteral("link")).size());

    // Another quantity reads the nodes.
    bar.quantityCombo()->setCurrentIndex(bar.quantityCombo()->findData(int(Quantity::PeakDepth)));
    QTRY_VERIFY_WITH_TIMEOUT(model->delta(QStringLiteral("J1")) != nullptr, 20000);
    QCOMPARE(model->deltas().size(), idsOf(mProject, QStringLiteral("node")).size());

    // Another baseline.
    bar.baselineCombo()->setCurrentIndex(bar.baselineCombo()->findData(mRunA));
    QCOMPARE(model->baselineRun(), mRunA);
    QTRY_VERIFY_WITH_TIMEOUT(!model->deltas().isEmpty(), 20000);
    QCOMPARE(model->subtitle(), QStringLiteral("Run C against Run A"));

    // The oldest run has nothing earlier to compare against.
    bar.comparedCombo()->setCurrentIndex(bar.comparedCombo()->findData(mRunA));
    QCOMPARE(bar.baselineCombo()->currentData().toString(), QString());
    QCOMPARE(model->message(),
             QStringLiteral("No earlier run on this line: choose a run to compare against."));

    // History › Result deltas shows the newest run against its baseline again.
    bar.showLatest();
    QCOMPARE(bar.comparedCombo()->currentData().toString(), mRunC);
    QCOMPARE(bar.baselineCombo()->currentData().toString(), mRunB);

    QSignalSpy closed(&bar, &ResultDeltasBar::closeRequested);
    bar.closeButton()->click();
    QCOMPARE(closed.count(), 1);
}

void TestResultDeltas::hiddenBarReadsNothing()
{
    ScenarioService service;
    QVERIFY(openService(service));
    ResultDeltasBar bar;
    int reads = 0;
    const QString project = mProject;
    bar.setObjectIds([&reads, project](const QString &kind) {
        ++reads;
        return idsOf(project, kind);
    });
    bar.setService(&service);
    bar.quantityCombo()->setCurrentIndex(
        bar.quantityCombo()->findData(int(Quantity::SurchargeHours)));
    QCOMPARE(reads, 0);
    QVERIFY(!bar.overlay()->isVisible());

    QSignalSpy repaint(&bar, &ResultDeltasBar::overlayChanged);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));
    QVERIFY(bar.overlay()->isVisible());
    QVERIFY(repaint.count() >= 1);
    QTRY_VERIFY_WITH_TIMEOUT(reads >= 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!bar.model()->deltas().isEmpty() || !bar.model()->message().isEmpty(),
                             20000);
    QCOMPARE(bar.model()->quantity(), Quantity::SurchargeHours);
}

void TestResultDeltas::aKeptRunIsAPlotSource()
{
    using openswmmvis::plot::GpkgRunLayer;
    using openswmmvis::plot::ObjectRef;
    using openswmmvis::plot::PlotAttribute;
    using openswmmvis::plot::SeriesData;
    // Run C was the fixture's last run: its .out is still the one beside the project.
    const GpkgRunLayer runC(mProject, mRunC, QStringLiteral("Run C"));
    QVERIFY2(runC.error().isEmpty(), qPrintable(runC.error()));
    const QByteArray outPath =
        QDir(kOutput + QStringLiteral("/project")).filePath(QStringLiteral("run.out")).toUtf8();
    SWMM_Output out = swmm_output_open(outPath.constData());
    QVERIFY(out);
    const int periods = swmm_output_get_period_count(out);
    QCOMPARE(runC.periodCount(), periods);
    QCOMPARE(runC.reportStepSeconds(), swmm_output_get_report_step(out));
    QCOMPARE(runC.flowUnits(), swmm_output_get_flow_units(out));
    QCOMPARE(runC.unitSystem(), openswmmvis::plot::UnitSystem::US);
    double start = 0.0;
    QCOMPARE(swmm_output_get_start_date(out, &start), 0);
    QVERIFY(std::abs(runC.startDateJulian() - start) < 1e-9);

    // C7's flow, period by period, as the .out has it: the same report dates and values.
    SeriesData series;
    runC.getSeriesAt(ObjectRef::forLink(QStringLiteral("C7")), PlotAttribute::LinkFlow, series);
    QVERIFY2(series.ok, qPrintable(series.errorMessage));
    QVERIFY(series.recordedReportDates);
    QCOMPARE(int(series.values.size()), periods);
    int link = -1;
    for (int i = 0; i < swmm_output_get_link_count(out) && link < 0; ++i)
        if (QLatin1String(swmm_output_get_link_id(out, i)) == QLatin1String("C7"))
            link = i;
    QVERIFY(link >= 0);
    std::vector<float> flow(static_cast<std::size_t>(periods));
    QCOMPARE(
        swmm_output_get_link_series(out, link, SWMM_OUT_LINK_FLOW, 0, periods - 1, flow.data()), 0);
    for (int p = 0; p < periods; ++p) {
        double t = 0.0;
        QCOMPARE(swmm_output_get_period_time(out, p, &t), 0);
        QVERIFY2(std::abs(series.timesJulian[std::size_t(p)] - t) < 1e-7,
                 qPrintable(QStringLiteral("period %1").arg(p)));
        QVERIFY2(std::abs(series.values[std::size_t(p)] - flow[std::size_t(p)]) <=
                     1e-5 * std::max(1.0, std::abs(double(flow[std::size_t(p)]))),
                 qPrintable(QStringLiteral("period %1").arg(p)));
    }
    swmm_output_close(out);

    // Run B, before C7 was upsized, has another series; a system series has no object.
    const GpkgRunLayer runB(mProject, mRunB, QStringLiteral("Run B"));
    SeriesData before;
    runB.getSeriesAt(ObjectRef::forLink(QStringLiteral("C7")), PlotAttribute::LinkFlow, before);
    QVERIFY2(before.ok, qPrintable(before.errorMessage));
    QVERIFY(before.values != series.values);
    QVERIFY(runB.persistenceKey() != runC.persistenceKey());
    SeriesData system;
    runB.getSeriesAt(ObjectRef::forSystem(), PlotAttribute::SystemRunoff, system);
    QVERIFY2(system.ok, qPrintable(system.errorMessage));
    QCOMPARE(int(system.values.size()), periods);

    // What a run does not keep is refused with a reason.
    QVERIFY(!runB.supportsAttribute(PlotAttribute::SystemEvapTotal));
    SeriesData wrong;
    runB.getSeriesAt(ObjectRef::forNode(QStringLiteral("J1")), PlotAttribute::LinkFlow, wrong);
    QVERIFY(!wrong.ok && !wrong.errorMessage.isEmpty());
    runB.getSeriesAt(ObjectRef::forLink(QStringLiteral("NO_SUCH_LINK")), PlotAttribute::LinkFlow,
                     wrong);
    QVERIFY(!wrong.ok && !wrong.errorMessage.isEmpty());
    const GpkgRunLayer missing(mProject, QStringLiteral("no-such-run"), QStringLiteral("Run Z"));
    QVERIFY(!missing.error().isEmpty());
}

void TestResultDeltas::accessibilityAndCaptures()
{
    // The site's network, fitted to the render, for the overlay captures.
    SWMM_Engine e = swmm_engine_create();
    QCOMPARE(swmm_engine_open(e, mProject.toUtf8().constData(), nullptr, nullptr,
                              scenario_fixture::kGeoPackagePlugin),
             SWMM_OK);
    const openswmmvis::history::ObjectDescriber describer =
        openswmmvis::history::engineObjectDescriber([e] { return e; });
    const QRectF extent = openswmmvis::history::engineNetworkSketch(e).extent();
    QVERIFY(extent.width() > 0 && extent.height() > 0);
    const double k = std::min(680.0 / extent.width(), 300.0 / extent.height());
    const auto toScene = [extent, k](const QPointF &p) {
        return QPointF(40 + (p.x() - extent.left()) * k, -(20 + (extent.bottom() - p.y()) * k));
    };

    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        const QString suffix =
            mode == ThemeManager::Mode::Light ? QStringLiteral("light") : QStringLiteral("dark");
        ScenarioService service;
        QVERIFY(openService(service));
        const QString project = mProject;
        ResultDeltasBar bar;
        bar.setObjectIds([project](const QString &kind) { return idsOf(project, kind); });
        bar.setFlowUnits([] { return 0; });
        bar.setService(&service);
        bar.resize(1000, 44);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        QTRY_VERIFY_WITH_TIMEOUT(!bar.model()->deltas().isEmpty(), 20000);
        QVERIFY(bar.grab().save(kOutput + QStringLiteral("/deltas-bar-%1.png").arg(suffix)));

        ResultDeltasOverlay *overlay = bar.overlay();
        overlay->setGeometry(describer.geometry);
        overlay->setModelToScene(toScene);
        overlay->rebuild();
        QVERIFY(!overlay->shapes().isEmpty());
        QVERIFY(render(*overlay).save(kOutput + QStringLiteral("/overlay-%1.png").arg(suffix)));

        // Names for assistive technology; keyboard reach.
        QVERIFY(!bar.comparedCombo()->accessibleName().isEmpty());
        QVERIFY(!bar.baselineCombo()->accessibleName().isEmpty());
        QVERIFY(!bar.quantityCombo()->accessibleName().isEmpty());
        QVERIFY(!bar.closeButton()->accessibleName().isEmpty());
        QVERIFY(bar.quantityCombo()->focusPolicy() & Qt::TabFocus);
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    swmm_engine_close(e);
    swmm_engine_destroy(e);
}

QTEST_MAIN(TestResultDeltas)
#include "test_result_deltas.moc"
