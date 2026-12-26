/**
 * @file      test_ribbon_organization.cpp
 * @brief     Ribbon organization contract on the real main window (process-aware editing plan,
 *            Phase 1, Map tools plan 2026-12-02): one ribbon face per command, Undo, Redo and
 *            the command palette at the right end of the tab strip, the core map tools on the
 *            map tool wheel, the View tab back after Home for the renderer, 3D display, 3D camera,
 *            sun and window faces (owner 2026-12-09), no Animation tab (the playback strip
 *            replaced it),
 *            stacks inside the row budget, catalog tab fields that match the mounted placement,
 *            and every catalog command reachable from a menu or a toolbar.
 *
 * The catalog's `tab` field is the single declaration of where a command's face lives ("strip"
 * = the tab strip's right end, "maptools" = the Map tools core, "playback" = the playback strip,
 * "" = menu and palette only). The tool wheel also mirrors ribbon commands; a mirror is not
 * counted as a face. These cases
 * compare that declaration
 * with what SWMMVis actually mounts, so a regrouping that forgets the catalog (or the reverse)
 * fails here rather than in a screenshot review.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/panels/groundwaterfeaturespage.h"
#include "ui/panels/groundwaterpanel.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "map/tools/maptoolmeshselectedge.h"
#include "mesh/meshobjectref.h"
#include "mesh/meshcellgeom.h"
#include "selection/selectionmanager.h"
#include "ui/panels/propertiespanel.h"
#include "ui/panels/meshaggregateselection.h"
#include "ui/properties/swmmnodepropertyadapter.h"

#include <openswmm/engine/openswmm_gages.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_subcatchments.h>

#include <functional>
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/actioncatalog.h"
#include "ui/actionregistry.h"
#include "ui/models/maptoolsmodel.h"
#include "ui/toolbars/compacttoolbarcontroller.h"
#include "ui/theme/iconfactory.h"
#include "ui/theme/thememanager.h"
#include "ui/toolbars/ribbongroup.h"
#include "ui/toolbars/ribbonsplitbutton.h"
#include "ui/widgets/playbackstrip.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QHash>
#include <QMenu>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointF>
#include <QPointer>
#include <QPushButton>
#include <QComboBox>
#include <QDir>
#include <QFontDatabase>
#include <QStatusBar>
#include <QStyleOption>
#include <QLineEdit>
#include <QLabel>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QTreeView>
#include <QSet>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSlider>
#include <QTabBar>
#include <QTest>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>

#include <openswmm/engine/openswmm_model.h> // swmm_options_set_ext

using openswmmvis::ui::ActionRegistry;
using openswmmvis::ui::CompactToolbarController;
using openswmmvis::ui::kActionCatalog;
using openswmmvis::ui::kActionCatalogMapTools;
using openswmmvis::ui::kActionCatalogPlayback;
using openswmmvis::ui::PlaybackStrip;
using openswmmvis::ui::kActionCatalogStrip;
using openswmmvis::ui::MapToolEntry;
using openswmmvis::ui::MapToolsModel;
using openswmmvis::ui::kRibbonIconFull;
using openswmmvis::ui::kRibbonRowHeight;
using openswmmvis::ui::RibbonGroup;
using openswmmvis::ui::RibbonSplitButton;

namespace
{

/// Window widths the ribbon is checked at (interface modernization plan, V3 step 1), widest first
/// so every step is a fold, which the solver applies without the promotion dead band.
constexpr int kRibbonCheckWidths[] = {2560, 1920, 1760, 1600, 1440, 1280, 1024};

/** @brief Every command with a button face under @p host; split buttons count all members. */
QList<QAction *> facesOf(const QWidget *host)
{
    QList<QAction *> out;
    for (QToolButton *button : host->findChildren<QToolButton *>()) {
        if (auto *split = qobject_cast<RibbonSplitButton *>(button)) {
            out += split->members();
            continue;
        }
        if (QAction *action = button->defaultAction())
            out.append(action);
    }
    return out;
}

/** @brief Every action on the Map tools entries; split families count all members. */
QList<QAction *> actionsOf(const QList<MapToolEntry> &entries)
{
    QList<QAction *> out;
    for (const MapToolEntry &entry : entries)
        out += entry.actions;
    return out;
}

/** @brief Collect every action reachable through @p menu and its submenus. */
void collectMenuActions(const QMenu *menu, QSet<QAction *> &out)
{
    for (QAction *action : menu->actions()) {
        out.insert(action);
        if (action->menu())
            collectMenuActions(action->menu(), out);
    }
}

} // namespace

