/**
 * @file      test_scenario_app_wiring.cpp
 * @brief     The compare views inside the main window (HydroCouple/openswmm.gui#20, S5).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A GeoPackage project with one revision and uncommitted edits (C7's roughness, J7 moved, C3
 * removed) opens in SWMMVis; the engine also reports C6 moved (it ends at J7) and the TAGS section
 * (C3's tag). History › Compare with… shows the compare bar over the map, its
 * overlay and the Changes dock; the map's selection and the changes' selection follow each other;
 * Zoom to frames a change; Side by side (G15) shows the compared revision on a second map that
 * pans, zooms and selects with the first; Revert this change puts one object back and reloads
 * the window.
 * New scenario from this run… (G9) creates a scenario at the run's revision and switches to it;
 * a run older than the history is given a revision first. Run (G11) keeps the run in the history
 * of a project whose model names no writers; Result deltas compares it with the run before it and
 * Plot vs baseline plots the selection from both runs. A commit that keeps the map view (G16)
 * offers it back when the scenario is switched to again, and the reopened window shows it.
 * Work files and the app's settings go to tests/output/scenario_app_wiring.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "project/examplesseeder.h"
#include "history/changesetmodel.h"
#include "history/resultdeltamodel.h"
#include "history/scenarioservice.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/scalebarsettings.h"
#include "map/spatialreferencesystem.h"
#include "map/scenariochangesoverlay.h"
#include "combine_fixture.h"
#include "patch_fixture.h"
#include "plot/comparisonplotmodel.h"
#include "project/projectserializer.h"
#include "control_actions_fixture.h"
#include "scenario_fixture.h"
#include "selection/selectionmanager.h"
#include "history/controlactionsmodel.h"
#include "map/controlactionlabel.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/applypatchdialog.h"
#include "ui/widgets/cursorwindowslider.h"
#include "ui/panels/controlactionspanel.h"
#include "animation/animationcontroller.h"
#include "ui/dialogs/cleanuphistorydialog.h"
#include "ui/dialogs/exportprojectdialog.h"
#include "ui/dialogs/combineintodialog.h"
#include "ui/dialogs/commitrevisiondialog.h"
#include "ui/dialogs/comparisonplotdialog.h"
#include "ui/dialogs/newscenariodialog.h"
#include "ui/dialogs/switchscenariodialog.h"
#include "ui/dialogs/updatescenariosdialog.h"
#include "history/scenariolistmodel.h"
#include "history/updateplanmodel.h"
#include "ui/theme/thememanager.h"
#include "ui/panels/follownotice.h"
#include "ui/panels/resultdeltasbar.h"
#include "ui/panels/scenariocomparebar.h"
#include "ui/panels/scenariospanel.h"
#include "ui/panels/sidebysideview.h"
#include "ui/toolbars/compacttoolbarcontroller.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_scenario.h>
#include <openswmm/engine/openswmm_spatial.h>

#include <QAbstractSlider>
#include <openswmm/engine/openswmm_geopackage.h>

#include <QAccessible>
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QStatusBar>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QtTest>

#include <algorithm>
#include <memory>

using openswmmvis::history::Change;
using openswmmvis::history::ChangeSetModel;
using openswmmvis::history::ScenarioService;
using openswmmvis::history::State;
using openswmmvis::ui::NewScenarioDialog;
using scenario_fixture::Edit;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_APP_OUTPUT);

/// Depths a load would otherwise derive from the tallest link, pinned so that removing C3 does not
/// change J3's or J4's depth (as in test_scenario_models).
QVector<Edit> pinnedDepths()
{
    const std::pair<const char *, const char *> depths[] = {
        {"J1", "3"}, {"J2", "1"}, {"J3", "2.25"}, {"J4", "4"},  {"J5", "4"},  {"J6", "4"},
        {"J7", "3"}, {"J8", "4"}, {"J9", "3"},    {"J10", "3"}, {"J11", "5"},
    };
    QVector<Edit> edits;
    for (const auto &[node, depth] : depths)
        edits.push_back({QStringLiteral("^(%1\\s+[0-9.]+\\s+)0(\\s)").arg(QLatin1String(node)),
                         QStringLiteral("\\1%1\\2").arg(QLatin1String(depth))});
    return edits;
}

QVector<Edit> workingCopyEdits()
{
    return {
        {QStringLiteral("^(C7\\s+J6\\s+J8\\s+95\\.00\\s+)0\\.016"), QStringLiteral("\\10.013")},
        {QStringLiteral("^(J7\\s+)831\\.398(\\s+)709\\.035"),
         QStringLiteral("\\1853.598\\2722.435")},
        {QStringLiteral("^C3\\s+J3\\s+J4[^\\n]*\\n"), QString()},
        {QStringLiteral("^C3\\s+CIRCULAR[^\\n]*\\n"), QString()},
        {QStringLiteral("^Link\\s+C3\\s[^\\n]*\\n"), QString()},
    };
}

QStringList changedObjects(const ChangeSetModel *model)
{
    QStringList ids;
    for (const auto &o : model->objectChanges())
        ids << o.objectKind + QLatin1Char(' ') + o.objectId;
    ids.sort();
    return ids;
}

QString describe(const QSet<SWMMObjectRef> &refs)
{
    QStringList out;
    for (const SWMMObjectRef &r : refs)
        out << QStringLiteral("%1:%2").arg(int(r.objectType)).arg(r.name);
    out.sort();
    return out.join(QLatin1Char(','));
}

} // namespace

class TestScenarioAppWiring : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void firstProjectWithHistoryArrangesThePanes();
    void scenarioManagerClosesAndReopensThePanes();
    void compareShowsBarOverlayAndDock();
    void mapAndChangesShareSelection();
    void zoomFramesAChange();
    void sideBySideKeepsTheMapsInStep();
    void swipeShowsOnePicture();
    void revertPutsOneObjectBack();
    void newScenarioFromARun();
    void newScenarioFromTheWorkingCopy();
    void newScenarioFromARunOlderThanTheHistory();
    void applyPatchFromTheHistoryMenu();
    void combineIntoFromTheHistoryMenu();
    void aRunIsKeptAndComparedWithTheRunBefore();
    void runsKeepTheirResultsInHdf5Files();
    void aViewSavedWithARevisionIsRestored();
    void aSwitchKeepsTheCurrentView();
    void followersMoveWithBaseline();
    void renameAndDeleteFromTheScenariosPane();
    void cleanUpFreesOldRevisionsAndRuns();
    void exportProjectWritesACopyThatOpens();
    void controlActionsFollowTheRunAndTheTimeSlider();
    void theHistoryExampleOpensWithItsScenarios();
    void cleanupTestCase();

private:
    /// Wait for the project window of the open file and its compare of the working copy.
    bool waitForProject();
    /// Ask the Scenarios dock for a new scenario from @p runId; the dialog that opens.
    NewScenarioDialog *openNewScenarioDialog(const QString &runId);

    SWMMVis *mWin = nullptr;
    QPointer<SWMMVisProjectWindow> mPw;
    QString mProject;
    QString mRevision;
};

void TestScenarioAppWiring::initTestCase()
{
    scenario_fixture::Builder b(kOutput + QStringLiteral("/project"),
                                QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(b.ok(), qPrintable(b.error()));
    QVERIFY2(b.save(b.outputToProject() + pinnedDepths()), qPrintable(b.error()));
    mRevision = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    QVERIFY2(!mRevision.isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(), qPrintable(b.error())); // Run A
    QVERIFY2(b.save(workingCopyEdits()), qPrintable(b.error()));
    mProject = b.project();

    // The app's settings (kept baseline runs, window state) go to the output folder, not the
    // user's, and each run starts from none.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       kOutput + QStringLiteral("/settings"));
    QSettings().clear();

    mWin = new SWMMVis(nullptr);
    mWin->resize(1400, 900);
    mWin->show();
    QVERIFY(QTest::qWaitForWindowExposed(mWin));
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, mProject)));
    QVERIFY(waitForProject());
    const QStringList changed = changedObjects(mPw->scenarioService()->changes());
    QVERIFY2(changed == QStringList({QStringLiteral("link C3"), QStringLiteral("link C6"),
                                     QStringLiteral("link C7"), QStringLiteral("node J7"),
                                     QStringLiteral("section TAGS")}),
             qPrintable(changed.join(QStringLiteral(", "))));
}

bool TestScenarioAppWiring::waitForProject()
{
    const auto ready = [this] {
        mPw = mWin->findChild<SWMMVisProjectWindow *>();
        if (!mPw || mPw->isClosing() || !mPw->modelLayer())
            return false;
        ScenarioService *service = mPw->scenarioService();
        return service->isAvailable() && !service->isBusy() && service->changes()->rowCount() > 0;
    };
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 60000)
        QTest::qWait(50);
    return ready();
}

void TestScenarioAppWiring::firstProjectWithHistoryArrangesThePanes()
{
    // The first project with history opens with the panes as the design's screen 01 shows them
    // (HydroCouple/openswmm.gui#23): Scenarios down the left, Change details down the right,
    // Changes under the map. The settings remember that it was done.
    auto *scenarios = mWin->findChild<QDockWidget *>(QStringLiteral("dockWidgetScenarios"));
    auto *changes = mWin->findChild<QDockWidget *>(QStringLiteral("dockWidgetChanges"));
    auto *details = mWin->findChild<QDockWidget *>(QStringLiteral("dockWidgetChangeDetails"));
    QVERIFY(scenarios && changes && details);
    QVERIFY(scenarios->isVisible());
    QVERIFY(changes->isVisible());
    QVERIFY(details->isVisible());
    QCOMPARE(mWin->dockWidgetArea(scenarios), Qt::LeftDockWidgetArea);
    QCOMPARE(mWin->dockWidgetArea(changes), Qt::BottomDockWidgetArea);
    QCOMPARE(mWin->dockWidgetArea(details), Qt::RightDockWidgetArea);
    QCOMPARE(mWin->corner(Qt::BottomLeftCorner), Qt::LeftDockWidgetArea);
    QCOMPARE(mWin->corner(Qt::BottomRightCorner), Qt::RightDockWidgetArea);
    QVERIFY(QSettings().value(QStringLiteral("SWMMVis::History/ScenarioDocksArranged")).toBool());

    // After that the user's layout stands: a pane the user closed stays closed when the history
    // is read again.
    changes->hide();
    QSignalSpy read(mPw->scenarioService(), &ScenarioService::stateChanged);
    mPw->scenarioService()->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(read.count() > 0 && !mPw->scenarioService()->isBusy(), 30000);
    QVERIFY(!changes->isVisible());
}

void TestScenarioAppWiring::scenarioManagerClosesAndReopensThePanes()
{
    // Screen 22: one button puts the scenario panes away with the layout they replaced, and
    // brings them back.
    auto *manager = mWin->findChild<QAction *>(QStringLiteral("actionScenarioManager"));
    QVERIFY(manager && manager->isEnabled());
    QVERIFY(manager->isChecked()); // the first project with history turned it on
    const auto dock = [this](const char *name) {
        return mWin->findChild<QDockWidget *>(QLatin1String(name));
    };
    const QList<QDockWidget *> panes = {dock("dockWidgetScenarios"), dock("dockWidgetChanges"),
                                        dock("dockWidgetChangeDetails"),
                                        dock("dockWidgetControlActions")};
    auto *logs = dock("dockWidgetLogs");
    QVERIFY(logs && !panes.contains(nullptr));
    const auto shown = [&panes] {
        return std::count_if(panes.cbegin(), panes.cend(),
                             [](const QDockWidget *d) { return d->isVisible(); });
    };

    manager->trigger();
    QCOMPARE(shown(), 0);
    QCOMPARE(mWin->corner(Qt::BottomLeftCorner), Qt::BottomDockWidgetArea);
    QCOMPARE(mWin->corner(Qt::BottomRightCorner), Qt::BottomDockWidgetArea);
    // Reading the history again does not bring them back, and a new window remembers it.
    QSignalSpy read(mPw->scenarioService(), &ScenarioService::stateChanged);
    mPw->scenarioService()->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(read.count() > 0 && !mPw->scenarioService()->isBusy(), 30000);
    QCOMPARE(shown(), 0);
    QVERIFY(manager->isEnabled());
    {
        SWMMVis next(nullptr);
        QVERIFY(!next.findChild<QAction *>(QStringLiteral("actionScenarioManager"))->isChecked());
    }

    // The layout that comes back is the one from before it was turned on.
    logs->hide();
    manager->trigger();
    QCOMPARE(shown(), 4);
    QVERIFY(mWin->tabifiedDockWidgets(panes[1]).contains(panes[3]));
    // Control actions is the tab behind Changes; Qt keeps such a tab visible, off the window.
    QTRY_VERIFY(mWin->rect().contains(panes[1]->geometry()));
    QTRY_VERIFY(!mWin->rect().intersects(panes[3]->geometry()));
    QCOMPARE(mWin->dockWidgetArea(panes[0]), Qt::LeftDockWidgetArea);
    QCOMPARE(mWin->dockWidgetArea(panes[1]), Qt::BottomDockWidgetArea);
    QCOMPARE(mWin->dockWidgetArea(panes[2]), Qt::RightDockWidgetArea);
    QCOMPARE(mWin->corner(Qt::BottomLeftCorner), Qt::LeftDockWidgetArea);
    logs->show();
    manager->trigger();
    QCOMPARE(shown(), 0);
    QVERIFY(!logs->isVisible());
    QVERIFY(QDir().mkpath(kOutput));
    QVERIFY(mWin->grab().save(kOutput + QStringLiteral("/scenario-manager-off.png")));

    logs->show();
    manager->trigger();
    QCOMPARE(shown(), 4);
    QVERIFY(mWin->tabifiedDockWidgets(panes[1]).contains(panes[3]));
    // Control actions is the tab behind Changes; Qt keeps such a tab visible, off the window.
    QTRY_VERIFY(mWin->rect().contains(panes[1]->geometry()));
    QTRY_VERIFY(!mWin->rect().intersects(panes[3]->geometry()));
    auto *tabs = mWin->findChild<openswmmvis::ui::CompactToolbarController *>();
    QVERIFY(tabs);
    tabs->setCurrentTab(QStringLiteral("history"));
    QTest::qWait(200);
    QVERIFY(mWin->grab().save(kOutput + QStringLiteral("/scenario-manager-on.png")));
    // Properties stays, in a tab behind Change details.
    QVERIFY(mWin->tabifiedDockWidgets(panes[2]).contains(
        mWin->findChild<QDockWidget *>(QStringLiteral("dockWidgetPropertiesPanel"))));
    panes[3]->hide();
    panes[1]->hide(); // as the test before left it
}

void TestScenarioAppWiring::compareShowsBarOverlayAndDock()
{
    auto *compare = mWin->findChild<QAction *>(QStringLiteral("actionCompareWith"));
    QVERIFY(compare);
    QVERIFY(compare->isEnabled());
    auto *bar = mPw->compareBar();
    QVERIFY(bar);
    QVERIFY(!bar->isVisible());
    auto *dock = mWin->findChild<QDockWidget *>(QStringLiteral("dockWidgetChanges"));
    QVERIFY(dock);
    QVERIFY(!dock->isVisible()); // closed in firstProjectWithHistoryArrangesThePanes

    compare->trigger();
    QTRY_VERIFY(bar->isVisible());
    QVERIFY(dock->isVisible());
    // Across the top of the map, over the 3D view when it is shown.
    QCOMPARE(bar->parentWidget(), static_cast<QWidget *>(mPw->canvas()));
    QCOMPARE(bar->geometry().topLeft(), QPoint(0, 0));
    QCOMPARE(bar->width(), mPw->canvas()->width());
    const auto &overlays = mPw->canvas()->overlays();
    QCOMPARE(int(std::count(overlays.begin(), overlays.end(), bar->overlay())), 1);

    // One shape per changed object on the map, the removed conduit from the patch; a section
    // has no place on the map.
    QStringList shapes;
    for (const auto &s : bar->overlay()->shapes()) {
        QVERIFY2(!s.now.isEmpty() || !s.old.isEmpty(), qPrintable(s.objectId));
        shapes << s.objectKind + QLatin1Char(' ') + s.objectId;
    }
    shapes.sort();
    QVERIFY2(shapes == QStringList({QStringLiteral("link C3"), QStringLiteral("link C6"),
                                    QStringLiteral("link C7"), QStringLiteral("node J7")}),
             qPrintable(shapes.join(QStringLiteral(", "))));

    // The bar's close button hides it; the command shows it again.
    bar->closeButton()->click();
    QTRY_VERIFY(!bar->isVisible());
    compare->trigger();
    QTRY_VERIFY(bar->isVisible());
}

void TestScenarioAppWiring::mapAndChangesShareSelection()
{
    ChangeSetModel *changes = mPw->scenarioService()->changes();
    SelectionManager *selection = mPw->selectionManager();

    selection->select(SWMMObjectRef(SWMMObjectRef::Node, QStringLiteral("J7")));
    QCOMPARE(changes->selectedKind(), QStringLiteral("node"));
    QCOMPARE(changes->selectedId(), QStringLiteral("J7"));

    changes->setSelectedObject(QStringLiteral("link"), QStringLiteral("C7"));
    QCOMPARE(describe(selection->selection()),
             describe({SWMMObjectRef(SWMMObjectRef::Link, QStringLiteral("C7"))}));

    // A removed object is not in the working copy: the map keeps its selection.
    changes->setSelectedObject(QStringLiteral("link"), QStringLiteral("C3"));
    QCOMPARE(describe(selection->selection()),
             describe({SWMMObjectRef(SWMMObjectRef::Link, QStringLiteral("C7"))}));
    QCOMPARE(changes->selectedId(), QStringLiteral("C3"));

    // An unchanged object picked on the map clears the changes' selection.
    selection->select(SWMMObjectRef(SWMMObjectRef::Node, QStringLiteral("J1")));
    QVERIFY(changes->selectedId().isEmpty());
}

void TestScenarioAppWiring::zoomFramesAChange()
{
    MapCanvas *canvas = mPw->canvas();
    QVERIFY(mPw->modelLayer()->srs() && canvas->canvasSRS());
    QCOMPARE(mPw->modelLayer()->srs()->description(), QStringLiteral("Local (ft)"));
    QVERIFY(mPw->modelLayer()->srs()->equals(*canvas->canvasSRS()));
    canvas->zoomToFullExtent();
    const double fullWidth = canvas->extent().width();
    QVERIFY(fullWidth > 0.0);
    const QPolygonF j7 = mPw->scenarioService()->changes()->describer().geometry(
        QStringLiteral("node"), QStringLiteral("J7"));
    QCOMPARE(j7.size(), 1);
    QCOMPARE(j7.first(), QPointF(853.598, 722.435));

    mPw->zoomToModelRect(QRectF(j7.first(), QSizeF(0.0, 0.0)));
    const MapExtent framed = canvas->extent();
    QVERIFY2(framed.width() < fullWidth / 2.0, qPrintable(QString::number(framed.width())));
    // The fixture has no CRS: it opens as Local (ft) from its map units (#21) and the map takes
    // it, so model and canvas coordinates agree.
    QVERIFY(framed.xMin() < j7.first().x() && j7.first().x() < framed.xMax());
    QVERIFY(framed.yMin() < j7.first().y() && j7.first().y() < framed.yMax());
}

void TestScenarioAppWiring::sideBySideKeepsTheMapsInStep()
{
    using openswmmvis::ui::SideBySideView;
    // G15: the working copy on the window's map, the compared R1 beside it on a read-only one.
    auto *bar = mPw->compareBar();
    QVERIFY(bar->isVisible());
    MapCanvas *left = mPw->canvas();
    left->zoomToFullExtent(false);
    bar->sideBySideButton()->click();
    QVERIFY(bar->isSideBySide());
    QVERIFY(bar->linkCheck()->isVisible());
    QVERIFY(!bar->ghostCheck()->isVisible());
    QVERIFY2(!bar->targetCombo()->isEnabled(), "the left map is the working copy");
    QTRY_VERIFY_WITH_TIMEOUT(mPw->sideBySideView() && mPw->sideBySideView()->rightModel(), 60000);
    SideBySideView *view = mPw->sideBySideView();
    QCOMPARE(view->revisionId(), mRevision);
    const QString folder = QFileInfo(mProject).absolutePath() +
                           QStringLiteral("/.swmmvis/compare/") + mRevision.left(12);
    QVERIFY(QFileInfo::exists(folder + QStringLiteral("/model.inp")));

    // The right half of the map, under the bar; the revision still has C3, which the working
    // copy removed.
    const QPointer<QWidget> pane(view->rightPane());
    QCOMPARE(pane->parentWidget(), static_cast<QWidget *>(left));
    QCOMPARE(pane->x(), left->width() / 2);
    QCOMPARE(pane->height(), left->height());
    QVERIFY(pane->isVisible());
    QCOMPARE(view->leftHeader()->y(), bar->height());
    // The bar stays over the right map, and each map's scale bar and legends keep to its own
    // half, above the strip of values.
    QWidget *onBar = left->childAt(QPoint(left->width() - 8, bar->height() / 2));
    QVERIFY2(onBar == bar || bar->isAncestorOf(onBar),
             onBar ? onBar->metaObject()->className() : "nothing");
    const QRect leftRoom = left->decorationRect();
    QVERIFY(leftRoom.right() < pane->x());
    QVERIFY(leftRoom.bottom() < view->strip()->y());
    QVERIFY(view->rightCanvas()->decorationRect().bottom() < view->strip()->y());
    auto *legend = left->findChild<QWidget *>(QStringLiteral("scenarioChangesLegend"));
    QVERIFY(legend && legend->isVisible());
    QVERIFY2(leftRoom.contains(legend->geometry()), qPrintable(QStringLiteral("%1,%2 %3x%4")
                                                                   .arg(legend->x())
                                                                   .arg(legend->y())
                                                                   .arg(legend->width())
                                                                   .arg(legend->height())));
    QVERIFY(view->rightModel()->linkIndex(QStringLiteral("C3")) >= 0);
    QVERIFY(mPw->modelLayer()->linkIndex(QStringLiteral("C3")) < 0);
    QVERIFY2(view->leftHeader()
                 ->findChild<QLabel *>(QStringLiteral("sideBySideLeftDetail"))
                 ->text()
                 .endsWith(QStringLiteral("uncommitted changes on R1")),
             qPrintable(view->leftHeader()
                            ->findChild<QLabel *>(QStringLiteral("sideBySideLeftDetail"))
                            ->text()));
    QCOMPARE(view->rightPane()
                 ->findChild<QLabel *>(QStringLiteral("sideBySideRightDetail"))
                 ->text()
                 .section(QStringLiteral(" · "), 0, 0),
             QStringLiteral("Imported site_drainage_model.inp"));

    // Each map draws its own side: the removed conduit on the right only, J7's old spot there.
    const auto shapesOf = [](const ScenarioChangesOverlay *overlay) {
        QStringList out;
        for (const auto &s : overlay->shapes())
            out << s.objectId;
        out.sort();
        return out.join(QLatin1Char(' '));
    };
    QCOMPARE(shapesOf(bar->overlay()), QStringLiteral("C6 C7 J7"));
    QCOMPARE(shapesOf(view->rightOverlay()), QStringLiteral("C3 C6 C7 J7"));
    for (const auto &s : view->rightOverlay()->shapes())
        if (s.objectId == QLatin1String("J7"))
            QCOMPARE(s.label, QStringLiteral("J7 before the move"));

    // The two maps stay in step: the right one shows the part of the left one beside it, and
    // the left one follows the right one.
    const auto inStep = [](const MapExtent &a, const MapExtent &b) {
        const double tolerance = 0.02 * a.width();
        return qAbs((a.xMin() + a.xMax()) - (b.xMin() + b.xMax())) / 2 < tolerance &&
               qAbs((a.yMin() + a.yMax()) - (b.yMin() + b.yMax())) / 2 < tolerance &&
               qAbs(a.width() - b.width()) < tolerance;
    };
    const auto print = [](const MapExtent &e) {
        return QStringLiteral("%1 %2 %3 %4")
            .arg(e.xMin())
            .arg(e.yMin())
            .arg(e.xMax())
            .arg(e.yMax());
    };
    MapCanvas *right = view->rightCanvas();
    QVERIFY2(inStep(right->extent(), view->leftVisibleExtent()),
             qPrintable(print(right->extent()) + QStringLiteral(" / ") +
                        print(view->leftVisibleExtent())));
    left->setExtent(MapExtent(700, 500, 1100, 800), false);
    QVERIFY2(inStep(right->extent(), view->leftVisibleExtent()),
             qPrintable(print(right->extent()) + QStringLiteral(" / ") +
                        print(view->leftVisibleExtent())));
    right->setExtent(MapExtent(800, 600, 1000, 750), false);
    QVERIFY2(inStep(view->leftVisibleExtent(), right->extent()),
             qPrintable(print(view->leftVisibleExtent()) + QStringLiteral(" / ") +
                        print(right->extent())));
    // Resized while hidden, as a theme change lays the window out again: the resize reaches
    // the view as the map is shown, before the bar is visible and before the map has fitted
    // its view to the new size. They stay in step, under the bar.
    const QSize size = left->size();
    left->hide();
    left->resize(size.width(), size.height() / 2);
    left->show();
    QVERIFY2(inStep(right->extent(), view->leftVisibleExtent()),
             qPrintable(print(right->extent()) + QStringLiteral(" / ") +
                        print(view->leftVisibleExtent())));
    onBar = left->childAt(QPoint(left->width() - 8, bar->height() / 2));
    QVERIFY2(onBar == bar || bar->isAncestorOf(onBar),
             onBar ? onBar->metaObject()->className() : "nothing");
    left->resize(size);

    // Selection: one object on both maps, and its values on both sides in the strip.
    SelectionManager *selection = mPw->selectionManager();
    ChangeSetModel *changes = mPw->scenarioService()->changes();
    auto *values = view->strip()->findChild<QLabel *>(QStringLiteral("sideBySideStripValues"));
    auto *kind = view->strip()->findChild<QLabel *>(QStringLiteral("sideBySideStripKind"));
    selection->select(SWMMObjectRef(SWMMObjectRef::Link, QStringLiteral("C7")));
    QCOMPARE(view->rightModel()->selectedElementNames(), QStringList{QStringLiteral("C7")});
    QVERIFY(kind->isVisibleTo(view->strip()));
    QCOMPARE(kind->text(), QStringLiteral("Modified"));
    QVERIFY2(values->text().contains(QLatin1String("Working copy <b>0.013</b>")) &&
                 values->text().contains(QLatin1String("R1 <b>0.016</b>")),
             qPrintable(values->text()));
    selection->select(SWMMObjectRef(SWMMObjectRef::Node, QStringLiteral("J4")));
    QCOMPARE(view->rightModel()->selectedElementNames(), QStringList{QStringLiteral("J4")});
    QCOMPARE(values->text(), QStringLiteral("The same on both sides."));

    // A click on the right map: C3 is only there, so the changes select it and the left map
    // selects nothing.
    right->zoomToFullExtent(false);
    QPolygonF c3;
    for (const auto &s : view->rightOverlay()->shapes())
        if (s.objectId == QLatin1String("C3"))
            c3 = s.old;
    QCOMPARE(c3.size(), 2);
    const QPointF middle = (c3[0] + c3[1]) / 2.0; // scene: x, -y
    int px = 0, py = 0;
    right->toPixelCoords(middle.x(), -middle.y(), px, py);
    QTest::mouseClick(right, Qt::LeftButton, {}, QPoint(px, py));
    QCOMPARE(changes->selectedId(), QStringLiteral("C3"));
    QVERIFY(selection->selection().isEmpty());
    QCOMPARE(view->rightModel()->selectedElementNames(), QStringList{QStringLiteral("C3")});
    QCOMPARE(kind->text(), QStringLiteral("Removed"));

    // Unlinked, each map pans on its own.
    bar->linkCheck()->setChecked(false);
    const MapExtent before = right->extent();
    left->setExtent(MapExtent(600, 400, 1300, 900), false);
    QCOMPARE(print(right->extent()), print(before));
    QCOMPARE(view->strip()->findChild<QLabel *>(QStringLiteral("sideBySideStripHint"))->text(),
             QStringLiteral("Pan, zoom and selection are not linked."));
    bar->linkCheck()->setChecked(true);
    QVERIFY(inStep(right->extent(), view->leftVisibleExtent()));

    // Overlay again: one map, every change on it, and the exported model is gone.
    bar->overlayButton()->click();
    QVERIFY(!mPw->sideBySideView());
    QTRY_VERIFY(!pane);
    QCOMPARE(bar->overlay()->side(), ScenarioChangesOverlay::Side::Both);
    QCOMPARE(left->decorationMargins(), QMargins());
    QCOMPARE(shapesOf(bar->overlay()), QStringLiteral("C3 C6 C7 J7"));
    QVERIFY(!QFileInfo::exists(folder));
    QVERIFY(bar->targetCombo()->isEnabled());

    // Closing the bar ends side by side too; the compare opens again as an overlay.
    bar->sideBySideButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(mPw->sideBySideView() && mPw->sideBySideView()->rightModel(), 60000);
    emit bar->closeRequested();
    QVERIFY(!mPw->sideBySideView());
    QVERIFY(!bar->isSideBySide());
    QVERIFY(!QFileInfo::exists(folder));
    mPw->showCompareBar();
    QVERIFY(bar->isVisible());
    QVERIFY(bar->overlayButton()->isChecked());
}

void TestScenarioAppWiring::swipeShowsOnePicture()
{
    using openswmmvis::ui::SideBySideView;
    // Screen 15b: the working copy left of a divider and the compared R1 right of it, as one
    // picture. Unlinked before, as the user may leave Side by side: Swipe links anyway (C4-6).
    auto *bar = mPw->compareBar();
    QVERIFY(bar->isVisible());
    MapCanvas *left = mPw->canvas();
    left->zoomToFullExtent(false);
    bar->linkCheck()->setChecked(false);
    bar->swipeButton()->click();
    QVERIFY(bar->isSwipe() && !bar->isSideBySide());
    QVERIFY(bar->linkCheck()->isVisible());
    QVERIFY(bar->linkCheck()->isChecked());
    QVERIFY(!bar->linkCheck()->isEnabled());
    QVERIFY(!bar->ghostCheck()->isVisible());
    QVERIFY2(!bar->targetCombo()->isEnabled(), "the left side is the working copy");
    QTRY_VERIFY_WITH_TIMEOUT(mPw->sideBySideView() && mPw->sideBySideView()->rightModel(), 60000);
    SideBySideView *view = mPw->sideBySideView();
    QVERIFY(view->isSwipe());
    QVERIFY(view->isLinked());
    QCOMPARE(view->revisionId(), mRevision);

    // The divider in the middle and the right map from it to the edge; badges in the top
    // corners in place of the headers, and no strip.
    QAbstractSlider *divider = view->swipeDivider();
    MapCanvas *right = view->rightCanvas();
    const QPointer<QWidget> pane(view->rightPane());
    const int w = left->width();
    QCOMPARE(divider->value(), 50);
    QCOMPARE(pane->x(), qRound(0.5 * w));
    QCOMPARE(right->width(), w - pane->x());
    QVERIFY(divider->isVisible());
    QCOMPARE(divider->x() + divider->width() / 2, pane->x());
    QVERIFY(!view->leftHeader()->isVisible());
    QVERIFY(!view->strip()->isVisible());
    auto *leftCorner = left->findChild<QLabel *>(QStringLiteral("swipeLeftBadge"));
    auto *rightCorner = left->findChild<QLabel *>(QStringLiteral("swipeRightBadge"));
    QVERIFY(leftCorner && leftCorner->isVisible() && rightCorner && rightCorner->isVisible());
    QVERIFY2(leftCorner->text().contains(QLatin1String("<b>Working copy</b>")) &&
                 leftCorner->text().contains(QLatin1String("editable")),
             qPrintable(leftCorner->text()));
    QVERIFY2(rightCorner->text().contains(QStringLiteral("<b>R1 · Baseline</b>")) &&
                 rightCorner->text().contains(QLatin1String("read-only")),
             qPrintable(rightCorner->text()));
    QCOMPARE(leftCorner->pos(), QPoint(10, bar->height() + 10));
    QCOMPARE(rightCorner->geometry().right(), w - 11);
    // The bar, the badges and the divider stay over the right map.
    QWidget *onBar = left->childAt(QPoint(w - 8, bar->height() / 2));
    QVERIFY2(onBar == bar || bar->isAncestorOf(onBar),
             onBar ? onBar->metaObject()->className() : "nothing");
    QWidget *onCorner = left->childAt(rightCorner->geometry().center());
    QVERIFY2(onCorner == rightCorner, onCorner ? onCorner->metaObject()->className() : "nothing");

    // Both maps lay their decorations out over the whole picture, below the badges, with one
    // scale bar: the change legend lies where Overlay has it, over both maps.
    QCOMPARE(left->decorationRect(), QRect(0, leftCorner->geometry().bottom() + 1, w,
                                           left->height() - leftCorner->geometry().bottom() - 1));
    QCOMPARE(right->decorationRect().translated(pane->x(), 0), left->decorationRect());
    auto *legend = left->findChild<QWidget *>(QStringLiteral("scenarioChangesLegend"));
    QVERIFY(legend && legend->isVisible());
    QVERIFY(left->decorationRect().contains(legend->geometry()));
    QWidget *onLegend = left->childAt(legend->geometry().center());
    QVERIFY2(onLegend == legend || legend->isAncestorOf(onLegend),
             onLegend ? onLegend->metaObject()->className() : "nothing");
    ScaleBarSettings *leftBar = left->scaleBarSettings();
    const ScaleBarSettings::Position position = leftBar->position();
    leftBar->setPosition(ScaleBarSettings::BottomRight);
    QCOMPARE(right->scaleBarSettings()->position(), ScaleBarSettings::BottomRight);
    leftBar->setPosition(position);
    QCOMPARE(right->scaleBarSettings()->position(), position);

    // One picture: the right map's left edge shows what the left map has under the divider, at
    // the left map's scale.
    const auto seam = [left, right, pane] {
        double lx = 0.0, ly = 0.0, rx = 0.0, ry = 0.0;
        left->toMapCoords(pane->x(), 300, lx, ly);
        right->toMapCoords(0, 300, rx, ry);
        const double pixel = left->extent().width() / left->width();
        const double rightPixel = right->extent().width() / right->width();
        if (qAbs(lx - rx) <= pixel && qAbs(ly - ry) <= pixel &&
            qAbs(rightPixel - pixel) <= 1e-3 * pixel &&
            qAbs(right->extent().xMax() - left->extent().xMax()) <= pixel)
            return QString();
        return QStringLiteral("left %1,%2 right %3,%4 pixel %5/%6")
            .arg(lx)
            .arg(ly)
            .arg(rx)
            .arg(ry)
            .arg(pixel)
            .arg(rightPixel);
    };
    QVERIFY2(seam().isEmpty(), qPrintable(seam()));
    left->setExtent(MapExtent(700, 500, 1100, 800), false);
    QVERIFY2(seam().isEmpty(), qPrintable(seam()));
    right->setExtent(MapExtent(900, 600, 1000, 750), false);
    QVERIFY2(seam().isEmpty(), qPrintable(seam()));

    // Dragged, the divider moves the right map and cuts the extent again; it stops 40 px from
    // the edge.
    const auto drag = [divider](int toX) {
        const QPoint from(divider->width() / 2, qRound(0.8 * divider->height()));
        const QPoint to(toX - divider->x(), from.y());
        const auto send = [divider](QEvent::Type type, const QPoint &at, Qt::MouseButton button,
                                    Qt::MouseButtons buttons) {
            QMouseEvent event(type, QPointF(at), QPointF(divider->mapToGlobal(at)), button, buttons,
                              Qt::NoModifier);
            QCoreApplication::sendEvent(divider, &event);
        };
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    };
    const MapExtent before = left->extent();
    drag(w / 4);
    QCOMPARE(pane->x(), w / 4);
    QCOMPARE(divider->x() + divider->width() / 2, w / 4);
    QCOMPARE(divider->value(), qRound(100.0 * (w / 4) / w));
    QCOMPARE(left->extent(), before);
    QVERIFY2(seam().isEmpty(), qPrintable(seam()));
    drag(5);
    QCOMPARE(pane->x(), 40);
    QVERIFY2(qFuzzyCompare(view->swipePosition(), 40.0 / w),
             qPrintable(QString::number(view->swipePosition())));
    QVERIFY2(seam().isEmpty(), qPrintable(seam()));

    // From the keyboard, as a slider: Right moves it 5 %, End to its limit.
    QAccessibleInterface *a11y = QAccessible::queryAccessibleInterface(divider);
    QVERIFY(a11y);
    QCOMPARE(a11y->role(), QAccessible::Slider);
    QCOMPARE(a11y->text(QAccessible::Name), QStringLiteral("Swipe position"));
    QVERIFY(divider->focusPolicy() & Qt::TabFocus);
    const int start = divider->value();
    QTest::keyClick(divider, Qt::Key_Right);
    QCOMPARE(divider->value(), start + 5);
    QVERIFY(qAbs(pane->x() - qRound((start + 5) / 100.0 * w)) <= 1);
    QCOMPARE(a11y->valueInterface()->currentValue().toInt(), start + 5);
    QTest::keyClick(divider, Qt::Key_End);
    QCOMPARE(divider->value(), divider->maximum());
    QVERIFY2(w - pane->x() >= 40 && w - pane->x() < 40 + w / 100 + 1,
             qPrintable(QString::number(pane->x())));
    QVERIFY2(seam().isEmpty(), qPrintable(seam()));
    view->setSwipePosition(0.5);
    QCOMPARE(pane->x(), qRound(0.5 * w));

    // The selection shows on both maps, as side by side.
    SelectionManager *selection = mPw->selectionManager();
    selection->select(SWMMObjectRef(SWMMObjectRef::Link, QStringLiteral("C7")));
    QCOMPARE(view->rightModel()->selectedElementNames(), QStringList{QStringLiteral("C7")});
    selection->clear();

    // Side by side and back keep the revision's map (C4-10); the link comes back unchecked
    // there, as the user left it.
    const QPointer<MapCanvas> kept(right);
    bar->sideBySideButton()->click();
    QCOMPARE(mPw->sideBySideView(), view);
    QCOMPARE(view->rightCanvas(), kept.data());
    QVERIFY(!view->isSwipe());
    QVERIFY(bar->linkCheck()->isEnabled());
    QVERIFY(!bar->linkCheck()->isChecked());
    QVERIFY(!view->isLinked());
    QCOMPARE(pane->x(), w / 2);
    QVERIFY(view->leftHeader()->isVisible() && view->strip()->isVisible());
    QVERIFY(!divider->isVisible() && !leftCorner->isVisible() && !rightCorner->isVisible());
    bar->swipeButton()->click();
    QCOMPARE(view->rightCanvas(), kept.data());
    QVERIFY(view->isSwipe() && view->isLinked());
    QVERIFY(bar->linkCheck()->isChecked() && !bar->linkCheck()->isEnabled());
    QVERIFY2(seam().isEmpty(), qPrintable(seam()));

    // Overlay ends it: one map, every change on it, the link as the user left it.
    bar->overlayButton()->click();
    QVERIFY(!mPw->sideBySideView());
    QTRY_VERIFY(!pane);
    QCOMPARE(left->decorationMargins(), QMargins());
    QCOMPARE(bar->overlay()->side(), ScenarioChangesOverlay::Side::Both);
    QVERIFY(bar->linkCheck()->isEnabled());
    QVERIFY(!bar->linkCheck()->isChecked());
    QVERIFY(left->findChild<QLabel *>(QStringLiteral("swipeLeftBadge")) == nullptr);
    QVERIFY(left->findChild<QAbstractSlider *>(QStringLiteral("swipeDivider")) == nullptr);
    bar->linkCheck()->setChecked(true);
}

void TestScenarioAppWiring::revertPutsOneObjectBack()
{
    ChangeSetModel *changes = mPw->scenarioService()->changes();
    changes->setSelectedObject(QStringLiteral("link"), QStringLiteral("C7"));
    auto *details = mWin->findChild<QDockWidget *>(QStringLiteral("dockWidgetChangeDetails"));
    QVERIFY(details);
    auto *revert = details->findChild<QPushButton *>(QStringLiteral("changeDetailsRevert"));
    QVERIFY(revert);
    QTRY_VERIFY(revert->isEnabled());

    const QPointer<SWMMVisProjectWindow> before(mPw);
    revert->click();
    // The window closes and opens the file again.
    QTRY_VERIFY_WITH_TIMEOUT(!before, 60000);
    QVERIFY(waitForProject());
    const QStringList changed = changedObjects(mPw->scenarioService()->changes());
    QVERIFY2(changed == QStringList({QStringLiteral("link C3"), QStringLiteral("link C6"),
                                     QStringLiteral("node J7"), QStringLiteral("section TAGS")}),
             qPrintable(changed.join(QStringLiteral(", "))));
}

NewScenarioDialog *TestScenarioAppWiring::openNewScenarioDialog(const QString &runId)
{
    auto *panel = mWin->findChild<openswmmvis::ui::ScenariosPanel *>();
    if (!panel)
        return nullptr;
    emit panel->newScenarioFromRunRequested(runId);
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 60000) {
        for (auto *dialog : mWin->findChildren<NewScenarioDialog *>())
            if (dialog->isVisible())
                return dialog;
        QTest::qWait(50);
    }
    return nullptr;
}

void TestScenarioAppWiring::newScenarioFromARun()
{
    const State &state = mPw->scenarioService()->state();
    QCOMPARE(state.runs.size(), 1);
    const QString runId = state.runs.first().id;
    // The engine resolves the run's revision (swmm_scn_run_revision): the one it ran.
    QCOMPARE(state.runs.first().revisionId, mRevision);
    QCOMPARE(state.status.baseRevisionId, mRevision);
    QVERIFY(state.status.dirty);

    NewScenarioDialog *dialog = openNewScenarioDialog(runId);
    QVERIFY(dialog);
    QCOMPARE(dialog->startRevision(), mRevision);
    // The run used the working copy's base, so its uncommitted changes come along unasked.
    QCOMPARE(dialog->uncommitted(), NewScenarioDialog::Uncommitted::None);
    QVERIFY(dialog->keepRunAsBaseline());
    QVERIFY(dialog->switchNow());
    dialog->findChild<QLineEdit *>(QStringLiteral("newScenarioName"))
        ->setText(QStringLiteral("Alt D"));
    dialog->findChild<QPlainTextEdit *>(QStringLiteral("newScenarioDescription"))
        ->setPlainText(QStringLiteral("detention at J6"));
    QVERIFY(dialog->createButton()->isEnabled());

    const QPointer<SWMMVisProjectWindow> before(mPw);
    dialog->createButton()->click();
    // The window closes and opens the file again, on the new scenario.
    QTRY_VERIFY_WITH_TIMEOUT(!before, 60000);
    QVERIFY(waitForProject());
    ScenarioService *service = mPw->scenarioService();
    const State &now = service->state();
    QCOMPARE(now.status.scenario, QStringLiteral("Alt D"));
    QCOMPARE(now.status.baseRevisionId, mRevision);
    QVERIFY2(now.status.dirty, "the uncommitted changes came along");
    const auto ref = std::find_if(now.refs.begin(), now.refs.end(),
                                  [](const auto &r) { return r.name == QLatin1String("Alt D"); });
    QVERIFY(ref != now.refs.end());
    QVERIFY(ref->isScenario());
    QCOMPARE(ref->revisionId, mRevision);
    QCOMPARE(ref->description, QStringLiteral("detention at J6"));
    QCOMPARE(service->baselineRun(QStringLiteral("Alt D")), runId);
}

void TestScenarioAppWiring::newScenarioFromTheWorkingCopy()
{
    // History › New scenario… without a run (HydroCouple/openswmm.gui#23): the dialog starts
    // from the working copy's revision, with no run card, and the changes come along.
    auto *action = mWin->findChild<QAction *>(QStringLiteral("actionNewScenario"));
    QVERIFY(action);
    QTRY_VERIFY(action->isEnabled());
    QVERIFY(mPw->scenarioService()->state().status.dirty);
    action->trigger();
    NewScenarioDialog *dialog = nullptr;
    const auto opened = [this, &dialog] {
        for (auto *d : mWin->findChildren<NewScenarioDialog *>())
            if (d->isVisible())
                dialog = d;
        return dialog != nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(opened(), 60000);
    QCOMPARE(dialog->windowTitle(), QStringLiteral("New scenario"));
    QVERIFY(!dialog->findChild<QFrame *>(QStringLiteral("newScenarioRun"))->isVisibleTo(dialog));
    QVERIFY(!dialog->findChild<QCheckBox *>(QStringLiteral("newScenarioKeepBaseline"))
                 ->isVisibleTo(dialog));
    QCOMPARE(dialog->startRevision(), mRevision);
    QCOMPARE(dialog->uncommitted(), NewScenarioDialog::Uncommitted::None);
    QVERIFY(!dialog->keepRunAsBaseline());
    dialog->findChild<QLineEdit *>(QStringLiteral("newScenarioName"))
        ->setText(QStringLiteral("Alt E"));
    QVERIFY(dialog->createButton()->isEnabled());

    const QPointer<SWMMVisProjectWindow> before(mPw);
    dialog->createButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(!before, 60000);
    QVERIFY(waitForProject());
    const State &now = mPw->scenarioService()->state();
    QCOMPARE(now.status.scenario, QStringLiteral("Alt E"));
    QCOMPARE(now.status.baseRevisionId, mRevision);
    QVERIFY2(now.status.dirty, "the uncommitted changes came along");
    QVERIFY(mPw->scenarioService()->baselineRun(QStringLiteral("Alt E")).isEmpty());
}

void TestScenarioAppWiring::newScenarioFromARunOlderThanTheHistory()
{
    // A project run before it had a revision: its run has none.
    scenario_fixture::Builder b(kOutput + QStringLiteral("/older"),
                                QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(b.save(b.outputToProject() + pinnedDepths()), qPrintable(b.error()));
    QVERIFY2(b.run(), qPrintable(b.error()));
    const State before = openswmmvis::history::engine::readState(b.project());
    QVERIFY2(before.ok(), qPrintable(before.error));
    QCOMPARE(before.runs.size(), 1);
    QVERIFY(before.runs.first().revisionId.isEmpty());
    QVERIFY(before.revisions.isEmpty());
    const QString runId = before.runs.first().id;

    // Opened beside the first project, in its own window, which becomes the active one.
    const QString path = QFileInfo(b.project()).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto opened = [this, path] {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path) {
                ScenarioService *s = pw->scenarioService();
                if (s->isAvailable() && !s->isBusy() && s->state().runs.size() == 1) {
                    mPw = pw;
                    return true;
                }
            }
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(opened(), 60000);

    // The run's model becomes an import revision before the dialog opens.
    NewScenarioDialog *dialog = openNewScenarioDialog(runId);
    QVERIFY(dialog);
    ScenarioService *service = mPw->scenarioService();
    const QString start = dialog->startRevision();
    QVERIFY(!start.isEmpty());
    QCOMPARE(service->state().runs.first().revisionId, start);
    QVERIFY(service->state().revision(start));
    QCOMPARE(service->state().revision(start)->kind, QStringLiteral("import"));

    // Without the switch, the scenario is named and the working copy stays.
    dialog->findChild<QLineEdit *>(QStringLiteral("newScenarioName"))
        ->setText(QStringLiteral("Alt E"));
    dialog->findChild<QCheckBox *>(QStringLiteral("newScenarioKeepBaseline"))->setChecked(false);
    dialog->findChild<QCheckBox *>(QStringLiteral("newScenarioSwitch"))->setChecked(false);
    const QPointer<SWMMVisProjectWindow> window(mPw);
    dialog->createButton()->click();
    const auto named = [service, start] {
        for (const auto &r : service->state().refs)
            if (r.name == QLatin1String("Alt E"))
                return r.revisionId == start;
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(named(), 60000);
    QVERIFY(window);
    // The first revision started Baseline, where the working copy stays.
    QCOMPARE(service->state().status.scenario, QStringLiteral("Baseline"));
    QVERIFY(service->baselineRun(QStringLiteral("Alt E")).isEmpty());
}

void TestScenarioAppWiring::applyPatchFromTheHistoryMenu()
{
    using openswmmvis::ui::ApplyPatchDialog;
    // The patch fixture: the working copy is on Alt B, and the patch conflicts at J4.
    const patch_fixture::Fixture f = patch_fixture::build(kOutput + QStringLiteral("/patch"),
                                                          QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(f.ok(), qPrintable(f.error));
    const QString path = QFileInfo(f.project).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto windowWith = [this, path](int revisions) -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path) {
                ScenarioService *s = pw->scenarioService();
                if (s->isAvailable() && !s->isBusy() && s->state().revisions.size() == revisions)
                    return pw;
            }
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(windowWith(3), 60000);
    mPw = windowWith(3);

    // History › Apply patch…: the file dialog is answered as a person would.
    bool chose = false;
    QTimer picker;
    picker.setInterval(50);
    connect(&picker, &QTimer::timeout, this, [&chose, &f] {
        for (QWidget *w : QApplication::topLevelWidgets())
            if (auto *d = qobject_cast<QFileDialog *>(w); d && d->isVisible() && !chose) {
                // Typed into the file name box: selectFile() leaves the box alone while it has
                // the focus, and the dialog then has no file to accept.
                auto *name = d->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"));
                if (!name)
                    return;
                name->setText(f.patch);
                static_cast<QDialog *>(d)->accept(); // QFileDialog makes accept() protected
                chose = !d->isVisible();
            }
    });
    picker.start();
    auto *apply = mWin->findChild<QAction *>(QStringLiteral("actionApplyPatch"));
    QVERIFY(apply);
    QTRY_VERIFY(apply->isEnabled());
    apply->trigger();
    picker.stop();
    QVERIFY(chose);

    // The dialog opens on the strict check; J4's card says where Alt B's value came from.
    const auto dialogShown = [this]() -> ApplyPatchDialog * {
        auto *d = mWin->findChild<ApplyPatchDialog *>();
        return d && d->isVisible() ? d : nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(dialogShown(), 60000);
    ApplyPatchDialog *dialog = dialogShown();
    QVERIFY(!dialog->applyButton()->isEnabled());
    auto *card = dialog->findChild<QFrame *>(QStringLiteral("applyPatchConflict"));
    QVERIFY(card);
    auto *origin = card->findChild<QLabel *>(QStringLiteral("applyPatchOrigin"));
    QTRY_VERIFY_WITH_TIMEOUT(origin->isVisibleTo(dialog), 30000);
    QCOMPARE(origin->text(), QStringLiteral("Alt B changed it in R3 (openswmm.mcp for Ada Modeler: "
                                            "Underdrain tie-in for the S3 bioretention)."));

    QTest::keyClicks(card->findChild<QLineEdit *>(QStringLiteral("applyPatchValue")),
                     QStringLiteral("4970.2"));
    QVERIFY(dialog->applyButton()->isEnabled());
    dialog->applyButton()->click();

    // Applied and committed as a patch revision on Alt B; the window loads it again.
    QTRY_VERIFY_WITH_TIMEOUT(windowWith(4), 60000);
    mPw = windowWith(4);
    const State &state = mPw->scenarioService()->state();
    const openswmmvis::history::Revision *revision = state.revision(state.status.baseRevisionId);
    QVERIFY(revision);
    QCOMPARE(revision->kind, QStringLiteral("patch"));
    QCOMPARE(state.status.scenario, QStringLiteral("Alt B"));
    QVERIFY(!state.status.dirty);
    QVector<Change> changes;
    QVERIFY(
        openswmmvis::history::engine::compare(path, f.revisions[3], revision->id, &changes).ok());
    bool j4 = false;
    for (const Change &c : changes)
        if (c.objectId == QLatin1String("J4") && c.column == QLatin1String("invert_elev")) {
            QCOMPARE(c.newValue.toDouble(), 4970.2);
            j4 = true;
        }
    QVERIFY(j4);
}

void TestScenarioAppWiring::aRunIsKeptAndComparedWithTheRunBefore()
{
    using openswmmvis::history::Run;
    // A model that names no writers: Run A at R1 (run as SWMMVis runs it), then C7 made smoother
    // and committed as R2.
    scenario_fixture::Builder b(kOutput + QStringLiteral("/recorded"),
                                QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(b.ok(), qPrintable(b.error()));
    QVERIFY2(b.save(pinnedDepths()), qPrintable(b.error()));
    const QString r1 = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    QVERIFY2(!r1.isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(true), qPrintable(b.error())); // Run A
    QVERIFY2(b.save({workingCopyEdits().first()}), qPrintable(b.error()));
    const QString r2 = b.commit(QStringLiteral("Smoother C7"));
    QVERIFY2(!r2.isEmpty(), qPrintable(b.error()));
    const State before = openswmmvis::history::engine::readState(b.project());
    QVERIFY2(before.ok(), qPrintable(before.error));
    QCOMPARE(before.runs.size(), 1);
    const QString runA = before.runs.first().id;

    const QString path = QFileInfo(b.project()).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto windowWith = [this, path](int runs) -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path) {
                ScenarioService *s = pw->scenarioService();
                if (s->isAvailable() && !s->isBusy() && s->state().runs.size() == runs)
                    return pw;
            }
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(windowWith(1), 60000);
    mPw = windowWith(1);
    QCOMPARE(mPw->scenarioService()->state().status.baseRevisionId, r2);

    // Home › Run, as a person runs it; nothing may ask a question on the way.
    QStringList dialogs;
    QTimer watch;
    watch.setInterval(20);
    connect(&watch, &QTimer::timeout, this, [&dialogs] {
        for (QWidget *w : QApplication::topLevelWidgets())
            if (auto *d = qobject_cast<QDialog *>(w); d && d->isVisible()) {
                auto *box = qobject_cast<QMessageBox *>(d);
                dialogs << d->windowTitle() + QStringLiteral(": ") +
                               (box ? box->text() : QString());
                d->reject();
            }
    });
    watch.start();
    auto *execute = mWin->findChild<QAction *>(QStringLiteral("actionExecute"));
    QVERIFY(execute);
    QTRY_VERIFY(execute->isEnabled());
    execute->trigger();
    // The run takes a second or two. Not QTRY: a failed QTRY waits twice as long again, past
    // the test function's 30 s.
    const bool kept = QTest::qWaitFor([&] { return windowWith(2) || !dialogs.isEmpty(); }, 15000);
    watch.stop();
    QVERIFY2(dialogs.isEmpty(), qPrintable(dialogs.join(QStringLiteral("; "))));
    QVERIFY2(kept, "The run was not kept in the project's history");

    // Kept at R2 in the same window, with its binary output beside the project; the model is as
    // it was.
    QCOMPARE(windowWith(2), mPw.data());
    const State &state = mPw->scenarioService()->state();
    const Run *runB = nullptr;
    for (const Run &r : state.runs)
        if (r.id != runA)
            runB = &r;
    QVERIFY(runB);
    QCOMPARE(runB->revisionId, r2);
    QVERIFY(runB->finishedAt.isValid()); // The engine stamps a run that finished.
    QVERIFY(!state.status.dirty);
    const QFileInfo project(path);
    const QFileInfo out(
        project.dir().filePath(project.completeBaseName() + QStringLiteral(".out")));
    QVERIFY2(out.isFile() && out.size() > 0, qPrintable(out.filePath()));
    const QString runBId = runB->id;

    // History › Result deltas: Run B against Run A, in place of the compare bar.
    auto *deltas = mWin->findChild<QAction *>(QStringLiteral("actionResultDeltas"));
    QVERIFY(deltas);
    QTRY_VERIFY(deltas->isEnabled());
    deltas->trigger();
    openswmmvis::ui::ResultDeltasBar *bar = mPw->resultDeltasBar();
    QVERIFY(bar);
    QTRY_VERIFY(bar->isVisible());
    QVERIFY(!mPw->compareBar()->isVisible());
    QCOMPARE(bar->parentWidget(), static_cast<QWidget *>(mPw->canvas()));
    QCOMPARE(bar->comparedCombo()->currentData().toString(), runBId);
    QCOMPARE(bar->baselineCombo()->currentData().toString(), runA);
    QTRY_VERIFY_WITH_TIMEOUT(bar->model()->changedCount() > 0, 30000);
    QCOMPARE(bar->model()->subtitle(), QStringLiteral("Run B against Run A"));
    QVERIFY(bar->model()->delta(QStringLiteral("C7")));

    // History › Plot vs baseline: C7's flow from both runs, Run A the baseline.
    mPw->selectionManager()->select(SWMMObjectRef(SWMMObjectRef::Link, QStringLiteral("C7")));
    auto *plot = mWin->findChild<QAction *>(QStringLiteral("actionPlotVsBaseline"));
    QVERIFY(plot);
    QTRY_VERIFY(plot->isEnabled());
    plot->trigger();
    auto *dialog = mWin->findChild<openswmmvis::ui::ComparisonPlotDialog *>();
    QVERIFY(dialog);
    QTRY_VERIFY(dialog->isVisible());
    const openswmmvis::plot::ComparisonPlotModel *model = dialog->model();
    const auto source = [model](const QString &run) {
        for (int i = 0; i < model->runSourceCount(); ++i)
            if (const auto &layer = model->runSource(i).layer;
                layer && layer->persistenceKey().endsWith(QLatin1Char('#') + run))
                return i;
        return -1;
    };
    const int a = source(runA);
    const int bIndex = source(runBId);
    QVERIFY(a >= 0);
    QVERIFY(bIndex >= 0);
    QCOMPARE(model->baselineRunIndex(), a);
    QStringList plotted;
    for (int i = 0; i < model->seriesCount(); ++i) {
        const auto &spec = model->spec(i);
        if (spec.runIndex == a || spec.runIndex == bIndex)
            plotted << QStringLiteral("%1 %2 %3")
                           .arg(spec.runIndex == a ? QStringLiteral("A") : QStringLiteral("B"),
                                spec.objectRef.name)
                           .arg(int(spec.attribute));
    }
    plotted.sort();
    const int flow = int(openswmmvis::plot::PlotAttribute::LinkFlow);
    QCOMPARE(plotted, QStringList({QStringLiteral("A C7 %1").arg(flow),
                                   QStringLiteral("B C7 %1").arg(flow)}));
}

void TestScenarioAppWiring::combineIntoFromTheHistoryMenu()
{
    using openswmmvis::ui::CombineIntoDialog;
    // The combine fixture: Alt A is open, and combining it into Baseline conflicts at C4.
    const combine_fixture::Fixture f = combine_fixture::build(kOutput + QStringLiteral("/combine"),
                                                              QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(f.ok(), qPrintable(f.error));
    const QString path = QFileInfo(f.project).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto windowOn = [this, path](const QString &scenario,
                                       int revisions) -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path) {
                ScenarioService *s = pw->scenarioService();
                if (s->isAvailable() && !s->isBusy() && s->state().revisions.size() == revisions &&
                    s->state().status.scenario == scenario)
                    return pw;
            }
        return nullptr;
    };
    const QString altA = QStringLiteral("Alt A"), baseline = QStringLiteral("Baseline");
    QTRY_VERIFY_WITH_TIMEOUT(windowOn(altA, 5), 60000);
    mPw = windowOn(altA, 5);
    auto *combine = mWin->findChild<QAction *>(QStringLiteral("actionCombineInto"));
    QVERIFY(combine);
    QTRY_VERIFY(combine->isEnabled());

    // The dialog switches to Baseline and combines Alt A into it; C4 waits for an answer.
    const auto planned = [this]() -> CombineIntoDialog * {
        auto *d = mWin->findChild<CombineIntoDialog *>();
        return d && d->isVisible() && d->findChild<QFrame *>(QStringLiteral("combineConflict"))
                   ? d
                   : nullptr;
    };
    combine->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(planned(), 60000);
    CombineIntoDialog *dialog = planned();
    QCOMPARE(dialog->findChild<QLabel *>(QStringLiteral("combineTitle"))->text(),
             QStringLiteral("Combine Alt A into Baseline"));
    QCOMPARE(dialog->selectedObject(), QStringLiteral("C4"));
    QVERIFY(!dialog->combineButton()->isEnabled());
    auto *origin = dialog->findChild<QLabel *>(QStringLiteral("combineOrigin"));
    QTRY_VERIFY_WITH_TIMEOUT(origin->text().contains(QLatin1String("Alt A changed it in R3")),
                             30000);
    QCOMPARE(origin->text(),
             QStringLiteral("Baseline changed it in R2 (Ada Modeler: Calibrate roughness). Alt A "
                            "changed it in R3 (Ada Modeler: Upsize C4 and C9)."));
    QCOMPARE(openswmmvis::history::engine::readState(path).status.scenario, baseline);

    // Cancel goes back to Alt A, discarding the merge; nothing was committed.
    dialog->reject();
    QTRY_VERIFY_WITH_TIMEOUT(windowOn(altA, 5), 60000);
    mPw = windowOn(altA, 5);
    QCOMPARE(openswmmvis::history::engine::merge(path, {}, nullptr).code,
             int(SWMM_SCN_ERR_NOT_FOUND));

    // Again, taking Alt A's roughness: Baseline gains a merge revision and the window loads it.
    QTRY_VERIFY(combine->isEnabled());
    combine->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(planned(), 60000);
    dialog = planned();
    dialog->findChild<QFrame *>(QStringLiteral("combineConflict"))
        ->findChild<QRadioButton *>(QStringLiteral("combineTake"))
        ->click();
    QVERIFY(dialog->combineButton()->isEnabled());
    dialog->combineButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(windowOn(baseline, 6), 60000);
    mPw = windowOn(baseline, 6);
    const State &state = mPw->scenarioService()->state();
    const openswmmvis::history::Revision *merge = state.revision(state.status.baseRevisionId);
    QVERIFY(merge);
    QCOMPARE(merge->kind, QStringLiteral("merge"));
    QCOMPARE(merge->parents, (QStringList{f.revisions[4], f.revisions[5]}));
    QVERIFY(!state.status.dirty);
}

// Scenario Manager › Keep run results in › HDF5 files: each run has its own 2D file, one map layer
// follows the newest run, and an earlier run's results open from its menu.
void TestScenarioAppWiring::runsKeepTheirResultsInHdf5Files()
{
    using openswmmvis::history::engine::runSurfaceFile;
    const QString dir = kOutput + QStringLiteral("/hdf5_results");
    QDir(dir).removeRecursively();
    scenario_fixture::Builder b(dir, QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(
        b.save({{QStringLiteral("^\\[REPORT\\]\n"),
                 QStringLiteral("[2D_OPTIONS]\nINTEGRATOR EXPLICIT\nREPORT_2D YES\n"
                                "OUTPUT_FILE model.2d.h5\n\n[2D_VERTICES]\n0 0 4900\n10 0 4900\n"
                                "10 10 4900\n0 10 4900\n\n[2D_TRIANGLES]\n0 1 2 0.03 0.5\n"
                                "0 2 3 0.03 0.5\n\n[REPORT]\n")}}),
        qPrintable(b.error()));
    const QString base = b.commit(QStringLiteral("With a mesh"));
    QVERIFY2(!base.isEmpty(), qPrintable(b.error()));
    const QString path = QFileInfo(b.project()).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto windowWith = [this, path](int runs) -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path &&
                pw->scenarioService()->isAvailable() && !pw->scenarioService()->isBusy() &&
                pw->scenarioService()->state().runs.size() == runs)
                return pw;
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(windowWith(0), 60000);
    mPw = windowWith(0);

    // The setting is the project's: saved with it, off unless chosen.
    auto *menu = mWin->findChild<QMenu *>(QStringLiteral("menuKeepRunResults"));
    auto *hdf5 = mWin->findChild<QAction *>(QStringLiteral("actionRunResultsInHdf5"));
    QVERIFY(menu && hdf5);
    QTRY_VERIFY(menu->isEnabled());
    QVERIFY(!hdf5->isChecked());
    hdf5->trigger();
    QVERIFY(mPw->hasChanges());
    // So are the further results to keep.
    auto *more = mWin->findChild<QAction *>(QStringLiteral("actionMoreRunResults"));
    QVERIFY(more && more->isEnabled());
    more->trigger();
    auto *keepMore = mWin->findChild<QDialog *>(QStringLiteral("moreRunResultsDialog"));
    QVERIFY(keepMore);
    keepMore->findChild<QCheckBox *>(QStringLiteral("moreRunResults_INFLOWS"))->click();
    keepMore->findChild<QPushButton *>(QStringLiteral("moreRunResultsOk"))->click();
    QCOMPARE(mPw->property("moreRunResults").toStringList(),
             QStringList{QStringLiteral("INFLOWS")});
    QString error;
    QVERIFY2(mPw->save(&error), qPrintable(error));
    QFile settings(ProjectSerializer::sidecarPathFor(path));
    QVERIFY(settings.open(QIODevice::ReadOnly));
    const QByteArray saved = settings.readAll();
    QVERIFY(saved.contains("\"hdf5RunResults\": true"));
    QVERIFY(saved.contains("moreRunResults") && saved.contains("INFLOWS"));

    const auto surfaceLayers = [this] {
        QStringList files;
        for (OpenSWMMVisLayer *layer : mPw->canvas()->layers())
            if (const QString file = layer->property("snoopy_h5_path").toString(); !file.isEmpty())
                files << QFileInfo(file).absoluteFilePath();
        return files;
    };
    QTimer watch; // the second run replaces the .out: yes
    watch.setInterval(20);
    connect(&watch, &QTimer::timeout, this, [] {
        for (QWidget *w : QApplication::topLevelWidgets())
            if (auto *box = qobject_cast<QMessageBox *>(w); box && box->isVisible())
                if (auto *yes = box->button(QMessageBox::Yes))
                    yes->click();
    });
    watch.start();
    auto *execute = mWin->findChild<QAction *>(QStringLiteral("actionExecute"));
    QStringList runs;
    for (int run = 1; run <= 2; ++run) {
        QTRY_VERIFY(execute->isEnabled());
        execute->trigger();
        QVERIFY(QTest::qWaitFor([&] { return windowWith(run) != nullptr; }, 15000));
        for (const auto &r : mPw->scenarioService()->state().runs)
            if (!runs.contains(r.id))
                runs << r.id;
        QCOMPARE(runs.size(), run);
        const QString file = runSurfaceFile(path, runs.last());
        QVERIFY(QFileInfo(file).size() > 0);
        QTRY_COMPARE(surfaceLayers(), QStringList{QFileInfo(file).absoluteFilePath()});
    }
    QVERIFY(!mPw->scenarioService()->state().status.dirty);
    for (const auto &r : mPw->scenarioService()->state().runs)
        QCOMPARE(r.revisionId, base); // the Scenarios pane lists them there
    QVERIFY(!QFileInfo::exists(dir + QStringLiteral("/model.2d.h5")));
    const SWMM_Gpkg kept = swmm_gpkg_open(path.toUtf8().constData());
    QVERIFY(kept);
    const int count = swmm_gpkg_result_ts_count(kept, runs.last().toUtf8().constData(), "NODE",
                                                "J1", "inflow_runoff");
    swmm_gpkg_close(kept);
    QVERIFY(count > 0);

    // The first run's 2D results, from its menu, beside the newest run's.
    auto *scenarios = mWin->findChild<openswmmvis::ui::ScenariosPanel *>();
    QVERIFY(scenarios);
    std::unique_ptr<QMenu> runMenu(scenarios->createRunMenu(runs.first(), nullptr));
    QAction *show = nullptr;
    for (QAction *a : runMenu->actions())
        if (a->text() == QStringLiteral("Show 2D results on the map"))
            show = a;
    QVERIFY(show);
    show->trigger();
    QTRY_COMPARE(surfaceLayers().size(), 2);
    QVERIFY(
        surfaceLayers().contains(QFileInfo(runSurfaceFile(path, runs.first())).absoluteFilePath()));
    QVERIFY(mWin->grab().save(kOutput + QStringLiteral("/24-hdf5-results.png")));
}

void TestScenarioAppWiring::aViewSavedWithARevisionIsRestored()
{
    using openswmmvis::history::Attachment;
    using openswmmvis::ui::CommitRevisionDialog;
    using openswmmvis::ui::SwitchScenarioDialog;
    // G16: Alt A, from Baseline's R1, with C7's roughness changed and not committed.
    scenario_fixture::Builder b(kOutput + QStringLiteral("/view"),
                                QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(b.ok(), qPrintable(b.error()));
    QVERIFY2(b.save(patch_fixture::pinnedDepths()), qPrintable(b.error()));
    const QString r1 = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    QVERIFY2(!r1.isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.createScenario(QStringLiteral("Alt A"), r1, QStringLiteral("upsized trunk")) &&
                 b.switchTo(QStringLiteral("Alt A"), b.text()),
             qPrintable(b.error()));
    QVERIFY2(b.save({combine_fixture::roughness("C7\\s+J6\\s+J8\\s+95\\.00", "0\\.016", "0.013")}),
             qPrintable(b.error()));
    const QString path = QFileInfo(b.project()).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto windowOn = [this, path](const QString &scenario,
                                       int revisions) -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path) {
                ScenarioService *s = pw->scenarioService();
                if (s->isAvailable() && !s->isBusy() && s->state().revisions.size() == revisions &&
                    s->state().status.scenario == scenario)
                    return pw;
            }
        return nullptr;
    };
    const QString altA = QStringLiteral("Alt A"), baseline = QStringLiteral("Baseline");
    QTRY_VERIFY_WITH_TIMEOUT(windowOn(altA, 1), 60000);
    mPw = windowOn(altA, 1);
    QVERIFY(mPw->scenarioService()->state().status.dirty);

    // The map shows part of the network; that is the view the commit keeps.
    mPw->canvas()->setExtent(MapExtent(900, 560, 1100, 700), false);
    const MapExtent kept = mPw->canvas()->extent();
    QVERIFY(kept.isValid());

    auto *commitAction = mWin->findChild<QAction *>(QStringLiteral("actionCommitRevision"));
    QVERIFY(commitAction);
    QTRY_VERIFY(commitAction->isEnabled());
    commitAction->trigger();
    const auto commitDialog = [this]() -> CommitRevisionDialog * {
        for (auto *d : mWin->findChildren<CommitRevisionDialog *>())
            if (d->isVisible())
                return d;
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(commitDialog(), 60000);
    CommitRevisionDialog *commit = commitDialog();
    auto *save = commit->findChild<QCheckBox *>(QStringLiteral("commitSaveView"));
    QVERIFY(save->isVisibleTo(commit));
    QVERIFY2(!save->isChecked(), "unchecked the first time");
    QVERIFY2(commit->findChild<QLabel *>(QStringLiteral("commitViewHint"))
                 ->text()
                 .contains(QLatin1String("and the map extent")),
             qPrintable(commit->findChild<QLabel *>(QStringLiteral("commitViewHint"))->text()));
    save->setChecked(true);
    commit->findChild<QLineEdit *>(QStringLiteral("commitSummary"))
        ->setText(QStringLiteral("Smoother C7"));
    commit->commitButton()->click();

    // R2 keeps the view; the next commit dialog starts checked.
    QTRY_VERIFY_WITH_TIMEOUT(
        windowOn(altA, 2) && !windowOn(altA, 2)->scenarioService()->state().status.dirty, 60000);
    const QString r2 = mPw->scenarioService()->state().status.baseRevisionId;
    const auto viewsOf = [path](const QString &revision) {
        QVector<Attachment> found;
        openswmmvis::history::engine::attachments(path, revision, QStringLiteral("view"), &found);
        return found;
    };
    QTRY_COMPARE_WITH_TIMEOUT(viewsOf(r2).size(), 1, 30000);
    const QVector<Attachment> attachments = viewsOf(r2);
    const QJsonObject saved =
        QJsonDocument::fromJson(attachments.front().content.toUtf8()).object();
    const QJsonArray savedExtent =
        saved.value(QStringLiteral("canvas")).toObject().value(QStringLiteral("extent")).toArray();
    QCOMPARE(savedExtent.size(), 4);
    QCOMPARE(savedExtent.at(0).toDouble(), kept.xMin());
    QCOMPARE(savedExtent.at(3).toDouble(), kept.yMax());
    QCOMPARE(attachments.front().actor, mPw->scenarioService()->state().revision(r2)->author);
    QVERIFY(QSettings().value(QStringLiteral("SWMMVis::History/SaveViewWithRevision")).toBool());

    // Baseline's R1 gets a view too, framing the other end of the network.
    QJsonObject other = saved;
    QJsonObject otherCanvas = other.value(QStringLiteral("canvas")).toObject();
    otherCanvas.insert(QStringLiteral("extent"), QJsonArray{1200, 400, 1400, 520});
    other.insert(QStringLiteral("canvas"), otherCanvas);
    QVERIFY(openswmmvis::history::engine::attach(
                path, r1, QStringLiteral("view"),
                QString::fromUtf8(QJsonDocument(other).toJson(QJsonDocument::Compact)),
                {QStringLiteral("Grace Hydro"), {}, QStringLiteral("test_scenario_app_wiring")})
                .ok());

    const auto switchDialog = [this]() -> SwitchScenarioDialog * {
        for (auto *d : mWin->findChildren<SwitchScenarioDialog *>())
            if (d->isVisible())
                return d;
        return nullptr;
    };
    const auto shows = [](const MapExtent &a, const MapExtent &b) {
        return qAbs(a.xMin() - b.xMin()) < 1e-6 && qAbs(a.yMin() - b.yMin()) < 1e-6 &&
               qAbs(a.xMax() - b.xMax()) < 1e-6 && qAbs(a.yMax() - b.yMax()) < 1e-6;
    };
    const auto print = [](const MapExtent &e) {
        return QStringLiteral("%1 %2 %3 %4")
            .arg(e.xMin())
            .arg(e.yMin())
            .arg(e.xMax())
            .arg(e.yMax());
    };
    auto *switchAction = mWin->findChild<QAction *>(QStringLiteral("actionSwitchScenario"));
    QVERIFY(switchAction);

    // Saved, then panned: a pan is no unsaved change, so the switch saves nothing itself. Switch
    // to Baseline and leave its view unchecked: the map stays where it is (the project settings
    // still hold the committed view).
    mWin->findChild<QAction *>(QStringLiteral("actionSave"))->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(!mPw->hasChanges(), 30000);
    mPw->canvas()->setExtent(MapExtent(950, 600, 1050, 680), false);
    QVERIFY(!mPw->hasChanges());
    const MapExtent current = mPw->canvas()->extent();
    QVERIFY(!shows(current, kept));
    QTRY_VERIFY(switchAction->isEnabled());
    switchAction->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(switchDialog(), 60000);
    SwitchScenarioDialog *dialog = switchDialog();
    dialog->setScenario(baseline);
    auto *restore = dialog->findChild<QCheckBox *>(QStringLiteral("switchRestoreView"));
    QTRY_VERIFY_WITH_TIMEOUT(restore->isVisibleTo(dialog), 30000);
    QCOMPARE(restore->text(), QStringLiteral("&Restore the view saved with R1"));
    const QString detail = dialog->findChild<QLabel *>(QStringLiteral("switchViewDetail"))->text();
    QVERIFY2(detail.startsWith(QLatin1String("Saved by Grace Hydro, ")), qPrintable(detail));
    restore->setChecked(false);
    dialog->switchButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(windowOn(baseline, 2), 60000);
    mPw = windowOn(baseline, 2);
    QVERIFY2(shows(mPw->canvas()->extent(), current),
             qPrintable(QStringLiteral("current %1, shown %2")
                            .arg(print(current), print(mPw->canvas()->extent()))));

    // Back to Alt A: R2's view is offered checked, and the reopened window shows it.
    QTRY_VERIFY(switchAction->isEnabled());
    switchAction->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(switchDialog(), 60000);
    dialog = switchDialog();
    dialog->setScenario(altA);
    restore = dialog->findChild<QCheckBox *>(QStringLiteral("switchRestoreView"));
    QTRY_VERIFY_WITH_TIMEOUT(restore->isVisibleTo(dialog), 30000);
    QCOMPARE(restore->text(), QStringLiteral("&Restore the view saved with R2"));
    QVERIFY(dialog->restoreView());
    QVERIFY2(dialog->findChild<QLabel *>(QStringLiteral("switchViewDetail"))
                 ->text()
                 .startsWith(QStringLiteral("Saved by %1, ").arg(attachments.front().actor)),
             "the committing author");
    dialog->switchButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(windowOn(altA, 2), 60000);
    mPw = windowOn(altA, 2);
    QVERIFY2(
        shows(mPw->canvas()->extent(), kept),
        qPrintable(
            QStringLiteral("kept %1, shown %2").arg(print(kept), print(mPw->canvas()->extent()))));
}

// Every reload of the working copy keeps the current view, held in memory (the owner,
// 2026-12-22): a switch with no saved view to offer leaves the map where it was panned to, and
// the project settings file is not written.
void TestScenarioAppWiring::aSwitchKeepsTheCurrentView()
{
    using openswmmvis::ui::SwitchScenarioDialog;
    scenario_fixture::Builder b(kOutput + QStringLiteral("/keep_view"),
                                QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(b.ok(), qPrintable(b.error()));
    QVERIFY2(b.save(patch_fixture::pinnedDepths()), qPrintable(b.error()));
    const QString r1 = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    QVERIFY2(!r1.isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.createScenario(QStringLiteral("Alt A"), r1, QStringLiteral("upsized trunk")),
             qPrintable(b.error()));
    const QString path = QFileInfo(b.project()).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto windowOn = [this, path](const QString &scenario) -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path) {
                ScenarioService *s = pw->scenarioService();
                if (s->isAvailable() && !s->isBusy() && s->state().status.scenario == scenario)
                    return pw;
            }
        return nullptr;
    };
    const QString baseline = QStringLiteral("Baseline"), altA = QStringLiteral("Alt A");
    QTRY_VERIFY_WITH_TIMEOUT(windowOn(baseline), 60000);
    mPw = windowOn(baseline);

    // Saved, so the settings file holds the full extent; then panned, which is no change.
    mWin->findChild<QAction *>(QStringLiteral("actionSave"))->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(!mPw->hasChanges(), 30000);
    QFile settings(ProjectSerializer::sidecarPathFor(path));
    QVERIFY2(settings.open(QIODevice::ReadOnly), qPrintable(settings.fileName()));
    const QByteArray saved = settings.readAll();
    settings.close();
    mPw->canvas()->setExtent(MapExtent(950, 600, 1050, 680), false);
    QVERIFY(!mPw->hasChanges());
    const MapExtent panned = mPw->canvas()->extent();

    auto *switchAction = mWin->findChild<QAction *>(QStringLiteral("actionSwitchScenario"));
    QVERIFY(switchAction);
    QTRY_VERIFY(switchAction->isEnabled());
    switchAction->trigger();
    const auto switchDialog = [this]() -> SwitchScenarioDialog * {
        for (auto *d : mWin->findChildren<SwitchScenarioDialog *>())
            if (d->isVisible())
                return d;
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(switchDialog(), 60000);
    SwitchScenarioDialog *dialog = switchDialog();
    dialog->setScenario(altA);
    QVERIFY(!dialog->restoreView()); // Alt A's head has no saved view
    QTRY_VERIFY(dialog->switchButton()->isEnabled());
    dialog->switchButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(windowOn(altA), 60000);
    mPw = windowOn(altA);
    const MapExtent shown = mPw->canvas()->extent();
    QVERIFY2(qAbs(shown.xMin() - panned.xMin()) < 1e-6 && qAbs(shown.yMax() - panned.yMax()) < 1e-6,
             qPrintable(QStringLiteral("panned %1 %2, shown %3 %4")
                            .arg(panned.xMin())
                            .arg(panned.yMax())
                            .arg(shown.xMin())
                            .arg(shown.yMax())));
    QVERIFY(!mPw->hasChanges());
    QVERIFY(settings.open(QIODevice::ReadOnly));
    QVERIFY2(settings.readAll() == saved, "the switch wrote the project settings");
}

void TestScenarioAppWiring::followersMoveWithBaseline()
{
    using openswmmvis::history::ScenarioListModel;
    using openswmmvis::ui::FollowNotice;
    using openswmmvis::ui::UpdateScenariosDialog;
    // Alt A changed C4's depth, Alt B C7's roughness and Alt C nothing; Baseline is open and its
    // working copy changes C7's roughness too.
    const QString baseline = QStringLiteral("Baseline"), altA = QStringLiteral("Alt A"),
                  altB = QStringLiteral("Alt B"), altC = QStringLiteral("Alt C");
    scenario_fixture::Builder b(kOutput + QStringLiteral("/follow"),
                                QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(b.save(pinnedDepths()), qPrintable(b.error()));
    const QString r1 = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    const QString text = b.text();
    const auto roughness = [](const char *n) {
        return Edit{QStringLiteral("^(C7\\s+J6\\s+J8\\s+95\\.00\\s+)0\\.016"),
                    QStringLiteral("\\1%1").arg(QLatin1String(n))};
    };
    QVERIFY2(b.createScenario(altA, r1, QStringLiteral("upsized trunk")) &&
                 b.switchTo(altA, text) &&
                 b.save({{QStringLiteral("^(C4\\s+TRAPEZOIDAL\\s+)3(\\s)"),
                          QStringLiteral("\\14\\2")}}) &&
                 !b.commit(QStringLiteral("Deepen C4")).isEmpty(),
             qPrintable(b.error()));
    QVERIFY2(b.createScenario(altB, r1, QStringLiteral("smoother pipes")) &&
                 b.switchTo(altB, text) && b.save({roughness("0.011")}) &&
                 !b.commit(QStringLiteral("Line C7")).isEmpty(),
             qPrintable(b.error()));
    QVERIFY2(b.createScenario(altC, r1) && b.switchTo(baseline, text) &&
                 b.save({roughness("0.013")}),
             qPrintable(b.error()));

    const QString path = QFileInfo(b.project()).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto window = [this, path]() -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path &&
                pw->scenarioService()->isAvailable() && !pw->scenarioService()->isBusy() &&
                pw->scenarioService()->state().refs.size() == 4)
                return pw;
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(window(), 60000);
    mPw = window();
    ScenarioService *service = mPw->scenarioService();
    service->setActor({QStringLiteral("Ada Modeler"), {}, QStringLiteral("SWMMVis")});
    auto *panel = mWin->findChild<openswmmvis::ui::ScenariosPanel *>();
    QVERIFY(panel);
    QTRY_COMPARE(panel->service(), service);

    // The ribbon's button is the current scenario's: Baseline is the one the others follow.
    auto *button = mWin->findChild<QAction *>(QStringLiteral("actionFollowBaseline"));
    QVERIFY(button);
    QVERIFY(button->isCheckable() && !button->isChecked() && !button->isEnabled());
    // The cards' menu has it for the others, not for Baseline.
    const std::unique_ptr<QMenu> own(panel->createScenarioMenu(baseline, panel));
    QVERIFY(!own->findChild<QAction *>(QStringLiteral("scenariosFollow")));
    for (const QString &name : {altA, altB}) {
        const std::unique_ptr<QMenu> menu(panel->createScenarioMenu(name, panel));
        auto *follow = menu->findChild<QAction *>(QStringLiteral("scenariosFollow"));
        QVERIFY(follow);
        QCOMPARE(follow->text(), QStringLiteral("Follow Baseline"));
        QVERIFY(!follow->isChecked());
        follow->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!service->isBusy(), 30000);
    }
    QCOMPARE(service->state().scenario(altA)->follows, baseline);
    const std::unique_ptr<QMenu> again(panel->createScenarioMenu(altA, panel));
    QVERIFY(again->findChild<QAction *>(QStringLiteral("scenariosFollow"))->isChecked());

    // A Baseline commit: Alt A moves, Alt B stays, and the notice says so over the map.
    QVERIFY(!mPw->followNotice()->isVisible());
    const QString oldA = service->state().scenario(altA)->revisionId;
    const QString oldB = service->state().scenario(altB)->revisionId;
    scenario_fixture::nextSecond();
    service->commit(QStringLiteral("Calibrate C7"));
    FollowNotice *notice = mPw->followNotice();
    QTRY_VERIFY_WITH_TIMEOUT(notice->isVisible(), 30000);
    QCOMPARE(notice->parentWidget(), static_cast<QWidget *>(mPw->canvas()));
    QVERIFY(mPw->canvas()->rect().contains(notice->geometry()));
    const State &state = service->state();
    const auto label = [&state](const QString &id) { return state.revisionLabel(id); };
    const QString head = label(state.scenario(baseline)->revisionId);
    QCOMPARE(notice->findChild<QLabel *>(QStringLiteral("followNoticeTitle"))->text(),
             QStringLiteral("Baseline %1 committed. 2 scenarios follow Baseline.").arg(head));
    QStringList lines;
    for (QLabel *line : notice->findChildren<QLabel *>(QStringLiteral("followNoticeLine")))
        lines << line->text();
    QCOMPARE(lines,
             QStringList({QStringLiteral("moved onto %1 as %2.")
                              .arg(head, label(state.scenario(altA)->revisionId)),
                          QStringLiteral("stayed on %1: C7 roughness was changed in both (%1 and "
                                         "%2).")
                              .arg(label(oldB), head)}));
    // Alt A's old head has no number: nothing but Undo update reaches it.
    QCOMPARE(notice->findChild<QLabel *>(QStringLiteral("followNoticeUndoText"))->text(),
             QStringLiteral("Undo moves Alt A back."));
    const auto cardOf = [service](const QString &name) {
        return service->scenarios()->index(service->scenarios()->rowOf(name));
    };
    QVERIFY(cardOf(altB).data(ScenarioListModel::BehindRole).toBool());
    QVERIFY(panel->scenarioView()->sizeHintForIndex(cardOf(altB)).height() >
            panel->scenarioView()->sizeHintForIndex(cardOf(altC)).height());

    // For review beside screen 19.
    using openswmmvis::ui::ThemeManager;
    mWin->findChild<QDockWidget *>(QStringLiteral("dockWidgetScenarios"))->raise();
    const auto theme = ThemeManager::instance()->mode();
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        QTest::qWait(300);
        QVERIFY(mWin->grab().save(kOutput + (mode == ThemeManager::Mode::Light
                                                 ? QStringLiteral("/19-follow-light.png")
                                                 : QStringLiteral("/19-follow-dark.png"))));
    }
    ThemeManager::instance()->setMode(theme);

    // Under the compare bar while that is shown, and back at the top after.
    const int top = notice->y();
    mPw->showCompareBar();
    QTRY_VERIFY(notice->y() >= mPw->compareBar()->height());
    mPw->compareBar()->hide();
    QTRY_COMPARE(notice->y(), top);

    // Review Alt B… opens Update from Baseline on it, with the other scenarios left out.
    auto *review = notice->findChild<QPushButton *>(QStringLiteral("followNoticeReview"));
    QCOMPARE(review->text(), QStringLiteral("Review Alt B…"));
    review->click();
    const auto shown = [this]() -> UpdateScenariosDialog * {
        auto *d = mWin->findChild<UpdateScenariosDialog *>();
        return d && d->isVisible() ? d : nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(shown(), 30000);
    QCOMPARE(shown()->selectedScenario(), altB);
    auto *plan = shown()->findChild<openswmmvis::history::UpdatePlanModel *>();
    QVERIFY(plan);
    QVERIFY(plan->isIncluded(plan->rowOf(altB)));
    QVERIFY(!plan->isIncluded(plan->rowOf(altC)));
    shown()->reject();
    QTRY_VERIFY(!shown());
    QVERIFY(notice->isVisible());

    // Undo update moves Alt A back and closes the notice.
    notice->findChild<QPushButton *>(QStringLiteral("followNoticeUndo"))->click();
    QTRY_VERIFY_WITH_TIMEOUT(!notice->isVisible(), 30000);
    QTRY_VERIFY_WITH_TIMEOUT(!service->isBusy(), 30000);
    QCOMPARE(service->state().scenario(altA)->revisionId, oldA);
    QVERIFY(cardOf(altA).data(ScenarioListModel::BehindRole).toBool());

    // A card that is behind has Review… after its badge: a panel of its own, tall enough for
    // every card, so the click opens no dialog here.
    openswmmvis::ui::ScenariosPanel cards;
    cards.setService(service);
    cards.resize(340, 900);
    cards.show();
    QVERIFY(QTest::qWaitForWindowExposed(&cards));
    QVERIFY(cards.grab().save(kOutput + QStringLiteral("/19-cards-light.png")));
    // The cards fit the view beside its scroll bar.
    QVERIFY(cards.scenarioView()->visualRect(cardOf(altA)).right() <=
            cards.scenarioView()->viewport()->rect().right());
    QSignalSpy reviewed(&cards, &openswmmvis::ui::ScenariosPanel::reviewFollowRequested);
    const auto clickAlong = [&](const QString &name) {
        const QRect r = cards.scenarioView()->visualRect(cardOf(name));
        for (int x = r.left() + 30; x < r.right() - 10 && reviewed.isEmpty(); x += 8)
            QTest::mouseClick(cards.scenarioView()->viewport(), Qt::LeftButton, {},
                              QPoint(x, r.bottom() - 16));
    };
    clickAlong(altC); // follows nothing: no link
    QCOMPARE(reviewed.count(), 0);
    clickAlong(altB);
    QCOMPARE(reviewed.count(), 1);
    QCOMPARE(reviewed.first().at(0).toString(), altB);
    QCOMPARE(reviewed.first().at(1).toString(), baseline);
    cards.close();

    // On a follower the ribbon's button is on; turning it off stops the follow.
    service->switchTo(altA, SWMM_SCN_REFUSE);
    QTRY_VERIFY_WITH_TIMEOUT(button->isEnabled() && button->isChecked(), 30000);
    button->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(service->state().scenario(altA)->follows.isEmpty(), 30000);
    QVERIFY(button->isEnabled() && !button->isChecked());

    // An edit made outside shows in the status bar once SWMMVis is active again.
    QVERIFY2(b.save({{QStringLiteral("^(J7\\s+)831\\.398(\\s+)709\\.035"),
                      QStringLiteral("\\1853.598\\2722.435")}}),
             qPrintable(b.error()));
    emit qApp->applicationStateChanged(Qt::ApplicationActive);
    QTRY_VERIFY_WITH_TIMEOUT(service->isChangedOutside(), 30000);
    QVERIFY(service->isChangedOutside(QStringLiteral("node"), QStringLiteral("J7")));
    QVERIFY(service->statusText().endsWith(QStringLiteral("changed outside SWMMVis")));

    // Reload sits beside that text. With unsaved edits it asks first, and never offers to save:
    // a save would write over the changes to load.
    auto *reload = mWin->findChild<QToolButton *>(QStringLiteral("statusBarScenarioReload"));
    auto *said = mWin->findChild<QLabel *>(QStringLiteral("statusBarScenario"));
    QVERIFY(reload && said);
    QTRY_VERIFY(reload->isVisible());
    QTRY_VERIFY(reload->x() >= said->geometry().right());
    QVERIFY(reload->x() - said->geometry().right() < 20);
    QVERIFY(mWin->statusBar()->grab().save(kOutput + QStringLiteral("/19-reload-light.png")));
    mPw->setHasChanges(true);
    const auto asking = [this]() -> QMessageBox * {
        auto *box = mWin->findChild<QMessageBox *>(QStringLiteral("reloadChangedProject"));
        return box && box->isVisible() ? box : nullptr;
    };
    reload->click();
    QTRY_VERIFY(asking());
    QVERIFY(!asking()->button(QMessageBox::Save));
    asking()->button(QMessageBox::Cancel)->click();
    QTRY_VERIFY(!asking());
    QVERIFY(mPw && mPw->hasChanges());
    const QPointer<SWMMVisProjectWindow> old(mPw);
    reload->click();
    QTRY_VERIFY(asking());
    asking()->findChild<QPushButton *>(QStringLiteral("reloadDiscard"))->click();
    QTRY_VERIFY_WITH_TIMEOUT(!old && window(), 60000);
    mPw = window();
    QTRY_VERIFY(!reload->isVisible());
    // The outside edit is still in the file, and this window's model has it.
    QVERIFY(!mPw->hasChanges());
    double x = 0.0, y = 0.0;
    const SWMM_Engine loaded = mPw->modelLayer()->engine();
    const int j7 = swmm_node_index(loaded, "J7");
    QVERIFY(j7 >= 0);
    QCOMPARE(swmm_spatial_get_node_coord(loaded, j7, &x, &y), int(SWMM_OK));
    QCOMPARE(x, 853.598);
    QCOMPARE(y, 722.435);
    QVERIFY(!mPw->scenarioService()->state().changes.isEmpty());
}

void TestScenarioAppWiring::renameAndDeleteFromTheScenariosPane()
{
    using openswmmvis::ui::ThemeManager;
    // Baseline is open. Alt A has one revision of its own; Alt B, on Baseline's, follows it.
    const QString baseline = QStringLiteral("Baseline"), altA = QStringLiteral("Alt A"),
                  altB = QStringLiteral("Alt B"), trunk = QStringLiteral("Bigger trunk"),
                  run = QStringLiteral("run_20261224T000000Z");
    scenario_fixture::Builder b(kOutput + QStringLiteral("/rename_delete"),
                                QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(b.save(pinnedDepths()), qPrintable(b.error()));
    const QString r1 = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    const QString text = b.text();
    QVERIFY2(b.createScenario(altA, r1) && b.switchTo(altA, text) && b.save(workingCopyEdits()) &&
                 !b.commit(QStringLiteral("Edits")).isEmpty() && b.createScenario(altB, r1) &&
                 b.switchTo(baseline, text),
             qPrintable(b.error()));
    const QString path = QFileInfo(b.project()).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto window = [this, path]() -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path &&
                pw->scenarioService()->isAvailable() && !pw->scenarioService()->isBusy() &&
                pw->scenarioService()->state().refs.size() == 3)
                return pw;
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(window(), 60000);
    mPw = window();
    ScenarioService *service = mPw->scenarioService();
    auto *panel = mWin->findChild<openswmmvis::ui::ScenariosPanel *>();
    QVERIFY(panel);
    QTRY_COMPARE(panel->service(), service);
    service->setFollow(altB, altA);
    QTRY_VERIFY_WITH_TIMEOUT(!service->isBusy(), 30000);
    service->setBaselineRun(altA, run);

    // The card's menu: neither for Baseline, both for a scenario that is not open.
    const auto item = [panel](const QString &scenario, const char *name) {
        auto *menu = panel->createScenarioMenu(scenario, panel);
        return menu->findChild<QAction *>(QLatin1String(name));
    };
    for (const char *name : {"scenariosRename", "scenariosDelete"}) {
        QVERIFY(item(baseline, name) && item(altA, name));
        QVERIFY(!item(baseline, name)->isEnabled());
        QVERIFY(item(baseline, name)->toolTip().contains(QStringLiteral("keeps its name")));
        QVERIFY(item(altA, name)->isEnabled());
    }

    const auto rename = [this, &item](const QString &from, const QString &to) {
        item(from, "scenariosRename")->trigger();
        auto *ask = mWin->findChild<QInputDialog *>(QStringLiteral("renameScenarioDialog"));
        if (!ask)
            return false;
        const bool startsAtTheName = ask->textValue() == from;
        ask->setTextValue(to);
        ask->accept();
        return startsAtTheName;
    };
    // A name in use is refused, and nothing changes.
    QSignalSpy failed(service, &ScenarioService::operationFailed);
    QVERIFY(rename(altA, altB));
    QTRY_VERIFY_WITH_TIMEOUT(!service->isBusy(), 30000);
    QCOMPARE(failed.count(), 1);
    QVERIFY(service->state().scenario(altA));
    QTRY_VERIFY(!mWin->findChild<QInputDialog *>(QStringLiteral("renameScenarioDialog")));

    QVERIFY(rename(altA, trunk));
    QTRY_VERIFY_WITH_TIMEOUT(service->state().scenario(trunk) && !service->isBusy(), 30000);
    QVERIFY(!service->state().scenario(altA));
    QCOMPARE(service->state().scenario(altB)->follows, trunk);
    QCOMPARE(service->baselineRun(trunk), run);
    QVERIFY(service->baselineRun(altA).isEmpty());
    QCOMPARE(mWin->statusBar()->currentMessage(), QStringLiteral("Renamed Alt A to Bigger trunk."));

    // Delete asks first and says what goes; Cancel keeps the scenario.
    const auto ask = [this, &item, &trunk]() -> QMessageBox * {
        item(trunk, "scenariosDelete")->trigger();
        return mWin->findChild<QMessageBox *>(QStringLiteral("deleteScenarioDialog"));
    };
    const auto deleteButton = [](QMessageBox *box) -> QAbstractButton * {
        for (QAbstractButton *button : box->buttons())
            if (box->buttonRole(button) == QMessageBox::DestructiveRole)
                return button;
        return nullptr;
    };
    QCOMPARE(service->state().revisions.size(), 2);
    QCOMPARE(service->state().ownRevisions(trunk), 1);
    QCOMPARE(service->state().ownRevisions(altB), 0);
    QMessageBox *box = ask();
    QVERIFY(box);
    QCOMPARE(box->text(), QStringLiteral("Delete Bigger trunk?"));
    QCOMPARE(box->informativeText(),
             QStringLiteral("The revision that only it holds will leave the Revisions list, and "
                            "Clean up can then free it.\n\nTo keep it, put a Milestone on its last "
                            "revision first.\n\nIts runs stay.\n\nThese follow it, and will "
                            "follow no scenario: Alt B."));
    QCOMPARE(box->defaultButton(), box->button(QMessageBox::Cancel));
    const auto theme = ThemeManager::instance()->mode();
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        QTest::qWait(300);
        QVERIFY(box->grab().save(kOutput + (mode == ThemeManager::Mode::Light
                                                ? QStringLiteral("/19-delete-light.png")
                                                : QStringLiteral("/19-delete-dark.png"))));
    }
    ThemeManager::instance()->setMode(theme);
    box->button(QMessageBox::Cancel)->click();
    QTRY_VERIFY(!mWin->findChild<QMessageBox *>(QStringLiteral("deleteScenarioDialog")));
    QVERIFY(!service->isBusy() && service->state().scenario(trunk));

    box = ask();
    QVERIFY(box && deleteButton(box));
    deleteButton(box)->click();
    QTRY_VERIFY_WITH_TIMEOUT(!service->state().scenario(trunk) && !service->isBusy(), 30000);
    QVERIFY(service->state().scenario(altB)->follows.isEmpty());
    QCOMPARE(service->state().revisions.size(), 1);
    QVERIFY(service->baselineRun(trunk).isEmpty());
    // Neither is an edit of the model.
    QVERIFY(mPw && !mPw->hasChanges() && !service->isChangedOutside());

    // The open scenario can be renamed, not deleted.
    service->switchTo(altB, SWMM_SCN_REFUSE);
    QTRY_VERIFY_WITH_TIMEOUT(!service->isBusy() && service->state().status.scenario == altB, 30000);
    QVERIFY(item(altB, "scenariosRename")->isEnabled());
    QVERIFY(!item(altB, "scenariosDelete")->isEnabled());
    QVERIFY(item(altB, "scenariosDelete")->toolTip().contains(QStringLiteral("is open")));
    QCOMPARE(failed.count(), 1);
}

void TestScenarioAppWiring::cleanUpFreesOldRevisionsAndRuns()
{
    using openswmmvis::ui::CleanUpHistoryDialog;
    // R1 with a run, R2 (the head) with another; the project open here has the run of R2 only
    // after the clean up, and its file is smaller.
    scenario_fixture::Builder b(kOutput + QStringLiteral("/clean_up"),
                                QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(b.save(b.outputToProject() + pinnedDepths()), qPrintable(b.error()));
    const QString r1 = b.commit(QStringLiteral("Imported site_drainage_model.inp"));
    QVERIFY2(b.run() && b.save(workingCopyEdits()), qPrintable(b.error()));
    QVERIFY2(!b.commit(QStringLiteral("Edits")).isEmpty() && b.run(), qPrintable(b.error()));
    const QString path = QFileInfo(b.project()).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto window = [this, path]() -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path &&
                pw->scenarioService()->isAvailable() && !pw->scenarioService()->isBusy() &&
                pw->scenarioService()->state().runs.size() == 2)
                return pw;
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(window(), 60000);
    mPw = window();
    ScenarioService *service = mPw->scenarioService();
    auto *action = mWin->findChild<QAction *>(QStringLiteral("actionCleanUpHistory"));
    QVERIFY(action);
    QTRY_VERIFY(action->isEnabled());

    action->trigger();
    const auto shown = [this]() -> CleanUpHistoryDialog * {
        auto *d = mWin->findChild<CleanUpHistoryDialog *>();
        return d && d->isVisible() ? d : nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(shown(), 30000);
    CleanUpHistoryDialog *dialog = shown();
    auto *total = dialog->findChild<QLabel *>(QStringLiteral("cleanUpRunsTotal"));
    auto *free = dialog->findChild<QPushButton *>(QStringLiteral("cleanUpFree"));
    QVERIFY(total && free);
    QCOMPARE(total->text(), QStringLiteral("none")); // no run is 30 days old
    dialog->findChild<QCheckBox *>(QStringLiteral("cleanUpOlder"))->click();
    dialog->findChild<QCheckBox *>(QStringLiteral("cleanUpNewest"))->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        total->text().startsWith(QStringLiteral("1 run ·")) && free->isEnabled(), 30000);
    QVERIFY(mWin->grab().save(kOutput + QStringLiteral("/20-clean-up.png")));
    const qint64 before = QFileInfo(path).size();
    free->click();
    QTRY_VERIFY_WITH_TIMEOUT(!shown() && !service->isBusy(), 60000);
    QVERIFY2(QFileInfo(path).size() < before, "the file was compacted");
    QVERIFY(mWin->statusBar()->currentMessage().contains(QStringLiteral("the file went from")));
    QTRY_COMPARE(service->state().runs.size(), 1);
    QCOMPARE(service->state().revisions.size(), 2);
    // The clean up is no edit: the window neither reloads nor says the project changed.
    QVERIFY(mPw && !mPw->hasChanges() && !service->isChangedOutside());
    QVERIFY(service->state().changes.isEmpty());
}

void TestScenarioAppWiring::exportProjectWritesACopyThatOpens()
{
    using openswmmvis::ui::ExportProjectDialog;
    // The project the clean up test left open: two revisions and one run.
    QVERIFY(mPw && mPw->scenarioService()->state().revisions.size() == 2);
    const QString project = QFileInfo(mPw->modelFilePath()).absoluteFilePath();
    const auto mark = [project] {
        openswmmvis::history::FileMark m;
        return openswmmvis::history::engine::readMark(project, &m).ok()
                   ? m
                   : openswmmvis::history::FileMark();
    };
    const auto before = mark();
    auto *action = mWin->findChild<QAction *>(QStringLiteral("actionExportProject"));
    QVERIFY(action);
    QTRY_VERIFY(action->isEnabled());
    action->trigger();
    const auto shown = [this]() -> ExportProjectDialog * {
        auto *d = mWin->findChild<ExportProjectDialog *>();
        return d && d->isVisible() ? d : nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(shown(), 30000);
    const QString out = kOutput + QStringLiteral("/exported/copy.gpkg");
    QDir(QFileInfo(out).path()).removeRecursively();
    QVERIFY(QDir().mkpath(QFileInfo(out).path()));
    shown()->findChild<QLineEdit *>(QStringLiteral("exportProjectPath"))->setText(out);
    QVERIFY(shown()->grab().save(kOutput + QStringLiteral("/23-export-project.png")));
    shown()->findChild<QPushButton *>(QStringLiteral("exportProjectExport"))->click();
    QTRY_VERIFY_WITH_TIMEOUT(!shown() && QFileInfo::exists(out), 60000);
    QVERIFY(mWin->statusBar()->currentMessage().startsWith(QStringLiteral("Exported the project")));
    QVERIFY2(mark() == before, "the project is only read");
    QVERIFY(!mPw->hasChanges() && !mPw->scenarioService()->isChangedOutside());

    // The copy opens as a project of its own, with the history and the run.
    const QString copy = QFileInfo(out).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, copy)));
    const auto window = [this, copy]() -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == copy &&
                pw->scenarioService()->isAvailable() && !pw->scenarioService()->isBusy() &&
                pw->scenarioService()->state().runs.size() == 1)
                return pw;
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(window(), 60000);
    mPw = window();
    QCOMPARE(mPw->scenarioService()->state().revisions.size(), 2);
}

void TestScenarioAppWiring::controlActionsFollowTheRunAndTheTimeSlider()
{
    using openswmmvis::history::ControlActionsModel;
    using openswmmvis::ui::ControlActionsPanel;
    using openswmmvis::ui::CursorWindowSlider;
    // Run A was driven through the API and got a rule on the way; run B is made here.
    scenario_fixture::Builder b(kOutput + QStringLiteral("/control_actions"),
                                QStringLiteral(SCENARIO_APP_MODEL));
    QVERIFY2(b.save(pinnedDepths() + control_actions_fixture::controls(true)),
             qPrintable(b.error()));
    QVERIFY2(!b.commit(QStringLiteral("Rules for the pump")).isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(true, control_actions_fixture::drive), qPrintable(b.error()));
    const QString path = QFileInfo(b.project()).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto window = [this, path](int runs) -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path &&
                pw->scenarioService()->isAvailable() && !pw->scenarioService()->isBusy() &&
                pw->scenarioService()->state().runs.size() == runs)
                return pw;
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(window(1), 60000);
    mPw = window(1);
    const QString runA = mPw->scenarioService()->state().runs.first().id;

    auto *action = mWin->findChild<QAction *>(QStringLiteral("actionControlActions"));
    auto *dock = mWin->findChild<QDockWidget *>(QStringLiteral("dockWidgetControlActions"));
    auto *model = mWin->findChild<ControlActionsModel *>();
    auto *panel = mWin->findChild<ControlActionsPanel *>();
    auto *slider = mWin->findChild<CursorWindowSlider *>();
    auto *ticks = mWin->findChild<QLabel *>(QStringLiteral("animationMarks"));
    QVERIFY(action && dock && model && panel && slider && ticks);
    QTRY_VERIFY(action->isEnabled());
    action->trigger();
    QVERIFY(dock->isVisible());
    QTRY_COMPARE(model->runId(), runA);
    QCOMPARE(model->ruleChanges().size(), 1);

    const auto rowOf = [model](const QString &rule) {
        for (int row = 0; row < model->rowCount(); ++row)
            if (model->index(row, ControlActionsModel::Rule).data().toString() == rule)
                return row;
        return -1;
    };
    const auto pick = [&](const QString &rule) {
        auto *view = panel->findChild<QTableView *>();
        const QModelIndex i = model->index(rowOf(rule), ControlActionsModel::Rule);
        view->scrollTo(i);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->visualRect(i).center());
    };
    const auto label = [this]() -> QString {
        for (const MapOverlay *o : mPw->canvas()->overlays())
            if (const auto *l = dynamic_cast<const ControlActionLabel *>(o))
                return l->text();
        return {};
    };
    pick(QStringLiteral("PUMP1-ON"));
    QCOMPARE(describe(mPw->selectionManager()->selection()),
             describe({SWMMObjectRef(SWMMObjectRef::Link, QStringLiteral("PUMP1"))}));
    QCOMPARE(label(), QStringLiteral("PUMP1: 0 → 1"));
    // Selecting something else takes the label away.
    mPw->selectionManager()->select(SWMMObjectRef(SWMMObjectRef::Node, QStringLiteral("J1")));
    QVERIFY(label().isEmpty());

    // A run made here: the tab goes to it, its actions are ticks on the time slider, and a row
    // moves the slider to the report step nearest its time.
    auto *execute = mWin->findChild<QAction *>(QStringLiteral("actionExecute"));
    QTRY_VERIFY(execute->isEnabled());
    execute->trigger();
    QVERIFY(QTest::qWaitFor([&] { return window(2) != nullptr; }, 20000));
    QTRY_VERIFY_WITH_TIMEOUT(!model->runId().isEmpty() && model->runId() != runA, 10000);
    QCOMPARE(model->runLabel(), QStringLiteral("Run B"));
    QVERIFY(model->ruleChanges().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!slider->marks().isEmpty(), 10000);
    QVERIFY(ticks->isVisible());
    auto *clock = mWin->findChild<AnimationController *>();
    QVERIFY(clock);
    pick(QStringLiteral("PUMP1-ON"));
    const QDateTime at = clock->currentDateTime();
    QVERIFY2(qAbs(at.secsTo(QDateTime(QDate(1998, 1, 1), QTime(2, 15), Qt::UTC))) <= 300,
             qPrintable(at.toString(Qt::ISODate)));
    QVERIFY(mWin->statusBar()->currentMessage().isEmpty());
    dock->raise(); // the run brought its status forward
    QTest::qWait(300);
    QVERIFY(mWin->grab().save(kOutput + QStringLiteral("/22c-control-actions.png")));

    // Run A's menu brings its record back, also after the history is read again.
    auto *scenarios = mWin->findChild<openswmmvis::ui::ScenariosPanel *>();
    std::unique_ptr<QMenu> menu(scenarios->createRunMenu(runA, nullptr));
    const auto entries = menu->actions();
    const auto entry = std::find_if(entries.cbegin(), entries.cend(), [](const QAction *a) {
        return a->text() == QStringLiteral("Control actions…");
    });
    QVERIFY(entry != entries.cend());
    (*entry)->trigger();
    QTRY_COMPARE(model->runId(), runA);
    mPw->scenarioService()->refresh();
    QTRY_VERIFY(!mPw->scenarioService()->isBusy());
    QCOMPARE(model->runId(), runA);

    // Closing the tab takes the ticks away.
    dock->hide();
    QVERIFY(slider->marks().isEmpty());
    QTRY_VERIFY(!ticks->isVisible()); // the toolbar hides it when it lays itself out
}

void TestScenarioAppWiring::theHistoryExampleOpensWithItsScenarios()
{
    // The Welcome page's example, built by scripts/build_history_example.py: a file from an
    // older project schema would show here first.
    const QString dir = QFileInfo(QStringLiteral(SCENARIO_APP_MODEL)).absolutePath() +
                        QStringLiteral("/../site_drainage_scenarios");
    const auto found = openswmmvis::project::examples::discoverExamples(dir + "/..");
    const auto it = std::find_if(found.cbegin(), found.cend(), [](const auto &e) {
        return e.openPath.endsWith(QStringLiteral("site_drainage_scenarios.gpkg"));
    });
    QVERIFY(it != found.cend());
    QVERIFY(!it->description.isEmpty());

    const QString out = kOutput + QStringLiteral("/history_example");
    QDir(out).removeRecursively();
    QString error;
    QVERIFY2(openswmmvis::project::examples::copyDirectoryRecursively(it->sourceRoot, out, &error),
             qPrintable(error));
    const QString path =
        QFileInfo(out + QStringLiteral("/site_drainage_scenarios.gpkg")).absoluteFilePath();
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, path)));
    const auto opened = [this, path]() -> SWMMVisProjectWindow * {
        for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
            if (!pw->isClosing() && pw->modelLayer() &&
                QFileInfo(pw->modelFilePath()).absoluteFilePath() == path &&
                pw->scenarioService()->isAvailable() && !pw->scenarioService()->isBusy())
                return pw;
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(opened(), 60000);
    mPw = opened();
    const auto &state = mPw->scenarioService()->state();
    QCOMPARE(state.status.scenario, QStringLiteral("Baseline"));
    QVERIFY(!state.status.dirty);
    QCOMPARE(state.revisions.size(), 6);
    QCOMPARE(state.runs.size(), 3);
    QStringList refs;
    for (const auto &r : state.refs)
        refs << r.name;
    refs.sort();
    QCOMPARE(refs, (QStringList{"Alt A", "Alt B", "Baseline", "Permit submittal"}));
    QTest::qWait(500);
    QVERIFY(mWin->grab().save(kOutput + QStringLiteral("/history-example.png")));

    // A run's menu › Compare with current run: that run is the baseline of Result deltas, and
    // the current run itself has nothing to be compared with.
    auto *scenarios = mWin->findChild<openswmmvis::ui::ScenariosPanel *>();
    QVERIFY(scenarios);
    const QString current = mPw->scenarioService()->latestRun();
    QVERIFY(!current.isEmpty());
    const auto runEntry = [&](const QString &run, const QString &text) {
        std::unique_ptr<QMenu> menu(scenarios->createRunMenu(run, nullptr));
        for (QAction *a : menu->actions())
            if (a->text() == text) {
                const bool enabled = a->isEnabled();
                a->trigger();
                return enabled;
            }
        return false;
    };
    const QString compare = QStringLiteral("Compare with current run");
    QVERIFY(!runEntry(current, compare));
    for (const auto &run : state.runs) {
        if (run.id == current)
            continue;
        QVERIFY(runEntry(run.id, compare));
        const auto *bar = mPw->resultDeltasBar();
        QVERIFY(bar->isVisible());
        QCOMPARE(bar->comparedCombo()->currentData().toString(), current);
        QCOMPARE(bar->baselineCombo()->currentData().toString(), run.id);
    }

    // Plot results: the selected link's flow in the clicked run alone, read from the project.
    mPw->selectionManager()->select(SWMMObjectRef(SWMMObjectRef::Link, QStringLiteral("C1")));
    const auto older = std::find_if(state.runs.cbegin(), state.runs.cend(),
                                    [&](const auto &run) { return run.id != current; });
    QVERIFY(older != state.runs.cend());
    QVERIFY(runEntry(older->id, QStringLiteral("Plot results")));
    auto *dialog = mWin->findChild<openswmmvis::ui::ComparisonPlotDialog *>();
    QVERIFY(dialog);
    QTRY_VERIFY(dialog->isVisible());
    const openswmmvis::plot::ComparisonPlotModel *plotted = dialog->model();
    QStringList series;
    for (int i = 0; i < plotted->seriesCount(); ++i) {
        const auto &spec = plotted->spec(i);
        const auto &layer = plotted->runSource(spec.runIndex).layer;
        if (layer && layer->persistenceKey().contains(QStringLiteral("site_drainage_scenarios"))) {
            QVERIFY(layer->persistenceKey().endsWith(QLatin1Char('#') + older->id));
            QVERIFY(layer->periodCount() > 0);
            series << spec.objectRef.name;
        }
    }
    QCOMPARE(series, QStringList{QStringLiteral("C1")});
    QVERIFY(mWin->grab().save(kOutput + QStringLiteral("/plot-results.png")));
}

void TestScenarioAppWiring::cleanupTestCase()
{
    // Deleting SWMMVis directly crashes in a status-bar units slot during teardown (see
    // test_link_click_selection); hide it and let the process reclaim it.
    if (mWin)
        mWin->hide();
}

QTEST_MAIN(TestScenarioAppWiring)
#include "test_scenario_app_wiring.moc"
