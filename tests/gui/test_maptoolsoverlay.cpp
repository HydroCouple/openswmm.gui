/**
 * @file      test_maptoolsoverlay.cpp
 * @brief     The map tool wheel and the playback strip
 *            (workplans/MAP_TOOL_WHEEL_AND_PLAYBACK_STRIP_2026-12-02.md): one wheel per map with
 *            the main window's own actions, the tab's ring, picking, keyboard access, free
 *            placement that keeps the open wheel on the map, fixed positions, hiding on every
 *            map, absence from Export Map; and the playback strip that replaced the Animation
 *            tab, shown only while the map has results and switchable from the View menu.
 *
 * Screenshots (light and dark, closed and open, Home and Model tabs, corner placement, the strip)
 * are written to MAP_TOOLS_OUTPUT for review. Settings go to an INI file there, not the user's.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "feature/featureroles.h"
#include "layers/featurelayer.h"
#include "layers/swmm2dresultslayer.h"
#include "map/mapcanvas.h"
#include "scene/globeview.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/models/maptoolsmodel.h"
#include "ui/panels/featurelayerpanel.h"
#include "ui/theme/reducedmotion.h"
#include "ui/theme/thememanager.h"
#include "ui/toolbars/compacttoolbarcontroller.h"
#include "ui/toolbars/ribbonsplitbutton.h"
#include "ui/widgets/cursorwindowslider.h"
#include "ui/widgets/maptoolsoverlay.h"
#include "ui/widgets/playbackstrip.h"

#include <QAccessible>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEnterEvent>
#include <QFile>
#include <QMainWindow>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>
#include <QMouseEvent>
#include <QPointer>
#include <QScopeGuard>
#include <QSettings>
#include <QTest>
#include <QTimer>
#include <QToolButton>

#include <algorithm>
#include <cmath>
#include <utility>

using openswmmvis::ui::CompactToolbarController;
using openswmmvis::ui::MapToolsModel;
using openswmmvis::ui::MapToolsOverlay;
using openswmmvis::ui::PlaybackStrip;
using openswmmvis::ui::RibbonSplitButton;
using openswmmvis::ui::ThemeManager;

namespace
{

QString outputDir()
{
    return QStringLiteral(MAP_TOOLS_OUTPUT);
}

/** @brief Every action on the wheel's items; a family counts all its members. */
QStringList actionNames(const QList<QToolButton *> &items)
{
    QStringList out;
    for (QToolButton *item : items) {
        if (auto *family = qobject_cast<RibbonSplitButton *>(item)) {
            for (QAction *member : family->members())
                out << member->objectName();
            continue;
        }
        out << item->defaultAction()->objectName();
    }
    return out;
}

QPointF centerOf(const QWidget *w)
{
    return QRectF(w->geometry()).center();
}