class TestRibbonOrganization : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_win = new SWMMVis(nullptr);
        m_controller = m_win->findChild<CompactToolbarController *>();
        QVERIFY2(m_controller, "no compact toolbar controller");
        m_strip = m_controller->stripToolBar();
        QVERIFY2(m_strip, "no tab strip");
        m_mapTools = m_win->findChild<MapToolsModel *>();
        QVERIFY2(m_mapTools, "the Map tools model was never built");
        m_playback = m_win->findChild<PlaybackStrip *>();
        QVERIFY2(m_playback, "the playback strip was never built");
        QTest::qWait(50);
    }

    void cleanupTestCase()
    {
        // Close before deleting (as test_featurelayer_hostwiring does): deleting a
        // shown main window lets the MDI area emit subWindowActivated while it is
        // half destroyed, and the Window-menu rebuild then reads it.
        closeProjects(); // a failed check can leave the status test's project open
        m_win->close();
        delete m_win;
        m_win = nullptr;
    }

    /** @brief Owner 2026-12-06: with no project open, the current tab ("Analysis") was cut under
     *  the strip's scroll arrows until a project opened. The tab strip holds its tabs without
     *  arrows at startup and after choosing each tab (first: the later tests open projects and
     *  reveal tabs, which re-lay the strip). */
    void tabStripFitsWithoutAProject()
    {
        auto *tabs = m_win->findChild<QTabBar *>(QStringLiteral("compactToolbarTabBar"));
        QVERIFY(tabs);
        // As SWMMVisApplication does: the chrome theme (whose sheet sizes the tabs) goes on after
        // the window is built. The later tests ran without it; they keep doing so.
        const QPalette palette = qApp->palette();
        auto plain = qScopeGuard([palette] {
            qApp->setStyleSheet(QString());
            qApp->setPalette(palette);
        });
        openswmmvis::ui::ThemeManager::instance()->apply();
        QVERIFY(!qApp->styleSheet().isEmpty());
        m_win->resize(1600, 900);
        m_win->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_win));
        QStringList failures;
        const auto check = [&](const QString &when) {
            QCoreApplication::processEvents();
            if (tabs->width() < tabs->sizeHint().width())
                failures << QStringLiteral("%1: tab bar %2 px < its hint %3 px")
                                .arg(when)
                                .arg(tabs->width())
                                .arg(tabs->sizeHint().width());
        };
        check(QStringLiteral("at startup on ") + m_controller->currentTab());
        const QString previous = m_controller->currentTab();
        for (const QString &id : m_controller->tabIds()) {
            if (!m_controller->isTabVisible(id))
                continue;
            m_controller->setCurrentTab(id);
            check(QStringLiteral("on ") + id);
        }
        m_controller->setCurrentTab(previous);
        check(QStringLiteral("back on ") + previous);
        QVERIFY2(failures.isEmpty(),
                 qPrintable(QStringLiteral("\n  ") + failures.join(QStringLiteral("\n  "))));
    }

    /** @brief Eight tabs in the order Home · View · Model · Data · Terrain · Mesh 2D · Features ·
     *  Analysis (Data Objects, Processes and Setup moved from Model to Data, D2-B; View back for
     *  the renderer, 3D display, 3D camera, sun and window faces, owner 2026-12-09; Simulation
     *  Options on Model); Animation is gone; Terrain, Mesh 2D and the playback strip start
     *  hidden. */
    void tabsAreTheOrganizedSet()
    {
        const QStringList ids = m_controller->tabIds();
        int previousIndex = -1;
        for (const char *id :
             {"home", "view", "model", "data", "terrain", "mesh2d", "features", "analysis"}) {
            const int index = ids.indexOf(QLatin1String(id));
            QVERIFY2(index > previousIndex, qPrintable(ids.join(QStringLiteral(" · "))));
            previousIndex = index;
        }
        const auto captionsOf = [this](const char *id) {
            QStringList captions;
            for (QToolBar *bar : m_controller->toolbarsForTab(QLatin1String(id)))
                for (auto *group : bar->findChildren<RibbonGroup *>(Qt::FindDirectChildrenOnly))
                    captions << group->caption();
            return captions;
        };
        QCOMPARE(
            captionsOf("model"),
            (QStringList{QStringLiteral("Edit"), QStringLiteral("Nodes"), QStringLiteral("Links"),
                         QStringLiteral("Catchment"), QStringLiteral("2D Mesh")}));
        QCOMPARE(captionsOf("data"),
                 (QStringList{QStringLiteral("Data Objects"), QStringLiteral("Processes"),
                              QStringLiteral("Setup")}));
        QCOMPARE(captionsOf("view"),
                 (QStringList{QStringLiteral("Renderer"), QStringLiteral("3D Display"),
                              QStringLiteral("3D View"), QStringLiteral("Lighting"),
                              QStringLiteral("Window")}));
        QCOMPARE(captionsOf("terrain"),
                 (QStringList{QStringLiteral("Active Terrain"), QStringLiteral("Vertical Units"),
                              QStringLiteral("Invert Offsets"), QStringLiteral("Profile"),
                              QStringLiteral("Terrain Display")}));
        QVERIFY2(m_controller->isTabVisible(QStringLiteral("view")),
                 "the View tab is not contextual: its faces are reachable before a project opens");
        QVERIFY2(!ids.contains(QStringLiteral("results")), "the Animation tab is still mounted");
        // No project is open, so none of the contextual tabs has content.
        QVERIFY(!m_controller->isTabVisible(QStringLiteral("terrain")));
        QVERIFY(!m_controller->isTabVisible(QStringLiteral("mesh2d")));
        QVERIFY2(!m_playback->resultsAvailable() && m_playback->isHidden(),
                 "the playback strip must stay hidden until a results layer exists");
        QVERIFY2(m_win->centralWidget()->isAncestorOf(m_playback),
                 "the playback strip belongs under the map, in the central widget");
    }

    /** @brief Owner 2026-12-09: the View tab holds the renderer switch, the 3D display settings
     *  (exaggeration, surface, network placement, world basemap, surface color), the 3D camera
     *  commands, Lighting and the Window group; Home lost Lighting and Window; the Terrain tab
     *  keeps only the terrain's own display; Simulation Options sits alone in Model › Simulation
     *  and left Data › Setup. */
    void viewTabHoldsTheSceneFaces()
    {
        auto *view = m_win->findChild<QToolBar *>(QStringLiteral("toolBarView"));
        auto *terrain = m_win->findChild<QToolBar *>(QStringLiteral("toolBarTerrain"));
        auto *home = m_win->findChild<QToolBar *>(QStringLiteral("toolBarHome"));
        auto *model = m_win->findChild<QToolBar *>(QStringLiteral("toolBarModel"));
        auto *data = m_win->findChild<QToolBar *>(QStringLiteral("toolBarData"));
        QVERIFY(view && terrain && home && model && data);
        const auto namesOf = [](const QToolBar *bar) {
            QStringList names;
            for (QAction *face : facesOf(bar))
                names << face->objectName();
            return names;
        };
        const QStringList viewNames = namesOf(view);
        // Owner 2026-12-09: every face on View carries an icon and a label, as the other tabs do.
        for (QAction *face : facesOf(view)) {
            QVERIFY2(!face->icon().isNull(),
                     qPrintable(QStringLiteral("%1 has no icon").arg(face->objectName())));
            QVERIFY2(!face->text().isEmpty(),
                     qPrintable(QStringLiteral("%1 has no label").arg(face->objectName())));
        }
        for (const char *name :
             {"actionMapRenderer2D", "actionMapRenderer3D", "actionView3DPerspective",
              "actionView3DOrtho", "actionView3DPlan", "actionView3DLockPlan",
              "actionView3DNorthUp", "actionShowViewControls", "actionView3DLighting",
              "actionTerrainWorldBasemap", "actionTerrainSurfaceColor", "actionPanelsMenu",
              "actionLayerStylingDock", "actionStyleManager", "actionShowWelcome"})
            QVERIFY2(
                viewNames.contains(QLatin1String(name)),
                qPrintable(QStringLiteral("%1 is not on View: %2")
                               .arg(QLatin1String(name), viewNames.join(QStringLiteral(" ")))));
        QVERIFY(
            view->findChild<QDoubleSpinBox *>(QStringLiteral("terrainDisplayExaggerationSpin")));
        QVERIFY(view->findChild<QComboBox *>(QStringLiteral("viewSurfaceCombo")));
        QVERIFY(view->findChild<QComboBox *>(QStringLiteral("terrainNetworkPlacementCombo")));
        QVERIFY(!terrain->findChild<QDoubleSpinBox *>(
            QStringLiteral("terrainDisplayExaggerationSpin")));
        QVERIFY(!terrain->findChild<QComboBox *>(QStringLiteral("terrainNetworkPlacementCombo")));
        QVERIFY(terrain->findChild<QSlider *>(QStringLiteral("terrainDisplayOpacitySlider")));
        // Owner 2026-12-12: the ground opacity also sits on View, beside the Ground.
        QVERIFY(view->findChild<QSlider *>(QStringLiteral("viewGroundOpacitySlider")));
        // 2026-12-20: online terrain beyond the project's own, off until it is checked.
        auto *beyond = view->findChild<QCheckBox *>(QStringLiteral("viewOnlineBeyondCheck"));
        QVERIFY(beyond && !beyond->isChecked());
        const QStringList homeNames = namesOf(home);
        for (const char *name :
             {"actionView3DLighting", "actionPanelsMenu", "actionLayerStylingDock",
              "actionStyleManager", "actionShowWelcome"})
            QVERIFY2(!homeNames.contains(QLatin1String(name)),
                     qPrintable(QStringLiteral("%1 is still on Home").arg(QLatin1String(name))));
        // Owner 2026-12-18: Simulation Options sits in Home's Run group, beside the run it sets up.
        RibbonGroup *run = nullptr;
        for (auto *group : home->findChildren<RibbonGroup *>(Qt::FindDirectChildrenOnly))
            if (group->caption() == QLatin1String("Run"))
                run = group;
        QVERIFY(run);
        QStringList runNames;
        for (QAction *action : run->groupActions())
            runNames << action->objectName();
        QVERIFY2(runNames.contains(QStringLiteral("actionOptions")),
                 qPrintable(QStringLiteral("Simulation Options is not in Home's Run group: %1")
                                .arg(runNames.join(QStringLiteral(" ")))));
        QVERIFY2(!namesOf(model).contains(QStringLiteral("actionOptions")),
                 "Simulation Options is still on Model");
        QVERIFY2(!namesOf(data).contains(QStringLiteral("actionOptions")),
                 "Simulation Options is still on Data");
    }

    /** @brief Quick Access is gone: Undo, Redo and the palette end the tab strip on every tab,
     *  without making the strip taller. */
    void undoRedoAndPaletteEndTheTabStrip()
    {
        QVERIFY(!m_win->findChild<QToolBar *>(QStringLiteral("toolBarQuickAccess")));
        QVERIFY(!m_win->findChild<QWidget *>(QStringLiteral("ribbonQuickAccess")));
        QStringList names;
        for (QAction *action : facesOf(m_strip))
            names << action->objectName();
        const QStringList expected = {QStringLiteral("actionUndo"), QStringLiteral("actionRedo"),
                                      QStringLiteral("actionCommandPalette")};
        QCOMPARE(names, expected);

        auto *tabs = m_win->findChild<QTabBar *>(QStringLiteral("compactToolbarTabBar"));
        QVERIFY(tabs);
        m_win->resize(1600, 900);
        m_win->show();
        const QString previous = m_controller->currentTab();
        for (const QString &id : m_controller->tabIds()) {
            const bool wasVisible = m_controller->isTabVisible(id);
            m_controller->setTabVisible(id, true);
            m_controller->setCurrentTab(id);
            for (QToolButton *button : m_strip->findChildren<QToolButton *>()) {
                if (!button->defaultAction())
                    continue;
                QTRY_VERIFY(button->isVisibleTo(m_win));
                // Right of the tabs, inside the strip's height.
                QVERIFY(button->x() > tabs->geometry().right());
                QVERIFY(button->height() <= m_strip->height());
                // Undo and Redo stay in the Tab order, as they were in Quick Access.
                if (button->defaultAction()->objectName() != QLatin1String("actionCommandPalette"))
                    QVERIFY(button->focusPolicy() & Qt::TabFocus);
            }
            m_controller->setTabVisible(id, wasVisible);
        }
        m_controller->setCurrentTab(previous);
    }

    /** @brief Interface modernization V2b: Undo and Redo are 30 px faces with 18 px icons, the
     *  palette's face is the "Search commands" field (commandPaletteLauncher), and the tabs of
     *  tabified docks sit above the panel in every dock area (D7). */
    void stripFacesAndDockTabsFollowTheSpec()
    {
        QStringList faces;
        for (QToolButton *button : m_strip->findChildren<QToolButton *>()) {
            QAction *action = button->defaultAction();
            if (!action)
                continue;
            faces << action->objectName();
            if (action->objectName() == QLatin1String("actionCommandPalette")) {
                QCOMPARE(button->objectName(), QStringLiteral("commandPaletteLauncher"));
                QVERIFY(button->sizeHint().width() >= 200);
            } else {
                QCOMPARE(button->iconSize(), QSize(18, 18));
                QCOMPARE(button->minimumSize(), QSize(30, 30));
                QCOMPARE(button->maximumSize(), QSize(30, 30));
            }
        }
        QCOMPARE(faces.size(), 3);
        // The host gives contextual tabs (Terrain, Mesh 2D) the flag dot; the others have none.
        auto *tabs = m_win->findChild<QTabBar *>(QStringLiteral("compactToolbarTabBar"));
        QVERIFY(tabs);
        for (int i = 0; i < tabs->count(); ++i) {
            const QString id = tabs->tabData(i).toString();
            const bool contextual = id == QLatin1String("terrain") || id == QLatin1String("mesh2d");
            QVERIFY2(tabs->tabIcon(i).isNull() != contextual, qPrintable(id));
        }
        for (const auto area : {Qt::LeftDockWidgetArea, Qt::RightDockWidgetArea,
                                Qt::TopDockWidgetArea, Qt::BottomDockWidgetArea})
            QCOMPARE(m_win->tabPosition(area), QTabWidget::North);
    }

    /** @brief Interface modernization V2c: the status bar's captions are the short ones of the mock
     *  (Engine, Flow units, Offsets, Coordinates, Scale; the CRS chip has no caption but keeps its
     *  accessible name), the combo boxes are chips, the offset switch is the token toggle (no image
     *  sheet), the active offset side reads as the value, and coordinates use the fixed-width font. */
    void statusBarFollowsTheSpec()
    {
        QStatusBar *bar = m_win->statusBar();
        QStringList captions;
        for (QLabel *label : bar->findChildren<QLabel *>())
            captions << label->text();
        for (const char *caption : {"Engine", "Flow units", "Offsets", "Coordinates", "Scale"})
            QVERIFY2(captions.contains(QLatin1String(caption)),
                     qPrintable(captions.join(QStringLiteral(" | "))));
        for (const QString &caption : captions)
            QVERIFY2(!caption.endsWith(QLatin1Char(':')), qPrintable(caption));
        QVERIFY(!captions.contains(QStringLiteral("Coordinate Reference System")));

        auto *crs = bar->findChild<QToolButton *>(QStringLiteral("statusBarCrsButton"));
        QVERIFY(crs);
        QVERIFY(!crs->accessibleName().isEmpty());
        QVERIFY(!crs->toolTip().isEmpty());

        for (QComboBox *combo : bar->findChildren<QComboBox *>())
            QVERIFY2(combo->property("chromeChip").toBool(), qPrintable(combo->accessibleName()));
        QCheckBox *offsets = bar->findChild<QCheckBox *>();
        QVERIFY(offsets);
        QVERIFY(offsets->property("chromeToggle").toBool());
        QVERIFY(offsets->styleSheet().isEmpty());

        int values = 0;
        for (QLabel *label : bar->findChildren<QLabel *>())
            if (label->property("chromeValue").toBool())
                ++values;
        QCOMPARE(values, 1); // Depth or Elevation, whichever the switch names


        QLineEdit *coordinates = nullptr;
        for (QLineEdit *edit : bar->findChildren<QLineEdit *>())
            if (edit->accessibleName() == QLatin1String("Cursor coordinates"))
                coordinates = edit;
        QVERIFY(coordinates);
        coordinates->ensurePolished();
        // The platform's fixed-width font (offscreen resolves it to an alias that QFontInfo cannot
        // report as fixed pitch, so compare the family the platform names).
        QCOMPARE(coordinates->font().family(),
                 QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
        // On the bar the field has no box, so spare width would read as a gap before "Scale";
        // the widgets stay packed to the right as in the mock.
        QVERIFY(!(coordinates->sizePolicy().expandingDirections() & Qt::Horizontal));

        // One rule between groups: no two shown separators side by side (the progress bar's
        // separator hides with the idle bar). Children are in the order they were added.
        bool previousWasRule = false;
        for (QObject *child : bar->children()) {
            auto *widget = qobject_cast<QWidget *>(child);
            if (!widget || widget->isHidden())
                continue;
            auto *frame = qobject_cast<QFrame *>(widget);
            const bool rule = frame && frame->frameShape() == QFrame::VLine;
            QVERIFY2(!(rule && previousWasRule), "two separators side by side");
            previousWasRule = rule;
        }
    }

    /** @brief Every status bar value is sized to its contents on the themed window: the
     *  coordinates field and the scale chip fit their current text (no leading figures scrolled
     *  out, no floor wider than a short text), every chip item fits its combo's field with no
     *  floor beyond it, and each shown label and the CRS button are at least as wide as their
     *  contents. */
    void statusBarValuesFitTheirText()
    {
        const QPalette palette = qApp->palette();
        auto plain = qScopeGuard([palette] {
            qApp->setStyleSheet(QString());
            qApp->setPalette(palette);
        });
        openswmmvis::ui::ThemeManager::instance()->apply();
        m_win->resize(1600, 900);
        m_win->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_win));
        QStatusBar *bar = m_win->statusBar();
        QStringList failures;

        QLineEdit *coordinates = nullptr;
        for (QLineEdit *edit : bar->findChildren<QLineEdit *>())
            if (edit->accessibleName() == QLatin1String("Cursor coordinates"))
                coordinates = edit;
        QVERIFY(coordinates);
        // Whole text shown: the first figure sits at the left edge, the end at the right.
        const auto shown = [&](QLineEdit *edit, const QString &what) {
            // The bar lays out the new width; QLineEdit settles its scroll offset when it paints.
            QCoreApplication::processEvents();
            edit->repaint();
            const int middle = edit->height() / 2;
            if (edit->cursorPositionAt(QPoint(4, middle)) != 0 ||
                edit->cursorPositionAt(QPoint(edit->width() - 4, middle)) != edit->text().size())
                failures << QStringLiteral("%1 %2 px cut \"%3\"")
                                .arg(what)
                                .arg(edit->width())
                                .arg(edit->text());
        };
        for (const QString &text :
             {QStringLiteral("1134303.9654, 6130946.7148  Z: 38.000 m (terrain)"),
              QStringLiteral("12345678.1234, 3456789.6543  Z: 1234.567 ft (terrain)  Z: "
                             "1234.567 (mesh)")}) {
            coordinates->setText(text); // as the readout does: the cursor ends up at the end
            shown(coordinates, QStringLiteral("coordinates"));
        }
        const int longWidth = coordinates->width();
        coordinates->setText(QStringLiteral("-111.1234567, 40.1234567"));
        shown(coordinates, QStringLiteral("coordinates"));
        if (coordinates->width() >= longWidth)
            failures << QStringLiteral("coordinates stay %1 px for a short readout")
                            .arg(coordinates->width());
        QComboBox *scale = nullptr;
        for (QComboBox *combo : bar->findChildren<QComboBox *>())
            if (combo->isEditable())
                scale = combo;
        QVERIFY(scale);
        scale->setEditText(QStringLiteral("1:123,456,789")); // as the canvas does at its scale
        shown(scale->lineEdit(), QStringLiteral("scale"));
        m_win->statusBar()->grab().save(
            QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
                .filePath(QStringLiteral("output_ribbon_organization_status_bar.png")));

        for (QComboBox *combo : bar->findChildren<QComboBox *>()) {
            QStyleOptionComboBox option;
            option.initFrom(combo);
            option.editable = combo->isEditable();
            option.frame = combo->hasFrame();
            option.subControls = QStyle::SC_All;
            const QRect field = combo->style()->subControlRect(QStyle::CC_ComboBox, &option,
                                                               QStyle::SC_ComboBoxEditField, combo);
            if (combo->isEditable())
                continue; // the scale chip fits its text (above), not its presets
            // Measured as QComboBox measures its contents for its size hint.
            for (int i = 0; i < combo->count(); ++i)
                if (combo->fontMetrics().boundingRect(combo->itemText(i)).width() > field.width())
                    failures << QStringLiteral("%1: \"%2\" is wider than its %3 px field")
                                    .arg(combo->accessibleName(), combo->itemText(i))
                                    .arg(field.width());
            if (combo->width() > combo->sizeHint().width())
                failures << QStringLiteral("%1 %2 px > its contents' %3 px")
                                .arg(combo->accessibleName())
                                .arg(combo->width())
                                .arg(combo->sizeHint().width());
        }
        for (QLabel *label : bar->findChildren<QLabel *>())
            if (label->isVisible() && label->width() < label->sizeHint().width())
                failures << QStringLiteral("label \"%1\" %2 px < its hint %3 px")
                                .arg(label->text())
                                .arg(label->width())
                                .arg(label->sizeHint().width());
        auto *crs = bar->findChild<QToolButton *>(QStringLiteral("statusBarCrsButton"));
        QVERIFY(crs);
        if (crs->width() < crs->sizeHint().width())
            failures << QStringLiteral("CRS button %1 px < its hint %2 px")
                            .arg(crs->width())
                            .arg(crs->sizeHint().width());
        QVERIFY2(failures.isEmpty(),
                 qPrintable(QStringLiteral("\n  ") + failures.join(QStringLiteral("\n  "))));
    }

    /** @brief The Map tools core holds the navigation and selection tools; each tab's extra tools
     *  are that tab's own canvas modes (mirrors of its ribbon faces), and the model follows the
     *  current tab. */
    void mapToolsFollowTheRibbonTab()
    {
        QStringList core;
        for (QAction *action : actionsOf(m_mapTools->coreTools()))
            core << action->objectName();
        const QStringList expected = {QStringLiteral("actionSelect"),
                                      QStringLiteral("actionSelectByPolygon"),
                                      QStringLiteral("actionPan"),
                                      QStringLiteral("actionZoomIn"),
                                      QStringLiteral("actionZoomOut"),
                                      QStringLiteral("actionZoomExtent"),
                                      QStringLiteral("actionZoomToSelection"),
                                      QStringLiteral("actionIdentify"),
                                      QStringLiteral("actionMeasure")};
        QCOMPARE(core, expected);

        auto *registry = ActionRegistry::instance();
        QHash<QAction *, QString> declared;
        for (const auto &entry : kActionCatalog)
            if (QAction *action = registry->action(QString::fromLatin1(entry.id)))
                declared.insert(action, QString::fromLatin1(entry.tab));

        const QString previous = m_controller->currentTab();
        QStringList wrong;
        int contextual = 0;
        for (const QString &id : m_controller->tabIds()) {
            const bool wasVisible = m_controller->isTabVisible(id);
            m_controller->setTabVisible(id, true);
            m_controller->setCurrentTab(id);
            QCOMPARE(m_mapTools->context(), id);
            for (QAction *action : actionsOf(m_mapTools->contextTools())) {
                ++contextual;
                QVERIFY2(action->isCheckable(), qPrintable(action->objectName()));
                if (declared.value(action) != id)
                    wrong << QStringLiteral("%1 on %2 (home '%3')")
                                 .arg(action->objectName(), id, declared.value(action));
            }
            m_controller->setTabVisible(id, wasVisible);
        }
        m_controller->setCurrentTab(previous);
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral(", "))));
        QVERIFY2(contextual > 0, "no tab adds map tools");
    }

    /** @brief No command has two faces (the tab strip's right end included in the count). */
    void everyCommandHasOneRibbonFace()
    {
        QHash<QAction *, int> faces;
        for (QAction *action : facesOf(m_strip))
            ++faces[action];
        for (const QString &id : m_controller->tabIds())
            for (QToolBar *bar : m_controller->toolbarsForTab(id))
                if (bar)
                    for (QAction *action : facesOf(bar))
                        ++faces[action];
        QStringList duplicated;
        for (auto it = faces.cbegin(); it != faces.cend(); ++it)
            if (it.value() > 1)
                duplicated << QStringLiteral("%1 (%2 faces)")
                                  .arg(it.key()->objectName().isEmpty() ? it.key()->text()
                                                                        : it.key()->objectName())
                                  .arg(it.value());
        duplicated.sort();
        QVERIFY2(duplicated.isEmpty(), qPrintable(duplicated.join(QStringLiteral(", "))));
    }

    /** @brief The catalog `tab` field names exactly where each registered command is mounted. */
    void catalogTabMatchesPlacement()
    {
        QHash<QAction *, QSet<QString>> placed;
        for (QAction *action : facesOf(m_strip))
            placed[action].insert(QString::fromLatin1(kActionCatalogStrip));
        for (QAction *action : facesOf(m_playback))
            placed[action].insert(QString::fromLatin1(kActionCatalogPlayback));
        for (const QString &id : m_controller->tabIds())
            for (QToolBar *bar : m_controller->toolbarsForTab(id))
                if (bar)
                    for (QAction *action : facesOf(bar))
                        placed[action].insert(id);
        // A Map tools core action with no other face lives there; the rest are mirrors.
        for (QAction *action : actionsOf(m_mapTools->coreTools()))
            if (!placed.contains(action))
                placed[action].insert(QString::fromLatin1(kActionCatalogMapTools));

        auto *registry = ActionRegistry::instance();
        QStringList mismatched;
        for (const auto &entry : kActionCatalog) {
            QAction *action = registry->action(QString::fromLatin1(entry.id));
            if (!action)
                continue;
            const QString declared = QString::fromLatin1(entry.tab);
            const QSet<QString> actual = placed.value(action);
            const bool ok = declared.isEmpty() ? actual.isEmpty()
                                               : (actual.size() == 1 && actual.contains(declared));
            if (!ok) {
                QStringList where(actual.cbegin(), actual.cend());
                where.sort();
                mismatched << QStringLiteral("%1 declares '%2', mounted on [%3]")
                                  .arg(QLatin1String(entry.id), declared,
                                       where.join(QLatin1Char(' ')));
            }
        }
        QVERIFY2(mismatched.isEmpty(), qPrintable(mismatched.join(QStringLiteral("\n"))));
    }

    /** @brief Every registered catalog command is in a menu or has a ribbon face. */
    void everyCatalogCommandIsReachable()
    {
        QVERIFY(!m_win->findChild<QAction *>(QStringLiteral("actionMeshBoundaryCondition")));
        QVERIFY(!ActionRegistry::instance()->action(QStringLiteral("mesh.boundaryCondition")));
        QSet<QAction *> reachable;
        for (QAction *top : m_win->menuBar()->actions()) {
            reachable.insert(top);
            if (top->menu())
                collectMenuActions(top->menu(), reachable);
        }
        for (QAction *action : facesOf(m_strip))
            reachable.insert(action);
        for (QAction *action : facesOf(m_playback))
            reachable.insert(action);
        for (QAction *action : actionsOf(m_mapTools->coreTools()))
            reachable.insert(action);
        for (const QString &id : m_controller->tabIds())
            for (QToolBar *bar : m_controller->toolbarsForTab(id))
                if (bar)
                    for (QAction *action : facesOf(bar))
                        reachable.insert(action);

        // File → Open Recent is rebuilt from the recent-files list, with a
        // fresh "Clear Recent Files" entry only while the list has entries
        // (the Welcome page offers the same command). The catalog action
        // therefore never sits in a menu; it stays reachable from the palette.
        const QSet<QString> rebuiltMenuOnly = {QStringLiteral("file.clearRecent")};
        auto *registry = ActionRegistry::instance();
        QStringList unreachable;
        for (const auto &entry : kActionCatalog) {
            if (rebuiltMenuOnly.contains(QString::fromLatin1(entry.id)))
                continue;
            QAction *action = registry->action(QString::fromLatin1(entry.id));
            if (action && !reachable.contains(action))
                unreachable << QString::fromLatin1(entry.id);
        }
        QVERIFY2(unreachable.isEmpty(), qPrintable(unreachable.join(QStringLiteral(", "))));
    }

    /** @brief Stack columns hold at most two rows and fit the 72 px content row above the group
     *  caption (design spec, Ribbon row). */
    void stacksFitTheRowBudget()
    {
        int columns = 0;
        for (const QString &id : m_controller->tabIds()) {
            for (QToolBar *bar : m_controller->toolbarsForTab(id)) {
                if (!bar)
                    continue;
                for (auto *column : bar->findChildren<QWidget *>(
                         QStringLiteral("ribbonStackColumn"))) {
                    ++columns;
                    const int rows = column->findChildren<QToolButton *>().size();
                    QVERIFY2(rows >= 1 && rows <= 2,
                             qPrintable(QStringLiteral("%1: %2 rows").arg(id).arg(rows)));
                    QVERIFY2(column->sizeHint().height() <= 72,
                             qPrintable(QStringLiteral("%1: stack %2 px over budget")
                                            .arg(id)
                                            .arg(column->sizeHint().height())));
                }
            }
        }
        QVERIFY2(columns > 0, "no stack columns were mounted");
    }

    /** @brief Interface modernization V3 (directions 2 and 3, D3): at every window width from
     *  1024 to 2560 px, on every tab, no visible ribbon button is icon-only (the bar's overflow
     *  chevron included); a group that does not fit folds into one labeled face whose menu lists
     *  every command of the group with its text; Run and Selection never fold, Import folds before
     *  any other Home group, and on the other tabs trailing groups fold first; the row height
     *  never changes. Set RIBBON_WIDTH_DEBUG for per-group widths and modes. */
    void everyRibbonFaceKeepsItsLabel()
    {
        m_win->show();
        const bool debug = qEnvironmentVariableIsSet("RIBBON_WIDTH_DEBUG");
        const QString previous = m_controller->currentTab();
        QStringList failures;
        for (const QString &id : m_controller->tabIds()) {
            const bool wasVisible = m_controller->isTabVisible(id);
            m_controller->setTabVisible(id, true);
            m_controller->setCurrentTab(id);
            QHash<QToolBar *, int> barHeight;
            for (const int width : kRibbonCheckWidths) {
                m_win->resize(width, 900);
                QCoreApplication::processEvents();
                QTest::qWait(60); // the compactor solves on a zero timer
                QStringList modes;
                for (QToolBar *bar : m_controller->toolbarsForTab(id)) {
                    if (!bar || !bar->isVisibleTo(m_win))
                        continue;
                    const QString where = QStringLiteral("%1 at %2 px (window %3)")
                                              .arg(id)
                                              .arg(width)
                                              .arg(m_win->width());
                    for (QToolButton *button : bar->findChildren<QToolButton *>()) {
                        if (!button->isVisibleTo(m_win))
                            continue;
                        if (button->toolButtonStyle() == Qt::ToolButtonIconOnly ||
                            button->text().isEmpty())
                            failures << QStringLiteral("%1: icon-only '%2'")
                                            .arg(where, button->objectName().isEmpty()
                                                            ? button->toolTip()
                                                            : button->objectName());
                    }
                    if (!barHeight.contains(bar))
                        barHeight.insert(bar, bar->height());
                    else if (barHeight.value(bar) != bar->height())
                        failures << QStringLiteral("%1: row %2 px, was %3 px")
                                        .arg(where)
                                        .arg(bar->height())
                                        .arg(barHeight.value(bar));

                    // Groups in row order; switched-off contextual groups take no part.
                    QList<RibbonGroup *> groups;
                    for (QAction *slot : bar->actions())
                        if (slot->isVisible())
                            if (auto *group = qobject_cast<RibbonGroup *>(bar->widgetForAction(slot)))
                                groups << group;
                    bool otherHomeFold = false;
                    for (int i = groups.size() - 1; i >= 0; --i) {
                        RibbonGroup *group = groups.at(i);
                        const bool folded = group->mode() == openswmmvis::ui::RibbonMode::Collapsed;
                        const QString caption = group->caption();
                        if (group->height() != kRibbonRowHeight)
                            failures << QStringLiteral("%1: %2 is %3 px high")
                                            .arg(where, caption)
                                            .arg(group->height());
                        if (folded) {
                            QToolButton *face = nullptr;
                            for (QToolButton *button : group->findChildren<QToolButton *>())
                                if (button->isVisibleTo(m_win))
                                    face = button;
                            if (!face || face->text() != caption || !face->menu() ||
                                face->menu()->actions() != group->groupActions())
                                failures << QStringLiteral("%1: folded %2 does not list its "
                                                           "commands")
                                                .arg(where, caption);
                            else
                                for (QAction *action : face->menu()->actions())
                                    if (action->text().isEmpty())
                                        failures << QStringLiteral("%1: folded %2 lists an "
                                                                   "unlabeled command")
                                                        .arg(where, caption);
                        }
                        if (id == QLatin1String("home")) {
                            if (folded && (caption == QLatin1String("Run") ||
                                           caption == QLatin1String("Selection")))
                                failures << QStringLiteral("%1: %2 folded").arg(where, caption);
                            if (folded && caption != QLatin1String("Import"))
                                otherHomeFold = true;
                        } else if (folded) {
                            // Trailing first: every foldable group after a folded one is folded.
                            for (int j = i + 1; j < groups.size(); ++j)
                                if (groups.at(j)->groupWidths().collapsible &&
                                    groups.at(j)->mode() != openswmmvis::ui::RibbonMode::Collapsed)
                                    failures << QStringLiteral("%1: %2 folded before %3")
                                                    .arg(where, caption, groups.at(j)->caption());
                        }
                        modes.prepend(QStringLiteral("%1 %2 (%3/%4)")
                                          .arg(caption, folded ? QStringLiteral("folded")
                                                               : QStringLiteral("open"))
                                          .arg(group->groupWidths().full)
                                          .arg(group->groupWidths().collapsed));
                    }
                    if (id == QLatin1String("home")) {
                        const auto modeOf = [&groups](const char *caption) {
                            for (RibbonGroup *group : groups)
                                if (group->caption() == QLatin1String(caption))
                                    return group->mode();
                            return openswmmvis::ui::RibbonMode::Full;
                        };
                        const bool anyFold =
                            otherHomeFold ||
                            modeOf("Import") == openswmmvis::ui::RibbonMode::Collapsed;
                        if (anyFold && modeOf("Import") != openswmmvis::ui::RibbonMode::Collapsed)
                            failures << QStringLiteral("%1: Import is open while another group "
                                                       "folded")
                                            .arg(where);
                    }
                }
                if (debug)
                    qInfo().noquote() << "ribbon" << id << width << m_win->width() << "|"
                                      << modes.join(QStringLiteral(" | "));
            }
            m_controller->setTabVisible(id, wasVisible);
        }
        m_controller->setCurrentTab(previous);
        QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QStringLiteral("\n"))));
    }

    /** @brief Analysis › Plots names the network profile "1D Profile" beside "2D Profile", and the
     *  menu entry reads "Plot 1D Profile" (plan §4.4). */
    void plotsFacesReadOneAndTwoDProfile()
    {
        auto *analysis = m_win->findChild<QToolBar *>(QStringLiteral("toolBarAnalysis"));
        QVERIFY(analysis);
        QStringList faces;
        for (QToolButton *button : analysis->findChildren<QToolButton *>()) {
            QAction *action = button->defaultAction();
            if (action && (action->objectName() == QLatin1String("actionPlotProfile") ||
                           action->objectName() == QLatin1String("actionPlotProfile2D")))
                faces << button->text();
        }
        QCOMPARE(faces, (QStringList{QStringLiteral("1D Profile"), QStringLiteral("2D Profile")}));
        auto *profile = m_win->findChild<QAction *>(QStringLiteral("actionPlotProfile"));
        QVERIFY(profile);
        QCOMPARE(profile->text(), QStringLiteral("&Plot 1D Profile"));
    }

    /** @brief The Panels button opens the View → Panels menu, the home of every dock toggle. */
    void panelsButtonOpensThePanelsMenu()
    {
        // Owner 2026-12-09: the Window group, Panels with it, moved from Home to the View tab.
        auto *view = m_win->findChild<QToolBar *>(QStringLiteral("toolBarView"));
        auto *menu = m_win->findChild<QMenu *>(QStringLiteral("menuViewPanels"));
        QVERIFY(view && menu);
        QToolButton *panels = nullptr;
        for (QToolButton *button : view->findChildren<QToolButton *>())
            if (button->defaultAction() &&
                button->defaultAction()->objectName() == QLatin1String("actionPanelsMenu"))
                panels = button;
        QVERIFY2(panels, "no Panels button on the View tab");
        QCOMPARE(panels->defaultAction()->menu(), menu);
        QCOMPARE(panels->popupMode(), QToolButton::InstantPopup);
    }

    /** @brief Folded, Home's Import group shows the import glyph (the design mock), not the
     *  icon of its first command (SWMM Output). */
    void foldedImportShowsTheImportGlyph()
    {
        auto *home = m_win->findChild<QToolBar *>(QStringLiteral("toolBarHome"));
        QVERIFY(home);
        RibbonGroup *import = nullptr;
        for (auto *group : home->findChildren<RibbonGroup *>(Qt::FindDirectChildrenOnly))
            if (group->caption() == QLatin1String("Import"))
                import = group;
        QVERIFY2(import, "no Import group on the Home tab");
        const openswmmvis::ui::RibbonMode before = import->mode();
        import->setMode(openswmmvis::ui::RibbonMode::Collapsed);
        QToolButton *folded = nullptr;
        for (QToolButton *button : import->findChildren<QToolButton *>())
            if (button->menu() && button->menu()->actions() == import->groupActions())
                folded = button;
        QVERIFY2(folded, "the Import group has no folded face");
        const QImage expected = openswmmvis::ui::IconFactory::icon(QStringLiteral("ImportData"))
                                    .pixmap(26, 26)
                                    .toImage();
        const QImage shown = folded->icon().pixmap(26, 26).toImage();
        import->setMode(before);
        QVERIFY(!expected.isNull());
        QVERIFY2(shown == expected, "the folded Import face does not show the import glyph");
    }

    /** @brief The Mesh 2D process labels follow the active project's options: the
     *  host's status provider reads them each time Model → Mesh → Process opens.
     *  Runs last: it opens a project on the shared window and closes it again. */
    void processStatusFollowsProjectOptions()
    {
        QVERIFY(QMetaObject::invokeMethod(m_win, "onNewProject", Qt::DirectConnection));
        const auto projects = m_win->findChildren<SWMMVisProjectWindow *>();
        QCOMPARE(projects.size(), 1);
        QPointer<SWMMVisProjectWindow> project = projects.first();
        QTRY_VERIFY(project->modelLayer()->engine());
        auto *mdi = m_win->findChild<QMdiArea *>();
        QVERIFY(mdi);
        QTRY_COMPARE(mdi->activeSubWindow(), static_cast<QMdiSubWindow *>(project.data()));
        SWMMModelLayer *model = project->modelLayer();

        auto *menu = m_win->findChild<QMenu *>(QStringLiteral("menuModelMeshProcess"));
        QVERIFY(menu);
        const auto label = [&](const char *key) {
            emit menu->aboutToShow(); // the refresh the menu does on open
            auto *action =
                m_win->findChild<QAction *>(QStringLiteral("actionMeshProcess") +
                                            QLatin1String(key));
            return action ? action->text() : QStringLiteral("<missing>");
        };
        const QString off = QStringLiteral(" — off");

        // A new project: no pollutants, heat transport off, snow and 2D GW on.
        QCOMPARE(label("SurfaceQuality"), QStringLiteral("Surface Quality — no pollutants"));
        QCOMPARE(label("Heat"), QStringLiteral("Heat") + off);
        QCOMPARE(label("Snow"), QStringLiteral("Snow"));
        QCOMPARE(label("Groundwater"), QStringLiteral("Groundwater"));
        QCOMPARE(label("SurfaceFlow"), QStringLiteral("Surface Flow"));

        QVERIFY(model->setOption("IGNORE_QUALITY", QStringLiteral("YES")));
        QVERIFY(model->setOption("IGNORE_SNOWMELT", QStringLiteral("YES")));
        QVERIFY(model->setOption("HEAT_TRANSPORT", QStringLiteral("YES")));
        // A [2D_OPTIONS] key: the Simulation Options 2D page writes it this way.
        QCOMPARE(swmm_options_set_ext(model->engine(), "GROUNDWATER", "NO"), 0);
        QCOMPARE(label("SurfaceQuality"), QStringLiteral("Surface Quality") + off);
        QCOMPARE(label("Snow"), QStringLiteral("Snow") + off);
        QCOMPARE(label("Heat"), QStringLiteral("Heat"));
        QCOMPARE(label("Groundwater"), QStringLiteral("Groundwater") + off);

        closeProjects();
        QTRY_VERIFY(!project);
    }

    /** @brief Process locks (plan §5, Phase 4): a switched-off process disables the commands
     *  that only write its records, with the reason on hover; its editors stay openable (they
     *  open read-only) and switching it back on re-enables everything without a restart. */
    void processLocksGateWriteOnlyCommands()
    {
        QVERIFY(QMetaObject::invokeMethod(m_win, "onNewProject", Qt::DirectConnection));
        const auto projects = m_win->findChildren<SWMMVisProjectWindow *>();
        QCOMPARE(projects.size(), 1);
        QPointer<SWMMVisProjectWindow> project = projects.first();
        QTRY_VERIFY(project->modelLayer()->engine());
        auto *mdi = m_win->findChild<QMdiArea *>();
        QTRY_COMPARE(mdi->activeSubWindow(), static_cast<QMdiSubWindow *>(project.data()));
        SWMMModelLayer *model = project->modelLayer();
        auto *registry = ActionRegistry::instance();
        const auto command = [registry](const char *id) {
            QAction *action = registry->action(QString::fromLatin1(id));
            return action;
        };
        const char *writers[] = {"mesh.assignGroundwater", "mesh.assignSurfaceQuality"};
        // Editors open read-only instead; snow and heat are set up before they are switched
        // on (the engine reads IGNORE_SNOWMELT YES for any model without a snowpack).
        const char *editors[] = {"mesh.gw2dParams",     "mesh.gw2dEdgeBoundaries",
                                 "mesh.gw2dNodeBeds",   "mesh.gw2dInitCond",
                                 "mesh.surfaceQuality2d", "mesh.snow",
                                 "mesh.heatFromRaster"};
        for (const char *id : writers)
            QVERIFY2(command(id), id);
        for (const char *id : editors)
            QVERIFY2(command(id), id);

        // A new project: groundwater AUTO (authoring rows is how it turns on), quality on,
        // heat off — heat never locks, so its raster assignment stays usable.
        for (const char *id : writers)
            QVERIFY2(command(id)->isEnabled(), id);
        QVERIFY(command("mesh.heatFromRaster")->isEnabled());

        QVERIFY(model->setOption("IGNORE_QUALITY", QStringLiteral("YES")));
        QVERIFY(model->setOption("IGNORE_SNOWMELT", QStringLiteral("YES")));
        QCOMPARE(swmm_options_set_ext(model->engine(), "GROUNDWATER", "NO"), 0);
        emit model->optionsChanged({QStringLiteral("GROUNDWATER")});
        const QHash<QString, QString> reasons = {
            {QStringLiteral("mesh.assignGroundwater"), QStringLiteral("2D groundwater is off.")},
            {QStringLiteral("mesh.assignSurfaceQuality"), QStringLiteral("Water quality is off.")}};
        for (const char *id : writers) {
            const QString key = QString::fromLatin1(id);
            QVERIFY2(!command(id)->isEnabled(), id);
            QVERIFY2(command(id)->toolTip().contains(reasons.value(key)),
                     qPrintable(command(id)->toolTip()));
            QVERIFY2(registry->disabledReason(key).startsWith(reasons.value(key)),
                     qPrintable(registry->disabledReason(key)));
        }
        for (const char *id : editors)
            QVERIFY2(command(id)->isEnabled(), id);

        QVERIFY(model->setOption("IGNORE_QUALITY", QStringLiteral("NO")));
        QVERIFY(model->setOption("IGNORE_SNOWMELT", QStringLiteral("NO")));
        QCOMPARE(swmm_options_set_ext(model->engine(), "GROUNDWATER", "YES"), 0);
        emit model->optionsChanged({QStringLiteral("GROUNDWATER")});
        for (const char *id : writers) {
            QVERIFY2(command(id)->isEnabled(), id);
            QVERIFY2(!command(id)->toolTip().contains(QStringLiteral(" is off.")),
                     qPrintable(command(id)->toolTip()));
        }

        closeProjects();
        QTRY_VERIFY(!project);
    }

    /** @brief Host wiring for aggregate editing (process-aware plan Phase 3): selecting several
     *  mesh cells in a project shows them in Properties as one aggregate, not an empty panel. */
    void propertiesAggregatesSeveralMeshCells()
    {
        QVERIFY(QMetaObject::invokeMethod(m_win, "onNewProject", Qt::DirectConnection));
        const auto projects = m_win->findChildren<SWMMVisProjectWindow *>();
        QCOMPARE(projects.size(), 1);
        QPointer<SWMMVisProjectWindow> project = projects.first();
        QTRY_VERIFY(project->modelLayer()->engine());
        auto *mdi = m_win->findChild<QMdiArea *>();
        QTRY_COMPARE(mdi->activeSubWindow(), static_cast<QMdiSubWindow *>(project.data()));

        mesh::MeshResult strip; // two unit squares, four cells
        for (int x = 0; x <= 2; ++x)
            for (int y = 0; y <= 1; ++y) {
                mesh::MeshVertex v;
                v.xy = QPointF(x, y);
                strip.vertices.append(v);
            }
        for (int x = 0; x < 2; ++x) {
            const int b0 = x * 2, t0 = b0 + 1, b1 = b0 + 2, t1 = b0 + 3;
            mesh::MeshTriangle a, c;
            a.v0 = b0, a.v1 = b1, a.v2 = t1;
            c.v0 = b0, c.v1 = t1, c.v2 = t0;
            strip.triangles << a << c;
        }
        strip.ok = true;
        auto *layer = new SWMM2DMeshLayer(strip, QStringLiteral("aggregate_host.2dm"));
        project->canvas()->addLayer(layer, false);

        auto *panel = m_win->findChild<PropertiesPanel *>();
        QVERIFY(panel);
        QSet<SWMMObjectRef> cells;
        for (int t = 0; t < 3; ++t)
            cells.insert(mesh::MeshObjectRef::cell(layer->sourcePath(), t));
        project->selectionManager()->select(cells, SelectionManager::Mode::Replace);
        QTRY_COMPARE(panel->windowTitle(), QStringLiteral("2D mesh: 3 cells"));
        QVERIFY(!panel->findChild<QPushButton *>(QStringLiteral("meshAggregateApply")));
        QVERIFY(!panel->findChild<QPushButton *>(QStringLiteral("meshAggregateCancel")));

        project->selectionManager()->select(
            QSet<SWMMObjectRef>{mesh::MeshObjectRef::cell(layer->sourcePath(), 0)},
            SelectionManager::Mode::Replace);
        QTRY_COMPARE(panel->windowTitle(), QStringLiteral("2D Cell 0"));

        // Exercise a visible dock in the real host, including focus changes
        // while committing directly from the field editor.
        m_win->resize(1600, 1000);
        m_win->show();
        panel->show();
        QTest::qWait(30);
        // The real map tool's rectangle drives the full Properties route: a box along the bottom
        // that stays clear of the side edges (a box selects every edge whose segment it meets).
        auto *canvas = project->canvas();
        canvas->setExtent(MapExtent(-0.2, -0.2, 2.2, 1.2), false);
        MapToolMeshSelectEdge edgeTool(canvas, project->selectionManager());
        edgeTool.setBoundaryOnly(true);
        edgeTool.activate();
        const auto mouse = [&](QEvent::Type type, double x, double y) {
            int px = 0, py = 0;
            edgeTool.toPixelCoords(x, y, px, py);
            const QPointF point(px, py);
            QMouseEvent event(type, point, point, Qt::LeftButton,
                             type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                             Qt::NoModifier);
            if (type == QEvent::MouseButtonPress) edgeTool.mousePressEvent(&event);
            if (type == QEvent::MouseMove) edgeTool.mouseMoveEvent(&event);
            if (type == QEvent::MouseButtonRelease) edgeTool.mouseReleaseEvent(&event);
        };
        mouse(QEvent::MouseButtonPress, 0.1, -0.1);
        mouse(QEvent::MouseMove, 1.9, 0.1);
        mouse(QEvent::MouseButtonRelease, 1.9, 0.1);
        edgeTool.deactivate();
        QCOMPARE(project->selectionManager()->size(), 2);
        QTRY_COMPARE(panel->windowTitle(), QStringLiteral("2D mesh: 2 edges"));
        auto *tree = panel->findChild<QTreeView *>();
        QVERIFY(tree);
        const auto field = [tree](const QString &label) {
            auto *model = tree->model();
            for (int g = 0; g < model->rowCount(); ++g) {
                const auto group = model->index(g, 0);
                for (int r = 0; r < model->rowCount(group); ++r)
                    if (model->index(r, 0, group).data().toString() == label)
                        return model->index(r, 1, group);
            }
            return QModelIndex();
        };
        const auto before = layer->edgeBCs();
        const auto selectedEdges = project->selectionManager()->selection();
        const int undoBefore = canvas->undoStack()->index();
        tree->expandAll();
        const auto typeField = field("BC Type");
        QVERIFY(typeField.isValid());
        tree->scrollTo(typeField);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          tree->visualRect(typeField).center());
        auto *type = tree->findChild<QComboBox *>();
        QVERIFY(type);
        const auto normal = type->model()->index(type->findData(int(mesh::MeshBCTypes::Type::NormalFlow)), 0);
        type->view()->scrollTo(normal);
        QTest::mouseClick(type->view()->viewport(), Qt::LeftButton, Qt::NoModifier,
                          type->view()->visualRect(normal).center());
        const auto slopeField = field("Friction Slope");
        QVERIFY(slopeField.flags() & Qt::ItemIsEditable);
        tree->scrollTo(slopeField);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          tree->visualRect(slopeField).center());
        auto *slope = tree->findChild<QDoubleSpinBox *>();
        QVERIFY(slope);
        slope->setFocus();
        slope->selectAll();
        QTest::keyClicks(slope, "0.005");
        QTest::keyClick(slope, Qt::Key_Return);
        QTRY_COMPARE(canvas->undoStack()->index(), undoBefore + 2);
        auto *aggregate = panel->findChild<MeshAggregateSelection *>();
        QVERIFY(aggregate);
        QVERIFY(aggregate->stagedColumns().isEmpty());
        for (const auto &ref : project->selectionManager()->selection()) {
            QString key;
            int cell = -1, local = -1;
            QVERIFY(mesh::MeshObjectRef::parseEdge(ref, &key, &cell, &local));
            QCOMPARE(layer->edgeBCs()[mesh::edgeSlot(cell, local)].slope, 0.005);
        }
        // Switching away and selecting one edited edge must read the applied
        // record from the shared mesh, independently of the aggregate draft.
        project->selectionManager()->clear();
        project->selectionManager()->select({*selectedEdges.cbegin()}, SelectionManager::Replace);
        QCoreApplication::processEvents();
        QCOMPARE(field("BC Type").data(Qt::EditRole).toInt(), int(mesh::MeshBCTypes::Type::NormalFlow));
        QCOMPARE(field("Friction Slope").data(Qt::EditRole).toDouble(), .005);
        canvas->undoStack()->undo();
        canvas->undoStack()->undo();
        QCOMPARE(layer->edgeBCs(), before);

        project->selectionManager()->clear();
        closeProjects();
        QTRY_VERIFY(!project);
    }

    // Review C-01/E-07, plan workplans/SPATIAL_EDIT_PATH_AND_DELETE_UNDO_PLAN_2026-11-12.md
    // Part A1: single-object Properties wrote the engine directly (no undo, no
    // model signal, no dirty flag). It now goes through the checked writer.
    /** @brief A junction edit in single-object Properties is one undo step, marks its project modified and reaches the table's model. */
    void singleNodePropertiesEditIsUndoable()
    {
        QVERIFY(QMetaObject::invokeMethod(m_win, "onNewProject", Qt::DirectConnection));
        const auto projects = m_win->findChildren<SWMMVisProjectWindow *>();
        QCOMPARE(projects.size(), 1);
        QPointer<SWMMVisProjectWindow> project = projects.first();
        QTRY_VERIFY(project->modelLayer()->engine());
        auto *model = project->modelLayer();
        QVERIFY(model->applyNodeAdd(QStringLiteral("J1"), SWMM_NODE_JUNCTION, 10.0, 20.0));
        const int idx = swmm_node_index(model->engine(), "J1");
        QCOMPARE(swmm_node_set_invert_elev(model->engine(), idx, 100.0), SWMM_OK);
        project->canvas()->undoStack()->clear();
        project->setHasChanges(false);

        auto *panel = m_win->findChild<PropertiesPanel *>();
        QVERIFY(panel);
        SWMMObjectRef ref;
        ref.objectType = SWMMObjectRef::Node;
        ref.name = QStringLiteral("J1");
        project->selectionManager()->select(QSet<SWMMObjectRef>{ref}, SelectionManager::Replace);
        QTRY_VERIFY(panel->findChild<SWMMJunctionPropertyAdapter *>());
        auto *adapter = panel->findChild<SWMMJunctionPropertyAdapter *>();
        QSignalSpy attribute(model, &SWMMModelLayer::attributeChanged);

        QVERIFY(adapter->setProperty("invertElev", 95.5));
        double invert = 0.0;
        swmm_node_get_invert_elev(model->engine(), idx, &invert);
        QCOMPARE(invert, 95.5);
        QCOMPARE(project->canvas()->undoStack()->count(), 1);
        QVERIFY2(!attribute.isEmpty(), "the edit did not reach the model's attributeChanged signal");
        QTRY_VERIFY2(project->hasChanges(), "the edited project was not marked modified");

        project->canvas()->undoStack()->undo();
        swmm_node_get_invert_elev(model->engine(), idx, &invert);
        QCOMPARE(invert, 100.0);
        QCOMPARE(adapter->invertElev(), 100.0);

        // A choice field on another node kind takes the same path.
        QVERIFY(model->applyNodeAdd(QStringLiteral("O1"), SWMM_NODE_OUTFALL, 30.0, 20.0));
        const int outfallIdx = swmm_node_index(model->engine(), "O1");
        int type = -1;
        swmm_node_get_outfall_type(model->engine(), outfallIdx, &type);
        const int wanted = type == SWMMNodePropertyAdapter::NORMAL ? SWMMNodePropertyAdapter::FREE
                                                                   : SWMMNodePropertyAdapter::NORMAL;
        ref.name = QStringLiteral("O1");
        project->selectionManager()->select(QSet<SWMMObjectRef>{ref}, SelectionManager::Replace);
        QTRY_VERIFY(panel->findChild<SWMMOutfallPropertyAdapter *>());
        auto *outfall = panel->findChild<SWMMOutfallPropertyAdapter *>();
        // index(), not count(): a push after Undo discards the undone step.
        const int before = project->canvas()->undoStack()->index();
        const int original = type;
        QVERIFY(outfall->setProperty("outfallType", wanted));
        swmm_node_get_outfall_type(model->engine(), outfallIdx, &type);
        QCOMPARE(type, wanted);
        QCOMPARE(project->canvas()->undoStack()->index(), before + 1);
        project->canvas()->undoStack()->undo();
        swmm_node_get_outfall_type(model->engine(), outfallIdx, &type);
        QCOMPARE(type, original);

        // Parts A2-A4: one field on a conduit, a subcatchment and a rain gage.
        QVERIFY(model->applyLinkAdd(QStringLiteral("C1"), 0, QStringLiteral("J1"),
                                    QStringLiteral("O1"), {}));
        QVERIFY(model->applySubcatchAdd(QStringLiteral("S1"),
                                        {{0, 0}, {10, 0}, {10, 10}, {0, 10}}));
        QVERIFY(model->applyGageAdd(QStringLiteral("G1"), 5.0, 5.0));
        struct Case {
            SWMMObjectRef::ObjectType kind;
            const char *name, *property;
            double value;
            std::function<double()> stored;
        };
        auto *engine = model->engine();
        const QList<Case> cases{
            {SWMMObjectRef::Link, "C1", "roughness", 0.021, [engine] {
                 double v = 0;
                 swmm_link_get_roughness(engine, swmm_link_index(engine, "C1"), &v);
                 return v;
             }},
            {SWMMObjectRef::Subcatchment, "S1", "impervPct", 42.0, [engine] {
                 double v = 0;
                 swmm_subcatch_get_imperv_pct(engine, swmm_subcatch_index(engine, "S1"), &v);
                 return v;
             }},
            {SWMMObjectRef::RainGage, "G1", "scaleFactor", 1.25, [engine] {
                 double v = 0;
                 swmm_gage_get_scale_factor(engine, swmm_gage_index(engine, "G1"), &v);
                 return v;
             }},
        };
        for (const Case &c : cases) {
            const double before = c.stored();
            QVERIFY(qAbs(before - c.value) > 1e-9);
            SWMMObjectRef target;
            target.objectType = c.kind;
            target.name = QString::fromLatin1(c.name);
            project->selectionManager()->select(QSet<SWMMObjectRef>{target},
                                                SelectionManager::Replace);
            QObject *bound = nullptr;
            QTRY_VERIFY(bound = [&]() -> QObject * {
                for (QObject *o : panel->findChildren<QObject *>())
                    if (o->property("name").toString() == target.name &&
                        o->metaObject()->indexOfProperty(c.property) >= 0)
                        return o;
                return nullptr;
            }());
            const int steps = project->canvas()->undoStack()->index();
            QVERIFY2(bound->setProperty(c.property, c.value), c.property);
            QCOMPARE(c.stored(), c.value);
            QVERIFY2(project->canvas()->undoStack()->index() == steps + 1,
                     qPrintable(QStringLiteral("%1 left no undo step").arg(c.property)));
            project->canvas()->undoStack()->undo();
            QCOMPARE(c.stored(), before);
        }

        project->selectionManager()->clear();
        closeProjects();
        QTRY_VERIFY(!project);
    }

    /** @brief Owner 2026-12-16: Select, Pan and Full Extent have faces on Home > Navigate, beside
     *  their mirrors on the tool wheel. */
    void navigateHoldsSelectPanAndFullExtent()
    {
        auto *home = m_win->findChild<QToolBar *>(QStringLiteral("toolBarHome"));
        QVERIFY(home);
        RibbonGroup *navigate = nullptr;
        for (auto *group : home->findChildren<RibbonGroup *>(Qt::FindDirectChildrenOnly))
            if (group->caption() == QLatin1String("Navigate"))
                navigate = group;
        QVERIFY(navigate);
        for (const char *name : {"actionSelect", "actionPan", "actionZoomExtent"}) {
            auto *action = m_win->findChild<QAction *>(QLatin1String(name));
            QVERIFY2(action, name);
            QVERIFY2(navigate->groupActions().contains(action), name);
        }
    }

    /** @brief Owner 2026-12-09: Identify has a face on Home > Navigate and on the tool wheel. A
     *  click names the object under the pointer in Properties through the editor a selection
     *  opens, within the click tolerance, and selects nothing. */
    void identifyNamesTheObjectInProperties()
    {
        auto *identify = m_win->findChild<QAction *>(QStringLiteral("actionIdentify"));
        QVERIFY2(identify, "no Identify command");
        QVERIFY(identify->isCheckable());
        auto *home = m_win->findChild<QToolBar *>(QStringLiteral("toolBarHome"));
        QVERIFY(home);
        RibbonGroup *navigate = nullptr;
        for (auto *group : home->findChildren<RibbonGroup *>(Qt::FindDirectChildrenOnly))
            if (group->caption() == QLatin1String("Navigate"))
                navigate = group;
        QVERIFY(navigate);
        QVERIFY2(navigate->groupActions().contains(identify), "Identify is not on Home > Navigate");

        QVERIFY(QMetaObject::invokeMethod(m_win, "onNewProject", Qt::DirectConnection));
        const auto projects = m_win->findChildren<SWMMVisProjectWindow *>();
        QCOMPARE(projects.size(), 1);
        QPointer<SWMMVisProjectWindow> project = projects.first();
        QTRY_VERIFY(project->modelLayer()->engine());
        auto *mdi = m_win->findChild<QMdiArea *>();
        QTRY_COMPARE(mdi->activeSubWindow(), static_cast<QMdiSubWindow *>(project.data()));
        auto *model = project->modelLayer();
        QVERIFY(model->applyNodeAdd(QStringLiteral("J1"), SWMM_NODE_JUNCTION, 10.0, 20.0));
        QCOMPARE(swmm_node_set_invert_elev(model->engine(), swmm_node_index(model->engine(), "J1"),
                                           123.0),
                 SWMM_OK);
        project->selectionManager()->clear();

        m_win->resize(1600, 1000);
        m_win->show();
        auto *canvas = project->canvas();
        canvas->setExtent(MapExtent(0.0, 0.0, 40.0, 40.0), false);
        QTest::qWait(30);

        identify->trigger();
        QVERIFY(identify->isChecked());
        OpenSWMMVisMapTool *tool = canvas->activeTool();
        QVERIFY(tool);
        QCOMPARE(project->toolActionKeys().value(tool), QStringLiteral("actionIdentify"));

        auto *panel = m_win->findChild<PropertiesPanel *>();
        QVERIFY(panel);
        panel->clear();
        const auto editorOf = [panel](const QString &name) -> SWMMJunctionPropertyAdapter * {
            for (auto *adapter : panel->findChildren<SWMMJunctionPropertyAdapter *>())
                if (adapter->name() == name)
                    return adapter;
            return nullptr;
        };
        int px = 0, py = 0;
        tool->toPixelCoords(10.0, 20.0, px, py);
        // Three pixels beside the node: the click tolerance decides, not the map point alone.
        const QPointF at(px + 3, py);
        QMouseEvent press(QEvent::MouseButtonPress, at, at, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        tool->mousePressEvent(&press);
        QTRY_VERIFY2(editorOf(QStringLiteral("J1")), "Identify did not open J1's editor");
        QCOMPARE(editorOf(QStringLiteral("J1"))->invertElev(), 123.0);
        QVERIFY2(project->selectionManager()->selection().isEmpty(), "Identify selected the node");

        m_win->findChild<QAction *>(QStringLiteral("actionSelect"))->trigger();
        QVERIFY(!identify->isChecked());
        closeProjects();
        QTRY_VERIFY(!project);
    }

    /*! The groundwater commands of the ribbon and the Model menu open their part of the dock. */
    void groundwaterCommandsOpenTheDock()
    {
        using openswmmvis::ui::GroundwaterFeaturesPage;
        using openswmmvis::ui::GroundwaterPanel;
        auto *dock = m_win->findChild<GroundwaterPanel *>();
        QVERIFY(dock);
        const auto trigger = [&](const char *name) {
            dock->hide();
            auto *action = m_win->findChild<QAction *>(QLatin1String(name));
            if (action)
                action->trigger();
            return action && !dock->isHidden();
        };
        QVERIFY(trigger("actionMesh2DGWEdgeBoundaries"));
        QCOMPARE(dock->part(), GroundwaterPanel::Part::Features);
        QCOMPARE(dock->features()->kind(), GroundwaterFeaturesPage::EdgeBoundaries);
        QVERIFY(trigger("actionMesh2DGWNodeBeds"));
        QCOMPARE(dock->part(), GroundwaterPanel::Part::Features);
        QCOMPARE(dock->features()->kind(), GroundwaterFeaturesPage::NodeBeds);
        QVERIFY(trigger("actionMesh2DGWParams"));
        QCOMPARE(dock->part(), GroundwaterPanel::Part::Zones);
        auto *open = m_win->findChild<QAction *>(QStringLiteral("actionMesh2DGWParams"));
        QVERIFY(open->isChecked()); // the ribbon shows that the dock is open
        dock->hide();
        QVERIFY(!open->isChecked());
    }

    // Review E-21 (workplans/GUI_COMPREHENSIVE_REVIEW_2026-11-12.md): Help > Help
    // (and its standard shortcut) was connected to nothing.
    /** @brief Help > Help opens the same user manual as the Welcome page link. */
    void helpOpensTheUserManual()
    {
        auto *help = m_win->findChild<QAction *>(QStringLiteral("actionHelp"));
        QVERIFY(help);
        m_openedUrls.clear();
        QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "recordUrl");
        help->trigger();
        QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
        QCOMPARE(m_openedUrls.size(), 1);
        // The GUI manual's @page user_manual as published (doxygen puts it in
        // d4/d59 from the page name; checked live 2026-11-12).
        QCOMPARE(m_openedUrls.first().toString(),
                 QStringLiteral("https://www.hydrocouple.org/openswmm.gui/d4/d59/user_manual.html"));
    }

public slots:
    /** @brief URL handler standing in for the browser while Help is triggered. */
    void recordUrl(const QUrl &url) { m_openedUrls << url; }

private:
    /** @brief Close every project window, answering Discard to the prompt an
     *  untitled project always raises; the windows delete themselves on close. */
    void closeProjects()
    {
        QTimer discard;
        discard.setInterval(10);
        connect(&discard, &QTimer::timeout, this, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                if (auto *button = box->button(QMessageBox::Discard))
                    button->click();
        });
        discard.start();
        for (auto *project : m_win->findChildren<SWMMVisProjectWindow *>())
            project->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    SWMMVis *m_win = nullptr;
    CompactToolbarController *m_controller = nullptr;
    QToolBar *m_strip = nullptr;
    PlaybackStrip *m_playback = nullptr;
    MapToolsModel *m_mapTools = nullptr;
    QList<QUrl> m_openedUrls;
};

QTEST_MAIN(TestRibbonOrganization)
#include "test_ribbon_organization.moc"
