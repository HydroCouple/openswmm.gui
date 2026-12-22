/**
 * @file      test_plotdock.cpp
 * @brief     Tests for plotdock.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/panels/plotdock.h"
#include "ui/panels/plotpanelview.h"
#include "ui/dialogs/dialoglayoutpersistence.h"
#include <QAction>
#include <QMainWindow>
#include <QPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QVBoxLayout>

using namespace openswmmvis::ui;

/// A plot view that, as it goes, says whether its host still listened for its end.
class EndWatchedView : public PlotPanelView
{
public:
    EndWatchedView(const QObject *host, bool *heard) : m_host(host), m_heard(heard) {}
    ~EndWatchedView() override
    {
        // Disconnecting also keeps a listening host from running after its members are gone.
        *m_heard = QObject::disconnect(this, &QObject::destroyed, m_host, nullptr);
    }

private:
    const QObject *m_host;
    bool *m_heard;
};

class TestPlotDock : public QObject
{
    Q_OBJECT
    QTemporaryDir settings;
private slots:
    /**
     *
     * @brief Redirect process-global settings identity/INI user path to a member-owned temporary
     * directory.
     * Does not explicitly assert directory validity or restore previous globals; directory
     * lifetime covers all local windows and cases.
     *
     */
    void initTestCase()
    {
        QCoreApplication::setOrganizationName("OpenSWMMPlotDockTests");
        QCoreApplication::setApplicationName("PlotDock");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    }
    /**
     *
     * @brief Clear isolated plot-dock settings before every case without an explicit sync.
     * Does not remove any windows or restore process-wide defaults.
     *
     */
    void init() { QSettings().clear(); }
    /**
     *
     * @brief Require tab reveal/reorder, hide/float/minimize/restore and close to preserve
     * independent view state and correct active lifetime.
     * Tracks views with QPointer, checks retained zoom properties, hide without destruction,
     * Escape retaining tabs, closeView destroying first and direct close destroying second.
     * Uses actual window exposure and an extra500ms minimization wait; no plotted data or
     * all platform animation timings are asserted.
     *
     */
    void independentTabsHideFloatAndClose()
    {
        QMainWindow window;
        auto *dock = new PlotDock("Profiles", "profiles", &window);
        window.addDockWidget(Qt::BottomDockWidgetArea, dock);
        window.resize(900, 600);
        window.show();
        QPointer<PlotPanelView> first = new PlotPanelView;
        QPointer<PlotPanelView> second = new PlotPanelView;
        first->setProperty("zoom", 2.0);
        second->setProperty("zoom", 7.0);
        dock->addView(first, "First");
        dock->addView(second, "Second");
        QCOMPARE(dock->tabs()->count(), 2);
        QTRY_VERIFY(second->isPlotActive());
        QVERIFY(!first->isPlotActive());
        dock->tabs()->tabBar()->moveTab(1, 0);
        QCOMPARE(dock->tabs()->currentWidget(), second.data());
        dock->reveal(first);
        QTRY_VERIFY(first->isPlotActive());
        QVERIFY(!second->isPlotActive());
        dock->close();
        QVERIFY(first);
        QVERIFY(second);
        QCOMPARE(dock->tabs()->count(), 2);
        QVERIFY(!first->isPlotActive());
        dock->reveal(first);
        dock->setFloating(true);
        QTRY_VERIFY(dock->isFloating());
        QCOMPARE(first->property("zoom").toDouble(), 2.0);
        QCOMPARE(second->property("zoom").toDouble(), 7.0);
        dock->setFloating(false);
        window.showMinimized();
        QTRY_VERIFY(!window.isVisible() || window.isMinimized());
        // Cocoa animates minimization asynchronously. Let the native window
        // finish hiding before asking it to restore.
        QTest::qWait(500);
        window.showNormal();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTRY_VERIFY(first->isPlotActive());
        QTest::keyClick(first, Qt::Key_Escape);
        QCOMPARE(dock->tabs()->count(), 2);
        dock->closeView(first);
        QCOMPARE(dock->tabs()->count(), 1);
        QTRY_VERIFY(first.isNull());
        QVERIFY(second);
        QTRY_VERIFY(second->isPlotActive());
        // Programmatic project closure follows the same path as a tab button.
        second->close();
        QCOMPARE(dock->tabs()->count(), 0);
        QTRY_VERIFY(second.isNull());
    }
    /**
     *
     * @brief Require project context and tabified dock visibility to activate only the
     * appropriate plot views.
     * Uses two local project QObject identities, switches contexts/reveals and checks active
     * flags; views are dock-owned and contexts outlive use. No engine or project file exists.
     *
     */
    void projectContextAndTabbedDockVisibility()
    {
        QMainWindow window;
        QObject projectA, projectB;
        auto *one = new PlotDock("1D", "one", &window);
        auto *two = new PlotDock("2D", "two", &window);
        window.addDockWidget(Qt::BottomDockWidgetArea, one);
        window.addDockWidget(Qt::BottomDockWidgetArea, two);
        window.tabifyDockWidget(one, two);
        window.show();
        auto *a = new PlotPanelView;
        auto *b = new PlotPanelView;
        one->setActiveContext(&projectA);
        two->setActiveContext(&projectA);
        one->addView(a, "A", &projectA);
        two->addView(b, "B", &projectB);
        QVERIFY(!b->isPlotActive());
        two->setActiveContext(&projectB);
        QTRY_VERIFY(b->isPlotActive());
        QVERIFY(!a->isPlotActive());
        one->reveal(a);
        QTRY_VERIFY(a->isPlotActive());
        QTRY_VERIFY(!b->isPlotActive());
        one->setActiveContext(&projectB);
        QVERIFY(!a->isPlotActive());
    }
    /**
     *
     * @brief Require embedded plot layouts to restore splitter state without applying stored
     * dialog geometry or opted-out toggles.
     * A local factory returns a heap view owning its splitter/children; addView transfers
     * host ownership. Seeds stale geometry/mapTool settings, checks host unchanged and
     * second splitter ratio, then reveals first without resetting its independently edited
     * ratio. Does not manipulate real map tools or verify floating-window geometry.
     *
     */
    void embeddedLayoutNeverMovesHostAndDoesNotRestoreMapTools()
    {
        QMainWindow window;
        auto *dock = new PlotDock("Profiles", "profiles", &window);
        window.addDockWidget(Qt::BottomDockWidgetArea, dock);
        window.resize(950, 650);
        window.show();
        auto create = [] {
            auto *view = new PlotPanelView;
            view->setObjectName("LayoutTest");
            auto *layout = new QVBoxLayout(view);
            auto *splitter = new QSplitter(view);
            splitter->setObjectName("main");
            splitter->addWidget(new QWidget);
            splitter->addWidget(new QWidget);
            layout->addWidget(splitter);
            return view;
        };
        auto *first = create();
        dock->addView(first, "First");
        auto *splitter = first->findChild<QSplitter *>();
        splitter->setSizes({200, 600});
        first->saveLayout();
        QSettings s;
        QVERIFY(s.contains("Dialogs/LayoutTest/splitter/main"));
        QVERIFY(!s.contains("Dialogs/LayoutTest/geometry"));
        // Old dialog geometry must not resize the main window or a floating dock.
        s.setValue("Dialogs/LayoutTest/geometry", QRect(1, 1, 200, 100));
        s.setValue("Dialogs/LayoutTest/toggle/mapTool", true);
        auto *second = create();
        auto *mapTool = new QAction(second);
        mapTool->setObjectName("mapTool");
        mapTool->setCheckable(true);
        mapTool->setProperty("noLayoutPersistence", true);
        const QRect geometry = window.geometry();
        dock->addView(second, "Second");
        QCOMPARE(window.geometry(), geometry);
        QVERIFY(!mapTool->isChecked());
        const auto sizes = second->findChild<QSplitter *>()->sizes();
        QVERIFY(sizes[1] > sizes[0] * 2);
        splitter->setSizes({600, 200});
        dock->reveal(first);
        QVERIFY(splitter->sizes()[0] > splitter->sizes()[1]);
    }
    /**
     *
     * @brief Require main-window state version2 to restore an empty plot dock from bottom to
     * right.
     * Checks dock area and zero tabs; no plot views, disk serialization or version mismatch.
     *
     */
    void layoutRestoresDockPositionsWithEmptyTabs()
    {
        QMainWindow first;
        auto *dock = new PlotDock("Profiles", "profiles", &first);
        first.addDockWidget(Qt::RightDockWidgetArea, dock);
        first.show();
        const auto state = first.saveState(2);
        QMainWindow second;
        auto *restored = new PlotDock("Profiles", "profiles", &second);
        second.addDockWidget(Qt::BottomDockWidgetArea, restored);
        QVERIFY(second.restoreState(state, 2));
        QCOMPARE(second.dockWidgetArea(restored), Qt::RightDockWidgetArea);
        QCOMPARE(restored->tabs()->count(), 0);
    }
    /**
     * @brief A tab closed as its project closes is deleted later. When the dock goes first, as
     * at the app's end, the dock no longer listens for that tab's end: its members are gone by
     * then (found 2026-12-21 as a crash in a test's teardown).
     */
    void aClosedTabGoingWithTheDockIsLetGo()
    {
        auto *window = new QMainWindow;
        auto *dock = new PlotDock("Terrain Profiles", "terrainProfiles", window);
        window->addDockWidget(Qt::BottomDockWidgetArea, dock);
        bool heard = false;
        auto *view = new EndWatchedView(dock, &heard);
        dock->addView(view, "Profile");
        view->close();
        QCOMPARE(dock->tabs()->count(), 0);
        delete window; // before the tab's deferred deletion comes round
        QVERIFY2(!heard, "the dock still listened for a tab it had let go");
    }
};
QTEST_MAIN(TestPlotDock)
#include "test_plotdock.moc"