double distance(const QPointF &a, const QPointF &b)
{
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

void sendMouse(QWidget *widget, QEvent::Type type, const QPoint &global, Qt::MouseButton button,
               Qt::MouseButtons buttons)
{
    const QPointF local = widget->mapFromGlobal(QPointF(global));
    QMouseEvent event(type, local, QPointF(global), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(widget, &event);
}

/** @brief Press on the hub, move past the drag distance, then to @p target, and release. */
void dragHub(QToolButton *hub, const QPoint &target)
{
    const QPoint start = hub->mapToGlobal(hub->rect().center());
    sendMouse(hub, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    sendMouse(hub, QEvent::MouseMove, start + QPoint(-20, 12), Qt::NoButton, Qt::LeftButton);
    sendMouse(hub, QEvent::MouseMove, target, Qt::NoButton, Qt::LeftButton);
    sendMouse(hub, QEvent::MouseButtonRelease, target, Qt::LeftButton, Qt::NoButton);
}

} // namespace

class TestMapToolsOverlay : public QObject
{
    Q_OBJECT

    /** @brief Open the wheel with the mouse and wait for the fly-out to land. */
    bool openAndSettle()
    {
        if (!m_wheel->isOpen())
            m_wheel->hub()->click();
        return m_wheel->isOpen() && QTest::qWaitFor([this] { return !m_wheel->isAnimating(); });
    }

    bool closeAndSettle()
    {
        m_wheel->closeWheel(false);
        return QTest::qWaitFor([this] { return !m_wheel->isAnimating(); }) &&
               !m_wheel->items().first()->isVisible();
    }

    /** @return Whether every item of the open wheel is wholly on the map. */
    bool itemsOnTheMap() const
    {
        const QRectF map = QRectF(m_project->canvas()->rect());
        const double r = MapToolsOverlay::kItemDiameter / 2.0;
        for (QToolButton *item : m_wheel->items()) {
            const QPointF c = centerOf(item);
            if (!map.contains(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r)))
                return false;
        }
        return true;
    }

    void discardChanges(QTimer &discard)
    {
        discard.setInterval(10);
        connect(&discard, &QTimer::timeout, this, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                if (auto *button = box->button(QMessageBox::Discard))
                    button->click();
        });
        discard.start();
    }

    // ── Ribbon <-> wheel (workplans/MAP_TOOL_WHEEL_RIBBON_SYNC_2026-12-06.md) ──

    QAction *action(const char *name) const
    {
        return m_win->findChild<QAction *>(QLatin1String(name));
    }

    /** @return Whether @p a is one of the two latches (Edit Network, Edit Mode), which stay on
     *  beside a tool. */
    static bool isLatch(const QAction *a)
    {
        return a && (a->objectName() == QLatin1String("actionEditExisting") ||
                     a->objectName() == QLatin1String("actionFeatureEditMode"));
    }

    /** @return The map tools: checkable wheel actions of every tab but the latches. */
    QList<QAction *> mapTools() const
    {
        QList<QAction *> out;
        for (QAction *a : m_model->allActions())
            if (a->isCheckable() && !isLatch(a))
                out << a;
        return out;
    }

    /** @return The ribbon's faces for @p tool: buttons anywhere in the window but on a wheel. */
    QList<QToolButton *> ribbonFaces(QAction *tool) const
    {
        const auto wheels = m_win->findChildren<MapToolsOverlay *>();
        QList<QToolButton *> out;
        for (QToolButton *button : m_win->findChildren<QToolButton *>()) {
            if (button->defaultAction() != tool)
                continue;
            if (std::none_of(wheels.cbegin(), wheels.cend(),
                             [button](MapToolsOverlay *w) { return w->isAncestorOf(button); }))
                out << button;
        }
        return out;
    }

    /** @return The wheel item that shows @p tool: its own item, or its family's. */
    QToolButton *wheelItem(QAction *tool) const
    {
        for (QToolButton *item : m_wheel->items()) {
            if (auto *family = qobject_cast<RibbonSplitButton *>(item)) {
                if (family->members().contains(tool))
                    return item;
            } else if (item->defaultAction() == tool) {
                return item;
            }
        }
        return nullptr;
    }

    /** @return Empty when @p tool is the one map tool on, and shown on, everywhere: its action,
     *  its ribbon faces, its wheel item (a family's face showing it) and the hub; otherwise what
     *  differs. */
    QString shownEverywhere(QAction *tool) const
    {
        QStringList wrong;
        const auto name = [](const QAction *a) { return a->objectName(); };
        for (QAction *a : mapTools()) {
            const bool on = a == tool;
            if (a->isChecked() != on)
                wrong << QStringLiteral("action %1 %2")
                             .arg(name(a), QLatin1String(on ? "off" : "on"));
            for (QToolButton *face : ribbonFaces(a))
                if (face->isChecked() != on)
                    wrong << QStringLiteral("ribbon %1 %2")
                                 .arg(name(a), QLatin1String(on ? "off" : "on"));
        }
        QToolButton *mine = wheelItem(tool);
        for (QToolButton *item : m_wheel->items()) {
            if (isLatch(item->defaultAction()))
                continue;
            const QString label = item->accessibleName().isEmpty() ? name(item->defaultAction())
                                                                   : item->accessibleName();
            if (item == mine && (!item->isChecked() || item->defaultAction() != tool))
                wrong << QStringLiteral("wheel %1 shows %2 %3")
                             .arg(label, name(item->defaultAction()),
                                  QLatin1String(item->isChecked() ? "on" : "off"));
            else if (item != mine && item->isChecked())
                wrong << QStringLiteral("wheel %1 on").arg(label);
        }
        const QString hub = QStringLiteral("Map tools: %1")
                                .arg(tool->text().remove(QLatin1Char('&')).remove(u'…').trimmed());
        if (!m_wheel->isOpen() && m_wheel->hub()->accessibleName() != hub)
            wrong << QStringLiteral("hub \"%1\"").arg(m_wheel->hub()->accessibleName());
        return wrong.join(QStringLiteral("; "));
    }

    bool showTab(const QString &tab)
    {
        m_controller->setTabVisible(tab, true);
        m_controller->setCurrentTab(tab);
        return QTest::qWaitFor([&] { return m_model->context() == tab; });
    }

    /** @brief Click @p tool's face on the current ribbon tab; without one, trigger it, as a
     *  shortcut or the command palette does. @return Whether a ribbon face was clicked. */
    /** @brief Widens the window until Home > Navigate is open, not folded: at 1600 px its eight
     *  faces (2026-12-17) fold, and the ribbon faces these tests click are in its menu.
     *  @return The size to give back. */
    QSize wideEnoughForNavigate()
    {
        const QSize size = m_win->size();
        m_win->resize(1920, size.height());
        QCoreApplication::processEvents();
        QTest::qWait(60); // the compactor solves on a zero timer
        return size;
    }

    bool chooseOutsideTheWheel(QAction *tool)
    {
        // Right after a tab change the ribbon lays its groups out on the next pass.
        const QList<QToolButton *> faces = ribbonFaces(tool);
        QToolButton *shown = nullptr;
        QTest::qWaitFor(
            [&] {
                for (QToolButton *face : faces)
                    if (face->isVisible())
                        shown = face;
                return shown || faces.isEmpty();
            },
            2000);
        if (shown) {
            QTest::mouseClick(shown, Qt::LeftButton, Qt::NoModifier, shown->rect().center());
            return true;
        }
        tool->trigger();
        return false;
    }

    /** @brief Pick @p tool on the open wheel: click its item, or its family member as the
     *  family's menu does (the member's action, then the menu's triggered). */
    bool chooseOnTheWheel(QAction *tool)
    {
        if (!m_wheel->isOpen())
            m_wheel->hub()->click();
        QToolButton *item = wheelItem(tool);
        if (!m_wheel->isOpen() || !item)
            return false;
        if (auto *family = qobject_cast<RibbonSplitButton *>(item)) {
            tool->activate(QAction::Trigger);
            emit family->menu()->triggered(tool);
        } else {
            item->click();
        }
        return !m_wheel->isOpen();
    }

private slots:
    void initTestCase()
    {
        QDir().mkpath(outputDir());
        QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMMapToolsTests"));
        QCoreApplication::setApplicationName(QStringLiteral("MapTools"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           outputDir() + QStringLiteral("/settings"));
        QSettings().clear();
        // Replay a real saved window layout (a copy of the app's preferences file) on request,
        // to check where the playback strip lands with a layout saved before it existed.
        if (const QString plist = qEnvironmentVariable("MAP_TOOLS_WINDOW_STATE_PLIST");
            !plist.isEmpty()) {
            QSettings owner(plist, QSettings::NativeFormat);
            const QByteArray state =
                owner.value(QStringLiteral("SWMMVis::MainWindow/SWMMVis::WindowState"))
                    .toByteArray();
            QVERIFY2(!state.isEmpty(), "no SWMMVis::MainWindow/SWMMVis::WindowState in the plist");
            QSettings().setValue(QStringLiteral("SWMMVis::MainWindow/SWMMVis::WindowState"), state);
            qInfo("replaying a saved window layout of %lld bytes", qlonglong(state.size()));
        }
        openswmmvis::ui::setMotionReduced(false);
        ThemeManager::instance()->setMode(ThemeManager::Mode::Light); // "_light" shots, any OS

        m_win = new SWMMVis(nullptr);
        m_win->resize(1600, 1300);
        m_win->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_win));
        QVERIFY(QMetaObject::invokeMethod(m_win, "onNewProject", Qt::DirectConnection));
        QTRY_COMPARE(m_win->findChildren<SWMMVisProjectWindow *>().size(), 1);
        m_project = m_win->findChildren<SWMMVisProjectWindow *>().first();
        auto *mdi = m_win->findChild<QMdiArea *>();
        QTRY_COMPARE(mdi->activeSubWindow(), static_cast<QMdiSubWindow *>(m_project.data()));
        m_project->showMaximized();
        m_model = m_win->findChild<MapToolsModel *>();
        m_controller = m_win->findChild<CompactToolbarController *>();
        m_strip = m_win->findChild<PlaybackStrip *>();
        QVERIFY(m_model && m_controller && m_strip);
        m_wheel = MapToolsOverlay::forCanvas(m_project->canvas());
        QVERIFY2(m_wheel, "no tool wheel on the project's map");
        m_controller->setCurrentTab(QStringLiteral("home"));
        QTRY_VERIFY(m_wheel->isVisible());
        // Room for the whole wheel with the Model ring.
        QTRY_VERIFY(m_project->canvas()->height() > 640);
    }

    void cleanupTestCase()
    {
        m_controller->setCurrentTab(QStringLiteral("home"));
        QTimer discard;
        discardChanges(discard);
        if (m_project)
            m_project->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        m_win->close();
        delete m_win;
        m_win = nullptr;
    }

    /** @brief Closed, the wheel is one hub on the right edge a quarter of the way down, showing
     *  the current tool; pressed, the core tools fly out to the inner ring, opening toward the
     *  middle of the map, in order. */
    void hubOpensTheCoreRing()
    {
        MapCanvas *canvas = m_project->canvas();
        QCOMPARE(m_wheel->geometry(), canvas->rect());
        QVERIFY(!m_wheel->isOpen());
        const QPointF rest = centerOf(m_wheel->hub());
        const double reach = MapToolsOverlay::kInset + 44.0; // hub reach, see the overlay
        QVERIFY(std::abs(rest.x() - (canvas->width() - reach)) <= 1.0);
        QVERIFY(std::abs(rest.y() - (reach + 0.25 * (canvas->height() - 2 * reach))) <= 1.0);
        for (QToolButton *item : m_wheel->items())
            QVERIFY(!item->isVisible());
        m_win->findChild<QAction *>(QStringLiteral("actionSelect"))->trigger();
        QTRY_COMPARE(m_wheel->hub()->accessibleName(), QStringLiteral("Map tools: Select"));
        QVERIFY(canvas->grab().save(outputDir() + QStringLiteral("/closed_light.png")));

        QVERIFY(openAndSettle());
        QCOMPARE(m_wheel->hub()->accessibleName(), QStringLiteral("Close map tools"));
        QCOMPARE(m_wheel->coreCount(), 9);
        QCOMPARE(actionNames(m_wheel->items()),
                 (QStringList{"actionSelect", "actionSelectByPolygon", "actionPan", "actionZoomIn",
                              "actionZoomOut", "actionZoomExtent", "actionZoomToSelection",
                              "actionIdentify", "actionMeasure"}));
        const QPointF center = m_wheel->openCenter();
        for (QToolButton *item : m_wheel->items()) {
            QVERIFY(item->isVisible());
            const double d = distance(centerOf(item), center);
            QVERIFY2(
                std::abs(d - MapToolsOverlay::kInnerRadius) <= 1.5,
                qPrintable(
                    QStringLiteral("%1 at %2").arg(item->defaultAction()->objectName()).arg(d)));
            QVERIFY(centerOf(item).x() < center.x()); // the ring opens left, toward the map
        }
        // First at the top, last at the bottom.
        QVERIFY(centerOf(m_wheel->items().first()).y() < center.y());
        QVERIFY(centerOf(m_wheel->items().last()).y() > center.y());
        QVERIFY(itemsOnTheMap());
        QVERIFY(canvas->grab().save(outputDir() + QStringLiteral("/open_home_light.png")));
    }

    /** @brief Picking a tool folds the wheel into the hub, which then shows that tool; the
     *  tool is the main window's action, checked everywhere. */
    void pickingFoldsAndTheHubShowsThePick()
    {
        QVERIFY(openAndSettle());
        auto *pan = m_win->findChild<QAction *>(QStringLiteral("actionPan"));
        QToolButton *panItem = m_wheel->items().at(2);
        QCOMPARE(panItem->defaultAction(), pan);
        panItem->click();
        QVERIFY(pan->isChecked());
        QVERIFY(!m_wheel->isOpen());
        QTRY_VERIFY(!m_wheel->isAnimating());
        QVERIFY(!panItem->isVisible());
        QTRY_COMPARE(m_wheel->hub()->accessibleName(), QStringLiteral("Map tools: Pan"));
        // A tool picked elsewhere (the ribbon, a shortcut) shows on the hub too.
        m_win->findChild<QAction *>(QStringLiteral("actionSelect"))->trigger();
        QTRY_COMPARE(m_wheel->hub()->accessibleName(), QStringLiteral("Map tools: Select"));
    }

    /** @brief Each tab puts its canvas modes on the outer ring under its chip; families list
     *  their members when pressed; Home adds none. */
    void outerRingFollowsTheTab()
    {
        struct Expect {
            const char *tab;
            QStringList extra;
            int items;
        };
        const QList<Expect> cases = {
            {"home", {}, 0},
            {"model",
             {"actionEditExisting", "actionAddJunction", "actionAddOutfall", "actionAddStorage",
              "actionAddFlowDivider", "actionAddVirtualJunction", "actionAddInletJunction",
              "actionAddLidNode", "actionAddPipe", "actionAddPump", "actionAddOrifice",
              "actionAddWeir", "actionAddOutlet", "actionAddSubcatchment", "actionRainGauge"},
             4},
            {"features",
             {"actionFeatureEditMode", "actionFeatureEditVertex", "actionFeatureMove",
              "actionFeatureDrawPoint", "actionFeatureDrawLine", "actionFeatureDrawPolygon"},
             4},
            {"mesh2d",
             {"actionPick2DCells", "actionMeshSelectVertex", "actionMeshSelectEdge",
              "actionMeshProfile"},
             4},
            {"terrain", {"actionTerrainProfile"}, 1},
            {"analysis", {"actionPlotProfile", "actionPlotProfile2D"}, 2},
        };
        QVERIFY(openAndSettle());
        for (const Expect &e : cases) {
            const QString tab = QLatin1String(e.tab);
            m_controller->setTabVisible(tab, true);
            m_controller->setCurrentTab(tab);
            QTRY_COMPARE(m_model->context(), tab);
            QVERIFY2(m_wheel->isOpen(), "a tab change keeps the wheel open");
            const QList<QToolButton *> outer = m_wheel->items().mid(m_wheel->coreCount());
            QCOMPARE(outer.size(), e.items);
            QCOMPARE(actionNames(outer), e.extra);
            for (QToolButton *item : outer) {
                QVERIFY(item->isVisible());
                const double d = distance(centerOf(item), m_wheel->openCenter());
                QVERIFY2(std::abs(d - MapToolsOverlay::kOuterRadius) <= 1.5,
                         qPrintable(QStringLiteral("%1: %2 at %3, map %4x%5, item %6,%7 %8x%9")
                                        .arg(tab, item->accessibleName())
                                        .arg(d)
                                        .arg(m_project->canvas()->width())
                                        .arg(m_project->canvas()->height())
                                        .arg(item->x())
                                        .arg(item->y())
                                        .arg(item->width())
                                        .arg(item->height())));
            }
        }
        m_controller->setCurrentTab(QStringLiteral("model"));
        QTRY_COMPARE(m_model->context(), QStringLiteral("model"));
        QStringList families;
        for (QToolButton *item : m_wheel->items())
            if (qobject_cast<RibbonSplitButton *>(item)) {
                families << item->accessibleName();
                QCOMPARE(item->popupMode(), QToolButton::InstantPopup);
                QVERIFY(item->menu());
            }
        QCOMPARE(families, (QStringList{"Add Node", "Add Link", "Add Catchment"}));
        QVERIFY(itemsOnTheMap());
        QVERIFY(m_project->canvas()->grab().save(outputDir() +
                                                 QStringLiteral("/open_model_light.png")));

        // Choosing a family member picks it and folds the wheel.
        // The outer ring follows the core ring: Edit Existing, then the Add Node family.
        auto *addNode =
            qobject_cast<RibbonSplitButton *>(m_wheel->items().at(m_wheel->coreCount() + 1));
        QVERIFY(addNode);
        QAction *outfall = m_win->findChild<QAction *>(QStringLiteral("actionAddOutfall"));
        QVERIFY(addNode->members().contains(outfall));
        emit addNode->menu()->triggered(outfall);
        QVERIFY(!m_wheel->isOpen());
        QTRY_VERIFY(!m_wheel->isAnimating());
        m_controller->setCurrentTab(QStringLiteral("home"));
        QTRY_COMPARE(m_model->context(), QStringLiteral("home"));
        m_win->findChild<QAction *>(QStringLiteral("actionSelect"))->trigger();
    }

    /** @brief Items are 44 px circles with a larger press area, every item has a name, the
     *  detail text says how to use the tool, and the hub says what it does. */
    void accessibleNamesTargetsAndDetail()
    {
        QCOMPARE(m_wheel->accessibleName(), QStringLiteral("Map tools"));
        QVERIFY(openAndSettle());
        for (QToolButton *item : m_wheel->items()) {
            QVERIFY(item->width() >= MapToolsOverlay::kItemDiameter);
            QAccessibleInterface *face = QAccessible::queryAccessibleInterface(item);
            QVERIFY(face);
            QVERIFY(!face->text(QAccessible::Name).isEmpty());
            QVERIFY(item->focusPolicy() & Qt::TabFocus);
        }
        QVERIFY(m_wheel->hub()->width() >= MapToolsOverlay::kHubDiameter);
        QVERIFY(!m_wheel->hub()->accessibleDescription().isEmpty());

        auto *select = m_win->findChild<QAction *>(QStringLiteral("actionSelect"));
        const QString tip = MapToolsOverlay::toolTipFor(select);
        QVERIFY2(tip.startsWith(QStringLiteral("Select")), qPrintable(tip));
        QVERIFY2(tip.contains(QStringLiteral("Shift adds")), qPrintable(tip));
        auto *extent = m_win->findChild<QAction *>(QStringLiteral("actionZoomExtent"));
        QVERIFY2(MapToolsOverlay::toolTipFor(extent).contains(
                     extent->shortcut().toString(QKeySequence::NativeText)),
                 qPrintable(MapToolsOverlay::toolTipFor(extent)));
        QCOMPARE(m_wheel->items().at(0)->accessibleDescription(),
                 MapToolsOverlay::toolTipFor(select).section(QLatin1Char('\n'), 1, 1));
        QVERIFY(closeAndSettle());
    }

    /** @brief F6 reaches the hub; Enter opens the wheel on the current tool; arrows, Home and
     *  End move around it; Space picks and returns to the hub; Esc folds it, and Esc again (or
     *  F6) returns to the map. */
    void keyboardOpensMovesAndPicks()
    {
        auto *focusAction = m_win->findChild<QAction *>(QStringLiteral("actionFocusMapTools"));
        QVERIFY(focusAction);
        QCOMPARE(focusAction->shortcut(), QKeySequence(Qt::Key_F6));
        MapCanvas *canvas = m_project->canvas();
        canvas->setFocus();
        QTRY_VERIFY(canvas->hasFocus());
        m_win->findChild<QAction *>(QStringLiteral("actionSelect"))->trigger();

        focusAction->trigger();
        QToolButton *hub = m_wheel->hub();
        QTRY_VERIFY(hub->hasFocus());
        QTest::keyClick(hub, Qt::Key_Return);
        QVERIFY(m_wheel->isOpen());
        const QList<QToolButton *> items = m_wheel->items();
        QTRY_VERIFY(items.first()->hasFocus()); // Select is the current tool
        QTest::keyClick(items.first(), Qt::Key_Down);
        QTRY_VERIFY(items.at(1)->hasFocus());
        QTest::keyClick(items.at(1), Qt::Key_End);
        QTRY_VERIFY(items.last()->hasFocus());
        QTest::keyClick(items.last(), Qt::Key_Home);
        QTRY_VERIFY(items.first()->hasFocus());
        QTest::keyClick(items.first(), Qt::Key_Up); // wraps
        QTRY_VERIFY(items.last()->hasFocus());
        QVERIFY(m_wheel->grab().save(outputDir() + QStringLiteral("/keyboard_focus_light.png")));

        auto *measure = m_win->findChild<QAction *>(QStringLiteral("actionMeasure"));
        QCOMPARE(items.last()->defaultAction(), measure);
        QTest::keyClick(items.last(), Qt::Key_Space);
        QTRY_VERIFY(measure->isChecked());
        QVERIFY(!m_wheel->isOpen());
        QTRY_VERIFY(hub->hasFocus());

        QTest::keyClick(hub, Qt::Key_Return);
        QVERIFY(m_wheel->isOpen());
        QTRY_VERIFY(items.last()->hasFocus()); // now Measure is current
        QTest::keyClick(items.last(), Qt::Key_Escape);
        QVERIFY(!m_wheel->isOpen());
        QTRY_VERIFY(hub->hasFocus());
        QTest::keyClick(hub, Qt::Key_Escape);
        QTRY_VERIFY(canvas->hasFocus());

        focusAction->trigger();
        QTRY_VERIFY(hub->hasFocus());
        focusAction->trigger(); // again: back to the map
        QTRY_VERIFY(canvas->hasFocus());
        m_win->findChild<QAction *>(QStringLiteral("actionSelect"))->trigger();
        QTRY_VERIFY(!m_wheel->isAnimating());
    }

    /** @brief A real mouse click on an item picks its tool. The items take only keyboard focus,
     *  so the press gives the map focus; that must not fold the wheel, or the item flies out
     *  from under the mouse before the release lands. The hub then keeps showing the pick. */
    void mousePressOnAnItemPicksItsTool()
    {
        QVERIFY(openAndSettle());
        auto *measure = m_win->findChild<QAction *>(QStringLiteral("actionMeasure"));
        QToolButton *item = m_wheel->items().last();
        QCOMPARE(item->defaultAction(), measure);
        QVERIFY(!measure->isChecked());
        const QPointF before = centerOf(item);
        const QPoint at = item->rect().center();
        QTest::mousePress(item, Qt::LeftButton, Qt::NoModifier, at);
        // What a press on a widget without click focus does: the nearest ancestor that takes it
        // (the map) gets the focus.
        m_project->canvas()->setFocus(Qt::MouseFocusReason);
        QVERIFY2(m_wheel->isOpen(), "the press folded the wheel");
        QTest::qWait(300); // a slow click, longer than the fold animation would take
        QVERIFY(m_wheel->isOpen());
        QCOMPARE(centerOf(item), before);
        QTest::mouseRelease(item, Qt::LeftButton, Qt::NoModifier, at);
        QVERIFY2(measure->isChecked(), "the release did not pick the tool");
        QVERIFY(!m_wheel->isOpen());
        QTRY_VERIFY(!m_wheel->isAnimating());
        QTRY_COMPARE(m_wheel->hub()->accessibleName(), QStringLiteral("Map tools: Measure"));
        QTest::qWait(300);
        QVERIFY2(measure->isChecked(), "the pick did not persist");
        QCOMPARE(m_wheel->hub()->accessibleName(), QStringLiteral("Map tools: Measure"));
        m_win->findChild<QAction *>(QStringLiteral("actionSelect"))->trigger();
    }

    /** @brief The hub lies flat: its shadow appears only while pointed at (or keyboard-focused)
     *  and goes when the pointer leaves, so an idle pointer never repaints anything soft. */
    void hubShadowOnlyOnHover()
    {
        MapCanvas *canvas = m_project->canvas();
        QToolButton *hub = m_wheel->hub();
        QVERIFY(!m_wheel->isHubLifted());
        // What the window system sends when the pointer crosses into and out of the hub
        // (QTest::mouseMove delivers moves without the enter/leave pair).
        const QPointF at = QRectF(hub->rect()).center();
        QEnterEvent enter(at, hub->mapTo(m_win, at.toPoint()), hub->mapToGlobal(at.toPoint()));
        QApplication::sendEvent(hub, &enter);
        QTRY_VERIFY(m_wheel->isHubLifted());
        QTest::qWait(200); // the fade-in
        QVERIFY(canvas->grab().save(outputDir() + QStringLiteral("/hub_hover_light.png")));
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(hub, &leave);
        QTRY_VERIFY(!m_wheel->isHubLifted());
        hub->setFocus(Qt::TabFocusReason);
        QTRY_VERIFY(m_wheel->isHubLifted());
        canvas->setFocus(Qt::OtherFocusReason);
        QTRY_VERIFY(!m_wheel->isHubLifted());
    }

    /** @brief A press anywhere off the tools folds the open wheel. */
    void pressOffTheToolsFolds()
    {
        QVERIFY(openAndSettle());
        const QPoint far(20, m_project->canvas()->height() - 20);
        QTest::mouseClick(m_wheel, Qt::LeftButton, Qt::NoModifier, far);
        QVERIFY(!m_wheel->isOpen());
        QTRY_VERIFY(!m_wheel->isAnimating());
    }

    /** @brief The hub can be dragged anywhere on the map; the place is saved as fractions of
     *  the map; the wheel then opens toward the middle and slides inward to stay on the map. A
     *  drag does not open the wheel. */
    void dragPlacesTheHubAnywhere()
    {
        MapCanvas *canvas = m_project->canvas();
        dragHub(m_wheel->hub(), canvas->mapToGlobal(canvas->rect().center()));
        QVERIFY(!m_wheel->isOpen());
        QVERIFY2(std::abs(m_model->position().x() - 0.5) < 0.02,
                 qPrintable(QStringLiteral("dropped at %1,%2; hub %3,%4")
                                .arg(m_model->position().x())
                                .arg(m_model->position().y())
                                .arg(centerOf(m_wheel->hub()).x())
                                .arg(centerOf(m_wheel->hub()).y())));
        QVERIFY(std::abs(m_model->position().y() - 0.5) < 0.02);
        QVERIFY(distance(centerOf(m_wheel->hub()), QRectF(canvas->rect()).center()) < 3.0);
        QSettings settings;
        QCOMPARE(settings.value(QStringLiteral("SWMMVis::MapTools/X")).toDouble(),
                 m_model->position().x());
        MapToolsModel next; // the next session starts where this one left off
        QCOMPARE(next.position(), m_model->position());
        QVERIFY(openAndSettle());
        QVERIFY(itemsOnTheMap());
        QVERIFY(canvas->grab().save(outputDir() + QStringLiteral("/open_middle_light.png")));
        QVERIFY(closeAndSettle());

        // Dragged far off the map, it stays on it, in the corner.
        dragHub(m_wheel->hub(),
                canvas->mapToGlobal(QPoint(canvas->width() + 400, canvas->height() + 400)));
        QCOMPARE(m_model->position(), QPointF(1.0, 1.0));
        QVERIFY(QRectF(canvas->rect()).contains(m_wheel->hub()->geometry()));
        m_controller->setCurrentTab(QStringLiteral("model"));
        QTRY_COMPARE(m_model->context(), QStringLiteral("model"));
        QVERIFY(openAndSettle());
        QVERIFY2(itemsOnTheMap(), "the wheel opened in a corner must slide onto the map");
        QVERIFY(distance(m_wheel->openCenter(), m_wheel->restCenter()) > 10.0);
        // The rings open up and to the left, toward the middle.
        for (QToolButton *item : m_wheel->items())
            QVERIFY(centerOf(item).x() <= m_wheel->openCenter().x() + 1.0 ||
                    centerOf(item).y() <= m_wheel->openCenter().y() + 1.0);
        QVERIFY(canvas->grab().save(outputDir() + QStringLiteral("/open_corner_model_light.png")));
        QVERIFY(closeAndSettle());
        QTRY_VERIFY(distance(centerOf(m_wheel->hub()), m_wheel->restCenter()) < 1.0);
        m_controller->setCurrentTab(QStringLiteral("home"));
        QTRY_COMPARE(m_model->context(), QStringLiteral("home"));
    }

    /** @brief The fixed positions (hub context menu and View > Map Tools Position) place the
     *  wheel without dragging (WCAG 2.5.7). */
    void menuPlacesWithoutDragging()
    {
        auto *viewMenu = m_win->findChild<QMenu *>(QStringLiteral("menuMapToolsPosition"));
        QVERIFY(viewMenu);
        emit viewMenu->aboutToShow();
        QStringList labels;
        for (QAction *action : viewMenu->actions())
            labels << action->text();
        QCOMPARE(labels,
                 (QStringList{"Top Left", "Top Center", "Top Right", "Middle Left", "Middle Right",
                              "Bottom Left", "Bottom Center", "Bottom Right"}));
        QVERIFY(viewMenu->actions().at(7)->isChecked()); // where the drag above left it

        viewMenu->actions().at(0)->trigger(); // Top Left
        QCOMPARE(m_model->position(), QPointF(0.0, 0.0));
        const double reach = MapToolsOverlay::kInset + 44.0;
        QVERIFY(distance(centerOf(m_wheel->hub()), QPointF(reach, reach)) <= 1.0);
        QVERIFY(openAndSettle());
        QVERIFY(itemsOnTheMap());
        QVERIFY(closeAndSettle());

        QMenu hubMenu;
        MapToolsOverlay::populateMenu(&hubMenu, m_model, true);
        QVERIFY(hubMenu.actions().last()->text() == QStringLiteral("Hide Map Tools"));
        hubMenu.actions().at(4)->trigger(); // Middle Right
        QCOMPARE(m_model->position(), QPointF(1.0, 0.5));
        m_model->setPosition(MapToolsModel::defaultPosition());
    }

    /** @brief With reduced motion the wheel opens and folds at once. */
    void reducedMotionSkipsTheFlyOut()
    {
        openswmmvis::ui::setMotionReduced(true);
        m_wheel->hub()->click();
        QVERIFY(m_wheel->isOpen());
        QVERIFY(!m_wheel->isAnimating());
        QVERIFY(itemsOnTheMap());
        for (QToolButton *item : m_wheel->items())
            QVERIFY(item->isVisible());
        m_wheel->closeWheel(false);
        QVERIFY(!m_wheel->isAnimating());
        QVERIFY(!m_wheel->items().first()->isVisible());
        openswmmvis::ui::setMotionReduced(false);
    }

    /** @brief View > Map Tools hides and shows the wheel; Hide in the hub's menu unchecks the
     *  View entry; F6 brings a hidden wheel back. Hiding applies to every map: a window opened
     *  while hidden starts hidden, and showing brings every wheel back. */
    void hidingAppliesToEveryMapView()
    {
        auto *mdi = m_win->findChild<QMdiArea *>();
        auto *show = m_win->findChild<QAction *>(QStringLiteral("actionShowMapTools"));
        QVERIFY(mdi && show && show->isCheckable() && show->isChecked());

        QMenu hubMenu;
        MapToolsOverlay::populateMenu(&hubMenu, m_model, true);
        hubMenu.actions().last()->trigger(); // Hide Map Tools
        QTRY_VERIFY(!m_wheel->isVisible());
        QVERIFY(!show->isChecked());
        m_win->findChild<QAction *>(QStringLiteral("actionFocusMapTools"))->trigger();
        QTRY_VERIFY(m_wheel->isVisible());
        QVERIFY(show->isChecked());

        const auto openProject = [this]() -> SWMMVisProjectWindow * {
            const auto before = m_win->findChildren<SWMMVisProjectWindow *>();
            if (!QMetaObject::invokeMethod(m_win, "onNewProject", Qt::DirectConnection))
                return nullptr;
            if (!QTest::qWaitFor([&] {
                    return m_win->findChildren<SWMMVisProjectWindow *>().size() > before.size();
                }))
                return nullptr;
            for (auto *window : m_win->findChildren<SWMMVisProjectWindow *>())
                if (!before.contains(window))
                    return window;
            return nullptr;
        };
        const auto wheelShown = [](SWMMVisProjectWindow *window) {
            const MapToolsOverlay *wheel = MapToolsOverlay::forCanvas(window->canvas());
            return wheel && wheel->isVisibleTo(window->canvas());
        };

        QPointer<SWMMVisProjectWindow> second = openProject();
        QVERIFY(second);
        QVERIFY(wheelShown(m_project) && wheelShown(second));
        // Opening the wheel on one map leaves the other closed.
        auto *secondWheel = MapToolsOverlay::forCanvas(second->canvas());
        secondWheel->hub()->click();
        QVERIFY(secondWheel->isOpen() && !m_wheel->isOpen());

        show->trigger(); // View > Map Tools off
        QVERIFY(!show->isChecked());
        QVERIFY(!wheelShown(m_project));
        QVERIFY(!wheelShown(second));
        QVERIFY(!secondWheel->isOpen());
        QPointer<SWMMVisProjectWindow> third = openProject();
        QVERIFY(third);
        QVERIFY2(!wheelShown(third), "a window opened while hidden must start hidden");
        QVERIFY(!QSettings().value(QStringLiteral("SWMMVis::MapTools/Visible"), true).toBool());
        QVERIFY(third->canvas()->grab().save(outputDir() + QStringLiteral("/hidden_light.png")));

        show->trigger(); // and on again
        QVERIFY(show->isChecked());
        for (SWMMVisProjectWindow *window : {m_project.data(), second.data(), third.data()})
            QVERIFY(wheelShown(window));

        QTimer discard;
        discardChanges(discard);
        third->close();
        second->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTRY_COMPARE(m_win->findChildren<SWMMVisProjectWindow *>().size(), 1);
        mdi->setActiveSubWindow(m_project);
        m_project->showMaximized();
        m_project->canvas()->setFocus();
    }

    /** @brief Export Map leaves the wheel out, closed or open. */
    void exportMapLeavesTheWheelOut()
    {
        MapCanvas canvas;
        canvas.resize(700, 500);
        canvas.setExtent({0, 0, 100, 100}, false);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        MapToolsModel model;
        model.setVisible(true);
        auto *wheel = new MapToolsOverlay(&canvas, &model);
        QVERIFY(wheel->isVisible());
        QString error;
        const QImage closed = canvas.captureMap(&error).toImage();
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(wheel->isVisible()); // shown again after the capture
        openswmmvis::ui::setMotionReduced(true);
        wheel->openWheel(false);
        const QImage open = canvas.captureMap(&error).toImage();
        openswmmvis::ui::setMotionReduced(false);
        wheel->hide();
        const QImage without = canvas.captureMap(&error).toImage();
        QCOMPARE(closed, without);
        QCOMPARE(open, without);
    }

    /** @brief The strip sits in the central area directly under the map (the MDI area), as wide
     *  as it, above the bottom panels and the status bar, where Composer keeps its time bar. It
     *  is not a main-window toolbar, so a saved window layout cannot move it (with
     *  MAP_TOOLS_WINDOW_STATE_PLIST set, a real one is replayed). */
    void playbackStripSitsUnderTheMap()
    {
        auto *mdi = m_win->findChild<QMdiArea *>();
        QVERIFY(mdi);
        QWidget *central = m_win->centralWidget();
        QVERIFY(central->isAncestorOf(mdi));
        QVERIFY(central->isAncestorOf(m_strip));
        QCOMPARE(m_win->toolBarArea(m_strip), Qt::NoToolBarArea);
        QVERIFY(!m_strip->isFloating());
        QVERIFY(!m_strip->isMovable());
        auto *results = new SWMM2DResultsLayer;
        m_project->canvas()->addLayer(results, false);
        QTRY_VERIFY(m_strip->isVisible());
        QCoreApplication::processEvents();
        const auto inWindow = [this](const QWidget *w) {
            return QRect(w->mapTo(m_win, QPoint(0, 0)), w->size());
        };
        const QRect strip = inWindow(m_strip);
        const QRect map = inWindow(mdi);
        qInfo("strip %d,%d %dx%d under map %d,%d %dx%d in window %dx%d", strip.x(), strip.y(),
              strip.width(), strip.height(), map.x(), map.y(), map.width(), map.height(),
              m_win->width(), m_win->height());
        QCOMPARE(strip.width(), map.width());
        QCOMPARE(strip.x(), map.x());
        QVERIFY2(strip.top() > map.bottom() && strip.top() - map.bottom() <= 2,
                 "the strip is not directly under the map");
        // The bottom dock area is always below the central widget, so "above the bottom
        // panels" follows from the strip being inside it.
        QVERIFY(strip.bottom() < m_win->statusBar()->geometry().top());
        const int index = m_project->canvas()->layers().indexOf(results);
        delete m_project->canvas()->takeLayer(index, false);
        QTRY_VERIFY(m_strip->isHidden());
    }

    /** @brief The Animation tab is gone; the playback strip sits above the status bar, holds
     *  every option the tab had (Pause through the Play button and its menu entry), and its
     *  toggles are checkboxes to assistive technology. */
    void playbackStripHoldsEveryAnimationOption()
    {
        QVERIFY(!m_controller->tabIds().contains(QStringLiteral("results")));
        QVERIFY(!m_win->findChild<QToolBar *>(QStringLiteral("toolBarAnimation")));
        QVERIFY(m_win->centralWidget()->isAncestorOf(m_strip));
        QCOMPARE(m_strip->height(), PlaybackStrip::kHeight);

        QStringList order;
        for (QAction *action : m_strip->actions()) {
            QWidget *w = m_strip->widgetForAction(action);
            if (action->isSeparator()) {
                order << QStringLiteral("|");
            } else if (auto *button = qobject_cast<QToolButton *>(w)) {
                order << button->defaultAction()->objectName();
            } else if (qobject_cast<QCheckBox *>(w)) {
                order << w->objectName();
            } else if (qobject_cast<openswmmvis::ui::CursorWindowSlider *>(w)) {
                order << QStringLiteral("slider");
            } else if (qobject_cast<QDateTimeEdit *>(w)) {
                order << QStringLiteral("time");
            } else if (qobject_cast<QDoubleSpinBox *>(w)) {
                order << QStringLiteral("window");
            } else if (qobject_cast<QComboBox *>(w)) {
                order << QStringLiteral("speed");
            }
        }
        QCOMPARE(order, (QStringList{"actionSkipBack", "actionPlay", "actionStop",
                                     "actionSkipForward", "animationCycle", "slider", "time",
                                     "window", "speed", "|", "actionShowLegend",
                                     "showAnimationTime", "liveRendering", "actionSetStyle"}));

        // Pause has no button of its own; it stays in the menu.
        auto *pause = m_win->findChild<QAction *>(QStringLiteral("actionPause"));
        QVERIFY(pause && !pause->associatedObjects().isEmpty());
        bool inMenu = false;
        for (QObject *owner : pause->associatedObjects())
            inMenu = inMenu || qobject_cast<QMenu *>(owner);
        QVERIFY(inMenu);
        // Play reads as Pause while playing.
        auto *play = m_win->findChild<QAction *>(QStringLiteral("actionPlay"));
        QToolButton *playButton = nullptr;
        for (QToolButton *b : m_strip->findChildren<QToolButton *>())
            if (b->defaultAction() == play)
                playButton = b;
        QVERIFY(playButton);
        QCOMPARE(playButton->accessibleName(), QStringLiteral("Play"));
        m_strip->setAdvancing(true); // timed playback or a live run being followed
        QCOMPARE(playButton->accessibleName(), QStringLiteral("Pause"));
        m_strip->setAdvancing(false);
        QCOMPARE(playButton->accessibleName(), QStringLiteral("Play"));

        for (const char *name : {"animationCycle", "showAnimationTime", "liveRendering"}) {
            auto *toggle = m_strip->findChild<QCheckBox *>(QLatin1String(name));
            QVERIFY2(toggle, name);
            QCOMPARE(toggle->size(), QSize(PlaybackStrip::kButtonSize, PlaybackStrip::kButtonSize));
            QAccessibleInterface *face = QAccessible::queryAccessibleInterface(toggle);
            QVERIFY(face);
            QCOMPARE(face->role(), QAccessible::CheckBox);
            QVERIFY(!face->text(QAccessible::Name).isEmpty());
        }
    }

    /** @brief The strip shows only while the active map has results, and View > Playback
     *  Controls turns it off and on; the choice is saved. */
    void playbackStripIsContextualAndSwitchable()
    {
        auto *toggle = m_win->findChild<QAction *>(QStringLiteral("actionShowPlaybackControls"));
        QVERIFY(toggle && toggle->isCheckable() && toggle->isChecked());
        QVERIFY(m_strip->isHidden()); // a new project has no results

        auto *results = new SWMM2DResultsLayer;
        m_project->canvas()->addLayer(results, false);
        auto removeResults = qScopeGuard([this, results] {
            const int index = m_project->canvas()->layers().indexOf(results);
            if (index >= 0)
                delete m_project->canvas()->takeLayer(index, false);
        });
        QTRY_VERIFY(m_strip->isVisible());
        QVERIFY(m_strip->resultsAvailable());
        QVERIFY(m_strip->grab().save(outputDir() + QStringLiteral("/playback_strip_light.png")));
        QVERIFY(m_win->grab().save(outputDir() + QStringLiteral("/window_with_strip_light.png")));

        toggle->trigger(); // off
        QVERIFY(!toggle->isChecked());
        QTRY_VERIFY(m_strip->isHidden());
        QVERIFY(!QSettings().value(QStringLiteral("SWMMVis::Playback/Visible"), true).toBool());
        QVERIFY(!PlaybackStrip().isWanted()); // the next session remembers
        toggle->trigger();                    // on
        QTRY_VERIFY(m_strip->isVisible());

        auto *theme = ThemeManager::instance();
        theme->setMode(ThemeManager::Mode::Dark);
        QCoreApplication::processEvents();
        QVERIFY(m_strip->grab().save(outputDir() + QStringLiteral("/playback_strip_dark.png")));
        theme->setMode(ThemeManager::Mode::Light);
        QCoreApplication::processEvents();

        removeResults.dismiss();
        const int index = m_project->canvas()->layers().indexOf(results);
        QVERIFY(index >= 0);
        delete m_project->canvas()->takeLayer(index, false);
        QTRY_VERIFY(m_strip->isHidden());
    }

    /** @brief Owner 2026-12-06: the wheel and the ribbon show the same tool. A tool chosen on
     *  the ribbon (or by a shortcut where it has no ribbon face) shows on in the wheel and its
     *  hub; one chosen on the wheel shows on in the ribbon; choosing another turns it off in
     *  both. Choosing the tool that is on again, on the wheel or the ribbon, keeps it on in
     *  both, as the map keeps it. Every map tool of Home, Model and Features, family members
     *  included (Add LID Node left out: without an LID control it asks for one first). */
    void wheelAndRibbonShowTheSameTool()
    {
        openswmmvis::ui::setMotionReduced(true);
        const QSize size = wideEnoughForNavigate();
        auto restore = qScopeGuard([this, size] {
            openswmmvis::ui::setMotionReduced(false);
            action("actionSelect")->trigger();
            m_controller->setCurrentTab(QStringLiteral("home"));
            m_win->resize(size);
        });

        // The Features tools need a layer in an edit session.
        const QString gpkg = outputDir() + QStringLiteral("/ribbon_sync_features.gpkg");
        for (const char *suffix : {"", "-wal", "-shm"})
            QFile::remove(gpkg + QLatin1String(suffix));
        QString error;
        FeatureLayer *layer = FeatureLayer::create(
            gpkg, QStringLiteral("sync"), openswmmvis::feature::GeometryType::LineString, ZPolicy{},
            featureLayerRoleTemplate(FeatureLayerRole::General), QString(),
            FeatureLayerRole::General, &error, nullptr);
        QVERIFY2(layer, qPrintable(error));
        m_project->canvas()->addLayer(layer, false);
        auto *panel = m_win->findChild<openswmmvis::ui::FeatureLayerPanel *>();
        QVERIFY(panel);
        panel->refreshLayerList();
        panel->selectLayer(layer);
        QAction *editMode = action("actionFeatureEditMode");
        QVERIFY(editMode->isEnabled());
        editMode->trigger();
        QVERIFY(layer->isEditing());
        auto removeLayer = qScopeGuard([this, layer, editMode] {
            if (editMode->isChecked())
                editMode->trigger();
            const int index = m_project->canvas()->layers().indexOf(layer);
            if (index >= 0)
                delete m_project->canvas()->takeLayer(index, false);
        });

        QAction *select = action("actionSelect");
        QAction *pan = action("actionPan");
        const QList<std::pair<QString, QStringList>> tabs = {
            {QStringLiteral("home"),
             {"actionPan", "actionZoomIn", "actionZoomOut", "actionMeasure", "actionIdentify",
              "actionSelectByPolygon", "actionSelect"}},
            {QStringLiteral("model"),
             {"actionAddJunction", "actionAddOutfall", "actionAddStorage", "actionAddFlowDivider",
              "actionAddVirtualJunction", "actionAddInletJunction", "actionAddPipe",
              "actionAddPump", "actionAddOrifice", "actionAddWeir", "actionAddOutlet",
              "actionAddSubcatchment", "actionRainGauge"}},
            {QStringLiteral("features"),
             {"actionFeatureEditVertex", "actionFeatureMove", "actionFeatureDrawPoint",
              "actionFeatureDrawLine", "actionFeatureDrawPolygon"}},
        };
        QStringList failures;
        QStringList withoutRibbonFace;
        const auto check = [&](QAction *tool, const QString &how) {
            QCoreApplication::processEvents();
            QString wrong = shownEverywhere(tool);
            const auto keys = m_project->toolActionKeys();
            const QString held = keys.value(m_project->canvas()->activeTool());
            if (held != tool->objectName())
                wrong += QStringLiteral("%1the map holds %2")
                             .arg(wrong.isEmpty() ? QString() : QStringLiteral("; "),
                                  held.isEmpty() ? QStringLiteral("no ribbon tool") : held);
            if (!wrong.isEmpty())
                failures << QStringLiteral("%1 %2: %3").arg(tool->objectName(), how, wrong);
        };
        for (const auto &[tab, names] : tabs) {
            QVERIFY(showTab(tab));
            for (const QString &toolName : names) {
                QAction *tool = m_win->findChild<QAction *>(toolName);
                QVERIFY2(tool && tool->isEnabled(), qPrintable(toolName));
                QAction *other = tool == select ? pan : select;
                if (tool->isChecked())
                    QVERIFY(chooseOnTheWheel(other));
                const bool onRibbon = chooseOutsideTheWheel(tool);
                if (!onRibbon)
                    withoutRibbonFace << toolName;
                check(tool, onRibbon ? QStringLiteral("from the ribbon")
                                     : QStringLiteral("from a shortcut"));
                QVERIFY2(chooseOnTheWheel(other), qPrintable(other->objectName()));
                check(other, QStringLiteral("from the wheel after ") + toolName);
                QVERIFY2(chooseOnTheWheel(tool), qPrintable(toolName));
                check(tool, QStringLiteral("from the wheel"));
                // Chosen again while it is on: it stays on. Measure alone toggles back to
                // Select (SWMMVisProjectWindow::activateMeasureTool), in step everywhere.
                const bool toggles = tool == action("actionMeasure");
                QAction *after = toggles ? select : tool;
                QVERIFY2(chooseOnTheWheel(tool), qPrintable(toolName));
                check(after, QStringLiteral("again on the wheel"));
                if (toggles)
                    chooseOutsideTheWheel(tool); // on, to be chosen again
                chooseOutsideTheWheel(tool);
                check(after, onRibbon ? QStringLiteral("again from the ribbon")
                                      : QStringLiteral("again from a shortcut"));
            }
        }
        QVERIFY2(failures.isEmpty(),
                 qPrintable(QStringLiteral("\n  ") + failures.join(QStringLiteral("\n  "))));
        // Only the wheel-only tool has no ribbon face: Select and Pan are on Home > Navigate
        // (2026-12-17).
        QVERIFY2(withoutRibbonFace == QStringList{"actionSelectByPolygon"},
                 qPrintable(withoutRibbonFace.join(QStringLiteral(", "))));
    }

    /** @brief The wheel follows a tool that changes without its button: a family's face shows
     *  the member chosen while the family was not on the wheel (another tab, a shortcut), and
     *  the map's own tool changes (a window switch, a tool handing back to Select) reach the
     *  hub and the family faces, not just the plain buttons. */
    void wheelFollowsToolsChosenElsewhere()
    {
        openswmmvis::ui::setMotionReduced(true);
        auto restore = qScopeGuard([this] {
            openswmmvis::ui::setMotionReduced(false);
            action("actionSelect")->trigger();
            m_controller->setCurrentTab(QStringLiteral("home"));
        });
        QStringList failures;
        const auto check = [&](QAction *tool, const QString &how) {
            QCoreApplication::processEvents();
            const QString wrong = shownEverywhere(tool);
            if (!wrong.isEmpty())
                failures << QStringLiteral("%1 %2: %3").arg(tool->objectName(), how, wrong);
        };
        QAction *junction = action("actionAddJunction");
        QAction *outfall = action("actionAddOutfall");
        QAction *storage = action("actionAddStorage");
        QAction *select = action("actionSelect");

        QVERIFY(showTab(QStringLiteral("model")));
        QVERIFY(chooseOnTheWheel(junction));
        check(junction, QStringLiteral("from the wheel"));
        QVERIFY(showTab(QStringLiteral("home")));
        // The Model ring's items go when the event loop next runs, as in the application.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        outfall->trigger(); // a shortcut or the command palette, while the family is off the wheel
        check(outfall, QStringLiteral("by shortcut on Home"));
        QVERIFY(showTab(QStringLiteral("model")));
        check(outfall, QStringLiteral("after returning to Model"));

        QVERIFY(chooseOnTheWheel(select));
        // The map changes its own tool: its actions are checked with their signals blocked.
        m_project->activateAddStorageTool();
        check(storage, QStringLiteral("set by the map"));
        m_project->activatePanTool();
        check(action("actionPan"), QStringLiteral("set by the map"));
        m_project->activateZoomInTool();
        check(action("actionZoomIn"), QStringLiteral("set by the map"));
        m_project->activateSelectTool();
        check(select, QStringLiteral("set by the map"));
        QVERIFY2(failures.isEmpty(),
                 qPrintable(QStringLiteral("\n  ") + failures.join(QStringLiteral("\n  "))));
    }

    /** @brief Over the 3D view (P2 D2), as the owner does it with the mouse: Zoom In picked on
     *  the wheel and clicked on the map, then Select picked on the wheel, then Zoom In and Select
     *  again from the ribbon. Each pick reaches the map (owner report 2026-12-07: "When I click
     *  zoom in, it does not allow clicking select again"). */
    void zoomInThenSelectOverThe3DView()
    {
        const QSize size = wideEnoughForNavigate();
        QVERIFY(showTab(QStringLiteral("home")));
        QAction *select = action("actionSelect");
        QAction *zoomIn = action("actionZoomIn");
        select->trigger();
        m_project->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        const auto restore = qScopeGuard([this, size] {
            m_project->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
            action("actionSelect")->trigger();
            m_win->resize(size);
        });
        MapCanvas *canvas = m_project->canvas();
        auto *globe = canvas->findChild<openswmmvis::scene::GlobeView *>();
        QVERIFY(globe);
        QTRY_VERIFY(globe->isVisible());
        const auto activeKey = [this, canvas] {
            return m_project->toolActionKeys().value(canvas->activeTool());
        };
        // What a real click reaches: the widget under the point, masks and
        // transparent-for-mouse widgets skipped, as Qt routes it.
        const auto clickOnTheMap = [canvas](const QPoint &at) {
            QWidget *under = canvas->childAt(at);
            QWidget *target = under ? under : canvas;
            QTest::mouseClick(target, Qt::LeftButton, Qt::NoModifier, target->mapFrom(canvas, at));
            return target;
        };
        const auto pickOnTheWheel = [&](QAction *tool) {
            QTest::mouseClick(m_wheel->hub(), Qt::LeftButton, Qt::NoModifier,
                              m_wheel->hub()->rect().center());
            if (!QTest::qWaitFor([this] { return m_wheel->isOpen() && !m_wheel->isAnimating(); }))
                return QStringLiteral("the wheel did not open");
            QToolButton *item = wheelItem(tool);
            if (!item || !item->isVisible())
                return QStringLiteral("no visible item for %1").arg(tool->objectName());
            const QPoint at = item->mapTo(canvas, item->rect().center());
            QWidget *receiver = clickOnTheMap(at);
            if (receiver != item)
                return QStringLiteral("a click on %1 reached %2 (%3)")
                    .arg(tool->objectName(), receiver->objectName(),
                         QLatin1String(receiver->metaObject()->className()));
            return QString();
        };
        const QPoint middle(canvas->width() / 3, canvas->height() / 2);

        QString failed = pickOnTheWheel(zoomIn);
        QVERIFY2(failed.isEmpty(), qPrintable(failed));
        QTRY_COMPARE(activeKey(), QStringLiteral("actionZoomIn"));
        QTRY_VERIFY(!m_wheel->isAnimating()); // the fold covers the map until it lands
        QWidget *mapTarget = clickOnTheMap(middle);
        QVERIFY2(mapTarget == globe, qPrintable(mapTarget->objectName()));
        QTRY_VERIFY(!m_wheel->isAnimating());
        failed = pickOnTheWheel(select);
        QVERIFY2(failed.isEmpty(), qPrintable(failed));
        QTRY_COMPARE(activeKey(), QStringLiteral("actionSelect"));
        QCOMPARE(shownEverywhere(select), QString());

        // The ribbon: Zoom In, a click on the map, Select.
        QVERIFY(chooseOutsideTheWheel(zoomIn));
        QTRY_COMPARE(activeKey(), QStringLiteral("actionZoomIn"));
        clickOnTheMap(middle);
        chooseOutsideTheWheel(select); // Home shows Select in a family: then the action itself
        QTRY_COMPARE(activeKey(), QStringLiteral("actionSelect"));
        QCOMPARE(shownEverywhere(select), QString());
    }

    /** @brief P4.7 R16: a mouse press on a wheel item gives the map focus, and in 3D the map's
     *  focus goes to the globe view (the canvas's focus proxy). The wheel must stay open then, as
     *  in 2D: folding moves the item out from under the mouse before the release, and the tool
     *  is never picked (owner's trace 2026-12-08: presses on wheel items, no pick). */
    void theWheelStaysOpenWhenThe3DViewTakesFocus()
    {
        m_project->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        const auto restore = qScopeGuard([this] {
            if (m_wheel->isOpen())
                closeAndSettle();
            m_project->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Canvas2D);
        });
        MapCanvas *canvas = m_project->canvas();
        auto *globe = canvas->findChild<openswmmvis::scene::GlobeView *>();
        QVERIFY(globe);
        QTRY_VERIFY(globe->isVisible());
        m_wheel->hub()->setFocus(Qt::TabFocusReason);
        QTRY_COMPARE(QApplication::focusWidget(), m_wheel->hub());
        QVERIFY(openAndSettle());
        canvas->setFocus(Qt::MouseFocusReason); // what a press on an item does
        QCOMPARE(QApplication::focusWidget(), globe);
        QVERIFY(m_wheel->isOpen());
    }

    /** @brief Dark theme repaints the wheel from the dark tokens (screenshots for review). */
    void darkThemeScreenshots()
    {
        auto *theme = ThemeManager::instance();
        theme->setMode(ThemeManager::Mode::Dark);
        QCoreApplication::processEvents();
        m_win->findChild<QAction *>(QStringLiteral("actionPan"))->trigger();
        MapCanvas *canvas = m_project->canvas();
        QVERIFY(canvas->grab().save(outputDir() + QStringLiteral("/closed_dark.png")));
        m_controller->setCurrentTab(QStringLiteral("model"));
        QTRY_COMPARE(m_model->context(), QStringLiteral("model"));
        QVERIFY(openAndSettle());
        QVERIFY(canvas->grab().save(outputDir() + QStringLiteral("/open_model_dark.png")));
        QVERIFY(closeAndSettle());
        theme->setMode(ThemeManager::Mode::Light);
        QCoreApplication::processEvents();
        m_win->findChild<QAction *>(QStringLiteral("actionSelect"))->trigger();
        m_controller->setCurrentTab(QStringLiteral("home"));
    }

private:
    SWMMVis *m_win = nullptr;
    QPointer<SWMMVisProjectWindow> m_project;
    MapToolsModel *m_model = nullptr;
    CompactToolbarController *m_controller = nullptr;
    PlaybackStrip *m_strip = nullptr;
    MapToolsOverlay *m_wheel = nullptr;
};

QTEST_MAIN(TestMapToolsOverlay)
#include "test_maptoolsoverlay.moc"
