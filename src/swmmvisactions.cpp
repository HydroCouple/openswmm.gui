/**
 * @file      swmmvisactions.cpp
 * @brief     UI redesign P1 — SWMMVis::registerActions(): the single adoption point where every
 *            catalog-listed QAction (authored in forms/swmmvis.ui or created programmatically
 *            during the constructor's initialize* chain) is registered with the ActionRegistry,
 *            which then applies the catalog/user-override shortcut bindings.
 *
 * UI redesign P1 — SWMMVis::registerActions(): the single adoption point
 * where every catalog-listed QAction (authored in forms/swmmvis.ui or
 * created programmatically during the constructor's initialize* chain)
 * is registered with the ActionRegistry, which then applies the
 * catalog/user-override shortcut bindings. Kept in its own translation
 * unit so src/swmmvis.cpp stops growing.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "swmmvis.h"
#include "ui_swmmvis.h"

#include "swmmvisprojectwindow.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/gisrasterlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "ui/actioncatalog.h"
#include "ui/actionregistry.h"
#include "ui/models/maptoolsmodel.h"
#include "ui/dialogs/preferencesdialog.h"
#include "ui/dialogs/componentexecutiondialog.h"
#include "ui/dialogs/composeropendialog.h"
#include "ui/dialogs/modelcheckdialog.h"
#include "ui/dialogs/hotstartinspectordialog.h"
#include "project/modelsnapshot.h"
#include "selection/selectionmanager.h"
#include "simulation/componentexecution.h"
#include "simulation/composerlaunch.h"
#include "plugins/componentstore.h"
#include "plugins/installedcomponents.h"
#include "ui/theme/iconfactory.h"
#include "ui/toolbars/compacttoolbarcontroller.h"
#include "ui/toolbars/mesheditingtoolbar.h"
#include "ui/toolbars/ribboncompactor.h"
#include "ui/toolbars/ribbongroup.h"
#include "ui/toolbars/terraintoolbar.h"
#include "ui/toolbars/viewtoolbar.h"
#include "ui/theme/chromestyle.h"
#include "ui/widgets/commandpalette.h"
#include "ui/widgets/commandpalettelauncher.h"
#include "ui/widgets/maptoolsoverlay.h"
#include "ui/widgets/playbackstrip.h"
#include "ui/widgets/viewcontrolsoverlay.h"
#include "scene/globeview.h"
#include "scene/sceneviewactions.h"

#include <QMessageBox>
#include <QProcess>
#include <QSettings>
#include <QAction>
#include <QApplication>
#include <QFileInfo>
#include <QFileDialog>
#include <QMenu>
#include <QPointer>
#include <QToolBar>
#include <QToolButton>

void SWMMVis::registerActions()
{
    qApp->installEventFilter(this);
    auto *componentExecution = new QAction(tr("Component execution…"), this);
    componentExecution->setObjectName(QStringLiteral("actionComponentExecution"));
    connect(componentExecution, &QAction::triggered, this, [this] {
        auto *pw = activeProjectWindow();
        if (!pw || pw->isClosing() || pw->property("extensionRunCount").toInt() ||
            pw->property("extensionReadLeases").toInt() || !pw->property("extensionWriteLease").toString().isEmpty())
            return;
        if (mPreparingRunAttempts.contains(pw->extensionSessionId().toString(QUuid::WithoutBraces) +
                                          '/' + pw->engineVersion()))
            return;
        auto *model = openswmmvis::simulation::ComponentEngineRegistry::forProject(pw);
        if (!model->property("dirtyHookInstalled").toBool()) {
            connect(model, &openswmmvis::simulation::ComponentEngineRegistry::settingsChanged,
                    pw, [pw] { pw->setHasChanges(true); });
            model->setProperty("dirtyHookInstalled", true);
        }
        ComponentExecutionDialog dialog(model, this);
        dialog.exec();
    });
    if (ui->menuAnalysis)
        ui->menuAnalysis->addAction(componentExecution);
    // Open in Composer: write a composition from the saved model and open HydroCouple Composer's
    // window on it, with the components installed from the catalogue in its palette.
    auto *openInComposer = new QAction(tr("Open in Composer…"), this);
    openInComposer->setObjectName(QStringLiteral("actionOpenInComposer"));
    openInComposer->setToolTip(tr("Write a composition from the saved model and open HydroCouple "
                                  "Composer on it"));
    connect(openInComposer, &QAction::triggered, this, [this] {
        namespace sim = openswmmvis::simulation;
        auto *pw = activeProjectWindow();
        if (!pw || pw->isClosing() || !pw->modelLayer())
            return;
        auto *registry = sim::ComponentEngineRegistry::forProject(pw);
        const auto installed = openswmmvis::InstalledComponents::read(*openswmmvis::ComponentStore::instance());
        for (const auto &sentence : installed.withheld)
            onLogMessage(sentence, OpenSWMMVisLogMessage::Warning);
        ComposerOpenDialog dialog(QFileInfo(pw->modelLayer()->modelFilePath()).completeBaseName(),
                                  registry->mode(), static_cast<int>(installed.componentFolders.size()), this);
        if (dialog.exec() != QDialog::Accepted)
            return;
        // Composer is given the saved model (never the engine in memory), so save first.
        if (pw->hasChanges() || pw->modelLayer()->modelFilePath().isEmpty()) {
            if (QMessageBox::question(this, tr("Open in Composer"),
                                      tr("Composer is given the saved model. Save the project now?"),
                                      QMessageBox::Save | QMessageBox::Cancel) != QMessageBox::Save)
                return;
            QString error;
            if (!pw->save(&error) || pw->modelLayer()->modelFilePath().isEmpty()) {
                QMessageBox::warning(this, tr("Open in Composer"),
                                     tr("The project could not be saved:\n%1").arg(error));
                return;
            }
        }
        sim::ComposerLaunchRequest request;
        request.name = dialog.name();
        request.model = pw->modelLayer()->modelFilePath();
        request.settings = registry->settings();
        request.settings.insert(QStringLiteral("mode"), dialog.mode());
        request.fromModel = dialog.fromModel();
        request.program = QSettings().value(QStringLiteral("SWMMVis/Components/ComposerProgram")).toString();
        request.components = sim::componentLibraryFolder(
            QSettings().value(QStringLiteral("SWMMVis/Components/LibraryDirectory")).toString());
        request.installed = installed.componentFolders;
        QString why;
        const auto launch = sim::prepareComposerLaunch(request, &why);
        if (!launch) {
            QMessageBox::warning(this, tr("Open in Composer"), why);
            return;
        }
        if (!QProcess::startDetached(launch->program, launch->arguments, QFileInfo(launch->document).absolutePath())) {
            QMessageBox::warning(this, tr("Open in Composer"),
                                 tr("Composer could not be started. The composition was written to %1.")
                                     .arg(launch->document));
            return;
        }
        onLogMessage(tr("Opened %1 in Composer.").arg(launch->document));
    });
    if (ui->menuAnalysis)
        ui->menuAnalysis->addAction(openInComposer);
    // G-09 Check Model: open and initialize a copy as a run would; one window per project.
    auto *checkModel = new QAction(tr("Check Model"), this);
    checkModel->setObjectName(QStringLiteral("actionCheckModel"));
    checkModel->setToolTip(tr("Open and initialize a copy of the model as a run would, and list "
                              "every error and warning"));
    connect(checkModel, &QAction::triggered, this, [this] {
        auto *pw = activeProjectWindow();
        if (!pw || pw->isClosing() || !pw->modelLayer() || !pw->modelLayer()->engine())
            return;
        using openswmmvis::ui::ModelCheckDialog;
        auto *dialog = pw->findChild<ModelCheckDialog *>(QStringLiteral("modelCheckDialog"));
        if (!dialog) {
            const QPointer<SWMMVisProjectWindow> owner(pw);
            dialog = new ModelCheckDialog(
                [owner](QString *error) -> QString {
                    if (!owner || owner->isClosing()) {
                        if (error)
                            *error = tr("The project was closed.");
                        return {};
                    }
                    return openswmmvis::project::writeModelSnapshot(
                        owner, QStringLiteral("check"), QStringLiteral("check"), error);
                },
                [owner]() -> SWMM_Engine {
                    return owner && owner->modelLayer() ? owner->modelLayer()->engine() : nullptr;
                },
                pw);
            dialog->setObjectName(QStringLiteral("modelCheckDialog"));
            connect(dialog, &ModelCheckDialog::objectActivated, this,
                    [owner](const SWMMObjectRef &ref) {
                        if (!owner || !owner->selectionManager())
                            return;
                        owner->selectionManager()->select({ref}, SelectionManager::Replace);
                        if (auto *canvas = owner->canvas()) {
                            canvas->zoomToSelection();
                            canvas->flashSelection();
                        }
                    });
            connect(dialog, &ModelCheckDialog::checkFinished, this,
                    [this](const QString &summary, bool starts) {
                        onLogMessage(tr("Check Model: %1").arg(summary),
                                     starts ? OpenSWMMVisLogMessage::Information
                                            : OpenSWMMVisLogMessage::Error);
                    });
        }
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
        dialog->startCheck();
    });
    if (ui->menuAnalysis && ui->actionExecute)
        ui->menuAnalysis->insertAction(ui->actionExecute, checkModel);
    // G-09 hot-start inspector: any hot-start file; a SWMM 5 file is read against the open model.
    auto *inspectHotstart = new QAction(tr("Inspect Hot-Start File…"), this);
    inspectHotstart->setObjectName(QStringLiteral("actionInspectHotstart"));
    inspectHotstart->setToolTip(tr("Show, and for an OpenSWMM file edit, the state a hot-start "
                                   "file holds"));
    connect(inspectHotstart, &QAction::triggered, this, [this] {
        auto *pw = activeProjectWindow();
        const QPointer<SWMMVisProjectWindow> owner(pw && !pw->isClosing() ? pw : nullptr);
        const QString folder = owner && !owner->modelFilePath().isEmpty()
                                   ? QFileInfo(owner->modelFilePath()).absolutePath()
                                   : QString();
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Inspect Hot-Start File"), folder,
            tr("Hot-start files (*.hsf *.hs *.hot);;All files (*)"));
        if (path.isEmpty())
            return;
        auto *dialog = new openswmmvis::ui::HotStartInspectorDialog(
            [owner]() -> SWMM_Engine {
                return owner && owner->modelLayer() ? owner->modelLayer()->engine() : nullptr;
            },
            owner ? static_cast<QWidget *>(owner.data()) : this);
        connect(dialog, &openswmmvis::ui::HotStartInspectorDialog::objectActivated, this,
                [owner](const SWMMObjectRef &ref) {
                    if (!owner || !owner->selectionManager())
                        return;
                    owner->selectionManager()->select({ref}, SelectionManager::Replace);
                    if (auto *canvas = owner->canvas()) {
                        canvas->zoomToSelection();
                        canvas->flashSelection();
                    }
                });
        dialog->openFile(path);
        dialog->show();
    });
    if (ui->menuAnalysis && ui->actionExecute)
        ui->menuAnalysis->insertAction(ui->actionExecute, inspectHotstart);
    // App-level Undo / Redo, routed to the ACTIVE project's map undo stack.
    // Created disabled; onActiveSubWindowChanged() rebinds enabled-state to
    // the focused project's stack (canUndo/canRedoChanged) on every tab
    // switch, so the pair always mirrors the visible canvas.
    auto *undo = new QAction(tr("&Undo"), this);
    undo->setObjectName(QStringLiteral("actionUndo"));
    undo->setEnabled(false);
    auto *redo = new QAction(tr("&Redo"), this);
    redo->setObjectName(QStringLiteral("actionRedo"));
    redo->setEnabled(false);
    connect(undo, &QAction::triggered, this, [this] {
        if (auto *pw = activeProjectWindow())
            if (pw->canvas() && pw->canvas()->undoStack())
                pw->canvas()->undoStack()->undo();
    });
    connect(redo, &QAction::triggered, this, [this] {
        if (auto *pw = activeProjectWindow())
            if (pw->canvas() && pw->canvas()->undoStack())
                pw->canvas()->undoStack()->redo();
    });

    // Edit menu front: Undo, Redo, separator, then the .ui-authored items.
    if (ui->menuEdit && !ui->menuEdit->actions().isEmpty()) {
        QAction *first = ui->menuEdit->actions().first();
        ui->menuEdit->insertAction(first, undo);
        ui->menuEdit->insertAction(first, redo);
        ui->menuEdit->insertSeparator(first);
    }

    // Map tools: the tool wheel on every map (workplans/MAP_TOOL_WHEEL_AND_PLAYBACK_STRIP_2026-12-02.md).
    // One model for every project window; View holds the show/hide toggle, the fixed positions
    // (moving the wheel without dragging) and the keyboard route to its hub.
    mMapTools = new openswmmvis::ui::MapToolsModel(this);
    auto *showMapTools = new QAction(tr("&Map Tools"), this);
    showMapTools->setObjectName(QStringLiteral("actionShowMapTools"));
    showMapTools->setCheckable(true);
    showMapTools->setChecked(mMapTools->isVisible());
    showMapTools->setToolTip(tr("Show the map tools on every map"));
    connect(showMapTools, &QAction::toggled, mMapTools,
            &openswmmvis::ui::MapToolsModel::setVisible);
    connect(mMapTools, &openswmmvis::ui::MapToolsModel::visibleChanged, showMapTools,
            &QAction::setChecked);
    auto *focusMapTools = new QAction(tr("Move Focus to Map Tools"), this);
    focusMapTools->setObjectName(QStringLiteral("actionFocusMapTools"));
    focusMapTools->setToolTip(tr("Move keyboard focus to the map tools; again returns to the map"));
    connect(focusMapTools, &QAction::triggered, this, [this] {
        MapCanvas *canvas = activeCanvas();
        auto *wheel = openswmmvis::ui::MapToolsOverlay::forCanvas(canvas);
        if (!wheel)
            return;
        // In the 3D view the cycle is map, wheel, view controls, map (3D design spec section 2).
        SWMMVisProjectWindow *window = activeProjectWindow();
        openswmmvis::scene::GlobeView *globe = window ? window->globeView() : nullptr;
        openswmmvis::ui::ViewControlsOverlay *controls =
            globe && globe->isShownOverCanvas() && globe->viewControls()->isVisible()
                ? globe->viewControls()
                : nullptr;
        if (wheel->isAncestorOf(QApplication::focusWidget())) {
            wheel->closeWheel(false);
            if (controls)
                controls->focusControls();
            else
                canvas->setFocus(Qt::ShortcutFocusReason);
        } else if (controls && controls->hasFocusInside()) {
            canvas->setFocus(Qt::ShortcutFocusReason);
        } else {
            wheel->focusTools();
        }
    });
    auto *mapToolsPosition = new QMenu(tr("Map Tools &Position"), this);
    mapToolsPosition->setObjectName(QStringLiteral("menuMapToolsPosition"));
    connect(mapToolsPosition, &QMenu::aboutToShow, this, [this, mapToolsPosition] {
        mapToolsPosition->clear();
        openswmmvis::ui::MapToolsOverlay::populateMenu(mapToolsPosition, mMapTools, false);
    });
    // The playback strip shows whenever the active map has results; this turns it off and on
    // (the choice is saved). QMainWindow::restoreState ran before this, so re-apply the rule.
    auto *showPlayback = new QAction(tr("&Playback Controls"), this);
    showPlayback->setObjectName(QStringLiteral("actionShowPlaybackControls"));
    showPlayback->setCheckable(true);
    showPlayback->setChecked(mPlaybackStrip->isWanted());
    showPlayback->setToolTip(tr("Show the playback controls while the map has results"));
    connect(showPlayback, &QAction::toggled, mPlaybackStrip,
            &openswmmvis::ui::PlaybackStrip::setWanted);
    connect(mPlaybackStrip, &openswmmvis::ui::PlaybackStrip::wantedChanged, showPlayback,
            &QAction::setChecked);
    mPlaybackStrip->refresh();
    // The 3D view's commands (3D design spec section 9), kept in step with the active document.
    auto *sceneActions = new openswmmvis::scene::SceneViewActions(
        this, ui->mdiAreaCentral, [this] { return activeProjectWindow(); });
    if (ui->menuView) {
        ui->menuView->addSeparator();
        ui->menuView->addAction(showMapTools);
        ui->menuView->addAction(sceneActions->showViewControls());
        ui->menuView->addMenu(mapToolsPosition);
        ui->menuView->addAction(focusMapTools);
        ui->menuView->addAction(showPlayback);
        ui->menuView->addSeparator();
        ui->menuView->addMenu(sceneActions->view3DMenu());
        ui->menuView->addMenu(sceneActions->rendererMenu());
    }

    // Command palette (P7) — a searchable route to every registered
    // action. Lazy find-or-create so the widget only exists once used.
    auto *paletteAction = new QAction(tr("&Command Palette…"), this);
    paletteAction->setObjectName(QStringLiteral("actionCommandPalette"));
    paletteAction->setToolTip(tr("Search and run any command by name"));
    connect(paletteAction, &QAction::triggered, this, [this] {
        auto *dlg = findChild<openswmmvis::ui::CommandPalette *>(QStringLiteral("commandPalette"));
        if (!dlg)
            dlg = new openswmmvis::ui::CommandPalette(this);
        dlg->popup();
    });
    if (ui->menuView) {
        ui->menuView->addSeparator();
        ui->menuView->addAction(paletteAction);
    }

    // Help → Keyboard Shortcuts… (P8) — Preferences pre-navigated to the
    // Keyboard page.
    auto *shortcutsAction = new QAction(tr("&Keyboard Shortcuts…"), this);
    shortcutsAction->setObjectName(QStringLiteral("actionKeyboardShortcuts"));
    connect(shortcutsAction, &QAction::triggered, this, [this] {
        PreferencesDialog dlg(this);
        dlg.openAtCategory(tr("Keyboard"));
        dlg.exec();
    });
    if (ui->menuHelp) {
        QAction *anchor = ui->menuHelp->actions().isEmpty()
                              ? nullptr
                              : ui->menuHelp->actions().constLast(); // before About
        ui->menuHelp->insertAction(anchor, shortcutsAction);
    }

    // Adopt-in-place sweep: every catalog entry whose objectName resolves
    // under the main window is registered and gets its effective shortcut
    // applied. Entries that don't resolve (not yet created on this
    // platform/build) are tolerated, mirroring the historical
    // findChild-by-name behavior.
    auto *registry = openswmmvis::ui::ActionRegistry::instance();
    registry->registerFromCatalog(this);

    // Theme-aware icon sweep (P3): re-assign each registered action's icon
    // through IconFactory so glyphs recolor with the light/dark theme.
    // Entries with an empty icon alias keep whatever they already have.
    for (const auto &entry : openswmmvis::ui::kActionCatalog) {
        if (!entry.icon || !*entry.icon)
            continue;
        QAction *act = registry->action(QString::fromLatin1(entry.id));
        if (!act)
            continue;
        const QIcon themed = openswmmvis::ui::IconFactory::icon(QString::fromLatin1(entry.icon));
        if (!themed.isNull())
            act->setIcon(themed);
    }

    // Availability reasons (process-aware editing plan §5): a disabled
    // command explains itself on hover. The enable state stays with the
    // code that owns it (project open, run state, mesh toolbar, undo stack).
    {
        const QString needProject = tr("Open or create a project first.");
        for (const auto &entry : openswmmvis::ui::kActionCatalog)
            if (entry.tags & openswmmvis::ui::RequiresProject)
                registry->setDisabledReason(QString::fromLatin1(entry.id), needProject);
        for (const char *id : {"import.swmmOutput", "import.vector", "import.raster", "import.wms",
                               "import.wfs", "import.delimited", "import.basemap", "import.mesh2d"})
            registry->setDisabledReason(QString::fromLatin1(id), needProject);
        registry->setDisabledReason(QStringLiteral("file.close"), tr("No tab is open."));
        const QString noRun = tr("No simulation is running.");
        registry->setDisabledReason(QStringLiteral("sim.pause"), noRun);
        registry->setDisabledReason(QStringLiteral("sim.stop"), noRun);
        const QString needMesh = tr("Load or generate a 2D mesh first.");
        for (const char *id : {"mesh.selectVertices", "mesh.selectEdges", "mesh.autoCouple",
                               "mesh.remap", "mesh.editInTable", "mesh.reviewOwnership"})
            registry->setDisabledReason(QString::fromLatin1(id), needMesh);
        // The Mesh 2D tab owns the enable state of its selection- and
        // process-gated commands, so it also says which condition blocks each.
        if (mMeshEditingToolbar) {
            const auto meshReasons = [this, registry] {
                for (const char *id : {"mesh.assignInfiltration", "mesh.assignGroundwater",
                                       "mesh.assignSurfaceQuality", "mesh.snow",
                                       "mesh.heatFromRaster"}) {
                    const QString key = QString::fromLatin1(id);
                    registry->setDisabledReason(
                        key, mMeshEditingToolbar->blockedReason(registry->action(key)));
                }
            };
            connect(mMeshEditingToolbar, &MeshEditingToolbar::commandStatesChanged, this,
                    meshReasons);
            meshReasons();
        }
        registry->setDisabledReason(QStringLiteral("mesh.clearSelection"),
                                    tr("Nothing is selected."));
        registry->setDisabledReason(QStringLiteral("edit.undo"),
                                    tr("Nothing to undo in the active project."));
        registry->setDisabledReason(QStringLiteral("edit.redo"),
                                    tr("Nothing to redo in the active project."));
    }

    // P6 — assemble the tabbed compact toolbar now that every action
    // (including Undo/Redo and the dock toggles) exists and is themed.
    initializeCompactToolbar();
    updateContextualTabs();
}

void SWMMVis::initializeCompactToolbar()
{
    using openswmmvis::ui::CompactToolbarController;
    using openswmmvis::ui::IconFactory;
    using openswmmvis::ui::RibbonFoldPriority;
    using openswmmvis::ui::RibbonGroup;

    // Process-aware editing plan, Phase 1 (docs/development/
    // process-aware-spatial-editing.md §4): every command has ONE ribbon
    // home, recorded in its catalog entry's `tab` field and checked against
    // this layout by test_ribbon_organization. Groups keep the ArcGIS-style
    // captions and large icon + label faces; related families sit in
    // visible two-row stacks (small icon + label, every row its own
    // button — never a dropdown, which the August revision ruled out).
    // Every command keeps its label at every width: a group that does not
    // fit folds into one labeled group button (interface modernization V3).
    // Select, Pan and Full Extent live on the floating Map tools bar, and Undo
    // and Redo at the right end of the tab strip, instead of on five tabs.
    // Unresolved names are skipped, same tolerance as the registry sweep.
    /**
     * @brief Resolve existing child actions by object name. Argument `names`: borrowed
     * initializer-list of required nonnull C strings read synchronously. Returns: borrowed matching
     * QAction list in requested order, skipping absent entries; no ownership transfer.
     */
    const auto resolve = [this](std::initializer_list<const char *> names) {
        QList<QAction *> actions;
        for (const char *name : names)
            if (auto *act = findChild<QAction *>(QLatin1String(name)))
                actions.append(act);
        return actions;
    };
    /**
     * @brief Append a captioned ribbon group of large faces. Argument `bar`: required borrowed
     * toolbar receiving the group widget. Argument `caption`: copied group title. Argument
     * `names`: action object names resolved synchronously (may be empty when the group only
     * holds stacks). Returns: new Qt-owned group; shares original action identities.
     */
    /**
     * @brief Give a group large faces for the named actions (a bar's own group, like the View
     * bar's, is filled this way). Argument `group`: required borrowed group. Argument `names`:
     * action object names resolved synchronously; a name that resolves to nothing adds no face.
     */
    const auto fill = [&resolve](RibbonGroup *group, std::initializer_list<const char *> names) {
        for (QAction *act : resolve(names))
            group->addAction(act);
    };
    const auto addGroup = [this, &fill](QToolBar *bar, const QString &caption,
                                        std::initializer_list<const char *> names) {
        auto *group = new RibbonGroup(caption, this);
        fill(group, names);
        bar->addWidget(group);
        return group;
    };
    /**
     * @brief Append stack columns to a group. Argument `group`: required borrowed group.
     * Argument `columns`: one inner list per column, at most two names each, resolved in order;
     * an inner list that resolves to nothing adds no column.
     */
    using Columns = std::initializer_list<std::initializer_list<const char *>>;
    const auto addStacks = [&resolve](RibbonGroup *group, Columns columns) {
        for (const auto &column : columns) {
            const QList<QAction *> actions = resolve(column);
            if (!actions.isEmpty())
                group->addStack(actions);
        }
    };

    // Ribbon faces read better with short labels; menus keep the full
    // action text (iconText only affects tool buttons). Large faces wrap
    // onto two lines at a word boundary, ArcGIS-Pro style ('\n' renders
    // natively in QToolButton); stacked rows sit beside a small icon and
    // stay on one line. Pinning iconText also freezes faces whose action
    // text mutates at runtime (dock toggles track their dock titles).
    static constexpr struct {
        const char *name;
        const char *label;
    } kShortLabels[] = {
        // Home — large faces
        {"actionZoomExtent", QT_TR_NOOP("Full\nExtent")},
        {"actionZoomToSelection", QT_TR_NOOP("Zoom to\nSelection")},
        {"actionInvertSelection", QT_TR_NOOP("Invert")},
        {"actionSelectByLocation", QT_TR_NOOP("By\nLocation")},
        {"actionSelectUpstream", QT_TR_NOOP("Upstream")},
        {"actionSelectDownstream", QT_TR_NOOP("Downstream")},
        // Map tools (icon-only there; the label still names the menu entry)
        {"actionSelectByPolygon", QT_TR_NOOP("Select by\nPolygon")},
        // Home — stacked rows
        {"actionSaveAs", QT_TR_NOOP("Save As")},
        {"actionExportMap", QT_TR_NOOP("Export Map")},
        {"actionCopy", QT_TR_NOOP("Copy View")},
        {"actionAddSWMMOutput", QT_TR_NOOP("SWMM Output")},
        {"actionAdd2DResults", QT_TR_NOOP("2D Results")},
        {"actionAddMesh2D", QT_TR_NOOP("2D Mesh")},
        {"actionAddVectorData", QT_TR_NOOP("Vector Data")},
        {"actionAddRasterData", QT_TR_NOOP("Raster Data")},
        {"actionAddDelimeteredData", QT_TR_NOOP("Delimited")},
        {"actionAddWMSData", QT_TR_NOOP("Web Layers")},
        {"actionAddWFSData", QT_TR_NOOP("WFS")},
        {"actionAddBasemap", QT_TR_NOOP("Basemap")},
        {"actionPauseExecution", QT_TR_NOOP("Pause")},
        {"actionCancelExecution", QT_TR_NOOP("Cancel")},
        {"actionToggleDockSimulationStatus", QT_TR_NOOP("Simulation Status")},
        {"actionOptions", QT_TR_NOOP("Simulation Options")},
        {"actionLayerStylingDock", QT_TR_NOOP("Layer Styling")},
        {"actionStyleManager", QT_TR_NOOP("Styles")},
        {"actionShowWelcome", QT_TR_NOOP("Welcome")},
        // Scenario Manager — large faces (design screens 01 and 22)
        {"actionScenarioManager", QT_TR_NOOP("Scenario\nManager")},
        {"actionNewScenario", QT_TR_NOOP("New\nscenario")},
        {"actionSwitchScenario", QT_TR_NOOP("Switch")},
        {"actionMilestone", QT_TR_NOOP("Milestone")},
        {"actionUpdateFromBaseline", QT_TR_NOOP("Update from\nBaseline")},
        {"actionFollowBaseline", QT_TR_NOOP("Follow\nBaseline")},
        {"actionCommitRevision", QT_TR_NOOP("Commit…")},
        {"actionUndoRevision", QT_TR_NOOP("Undo\nrevision")},
        {"actionCompareWith", QT_TR_NOOP("Compare\nwith…")},
        {"actionCombineInto", QT_TR_NOOP("Combine\ninto…")},
        {"actionExportPatch", QT_TR_NOOP("Export\npatch")},
        {"actionApplyPatch", QT_TR_NOOP("Apply\npatch…")},
        {"actionControlActions", QT_TR_NOOP("Control\nactions")},
        {"actionCleanUpHistory", QT_TR_NOOP("Clean\nup…")},
        {"actionResultDeltas", QT_TR_NOOP("Result\ndeltas")},
        {"actionPlotVsBaseline", QT_TR_NOOP("Plot vs\nbaseline")},
        // View — large faces and stacked rows (owner 2026-12-09)
        {"actionMapRenderer2D", QT_TR_NOOP("2D\nCanvas")},
        {"actionMapRenderer3D", QT_TR_NOOP("3D\nScene")},
        {"actionShowViewControls", QT_TR_NOOP("View\nControls")},
        {"actionView3DLockPlan", QT_TR_NOOP("Lock Plan")},
        // Model — large faces
        {"actionEditExisting", QT_TR_NOOP("Edit\nNetwork")},
        // Every Climate member opens the one Climatology dialog (on its own
        // tab), so the split face reads "Climate"; the dropdown and the menu
        // keep the member names (they show text, not iconText).
        {"actionTemperature", QT_TR_NOOP("Climate")},
        {"actionWind", QT_TR_NOOP("Climate")},
        {"actionSnow", QT_TR_NOOP("Climate")},
        {"actionEvaporation", QT_TR_NOOP("Climate")},
        {"actionSolarRadiation", QT_TR_NOOP("Climate")},
        {"actionFrozenGround", QT_TR_NOOP("Climate")},
        {"actionImportFeatureLayer", QT_TR_NOOP("Import\nFeatures")},
        {"actionGenerateMesh", QT_TR_NOOP("Generate\nMesh")},
        // Model — stacked rows
        {"actionAddJunction", QT_TR_NOOP("Junction")},
        {"actionAddOutfall", QT_TR_NOOP("Outfall")},
        {"actionAddStorage", QT_TR_NOOP("Storage")},
        {"actionAddFlowDivider", QT_TR_NOOP("Flow Divider")},
        {"actionAddVirtualJunction", QT_TR_NOOP("Virtual Junction")},
        {"actionAddInletJunction", QT_TR_NOOP("Inlet Junction")},
        {"actionAddLidNode", QT_TR_NOOP("LID Node")},
        {"actionAddPipe", QT_TR_NOOP("Conduit")},
        {"actionAddPump", QT_TR_NOOP("Pump")},
        {"actionAddOrifice", QT_TR_NOOP("Orifice")},
        {"actionAddWeir", QT_TR_NOOP("Weir")},
        {"actionAddOutlet", QT_TR_NOOP("Outlet")},
        {"actionAddSubcatchment", QT_TR_NOOP("Subcatchment")},
        {"actionRainGauge", QT_TR_NOOP("Rain Gage")},
        {"actionAssignRainGages", QT_TR_NOOP("Assign Rain Gages")},
        {"actionNewSnowpack", QT_TR_NOOP("Snowpack")},
        {"actionNewUnitHydrograph", QT_TR_NOOP("Unit Hydrograph")},
        {"actionNewTimeSeries", QT_TR_NOOP("Time Series")},
        {"actionNewCurve", QT_TR_NOOP("Curve")},
        {"actionNewPattern", QT_TR_NOOP("Pattern")},
        {"actionNewTransect", QT_TR_NOOP("Transect")},
        {"actionNewStreet", QT_TR_NOOP("Street")},
        {"actionNewInlet", QT_TR_NOOP("Inlet")},
        {"actionNewAquifer", QT_TR_NOOP("Aquifer")},
        {"actionNewLidControl", QT_TR_NOOP("LID Control")},
        {"actionNewControlRule", QT_TR_NOOP("Control Rule")},
        {"actionNewPollutant", QT_TR_NOOP("Pollutant")},
        {"actionNewLandUse", QT_TR_NOOP("Land Use")},
        {"actionEditReactionSystem", QT_TR_NOOP("Reactions")},
        {"actionEditInitialQuality", QT_TR_NOOP("Initial Quality")},
        {"actionEditWaterAgeSources", QT_TR_NOOP("Water Age")},
        {"actionEditHeatConfig", QT_TR_NOOP("Heat")},
        {"actionUserFlags", QT_TR_NOOP("User Flags")},
        {"actionSetProjectCRS", QT_TR_NOOP("Project CRS")},
        {"actionAddText", QT_TR_NOOP("Text Layers")},
        // Features
        {"actionNewFeatureLayer", QT_TR_NOOP("New Feature\nLayer")},
        {"actionFeatureEditMode", QT_TR_NOOP("Edit\nFeatures")},
        {"actionFeatureDelete", QT_TR_NOOP("Delete\nFeature")},
        {"actionFeatureDrawPoint", QT_TR_NOOP("Draw\nPoint")},
        {"actionFeatureDrawLine", QT_TR_NOOP("Draw\nLine")},
        {"actionFeatureDrawPolygon", QT_TR_NOOP("Draw\nPolygon")},
        // Mesh 2D (MeshEditingToolbar labels its own tools; these are the
        // host-created commands it places). Groundwater has five commands,
        // so they sit in stacked rows and keep to one line.
        {"actionBurnChannels", QT_TR_NOOP("Burn\nChannels")},
        {"actionMeshAssignFromRaster", QT_TR_NOOP("From\nRaster")},
        {"actionMeshAssignFromVector", QT_TR_NOOP("From\nShapefile")},
        {"actionMeshAssignInfilToSelection", QT_TR_NOOP("Infiltration\nto Selection")},
        {"actionAssignGroundwater", QT_TR_NOOP("Assign Spatial Values")},
        {"actionMesh2DGWParams", QT_TR_NOOP("Groundwater\nPanel")},
        {"actionMesh2DGWSettings", QT_TR_NOOP("Model Settings")},
        {"actionMesh2DGWInitCond", QT_TR_NOOP("State")},
        {"actionMesh2DGWEdgeBoundaries", QT_TR_NOOP("Edge Boundaries")},
        {"actionMesh2DGWNodeBeds", QT_TR_NOOP("Node Beds")},
        {"actionMesh2DSurfaceQuality", QT_TR_NOOP("Surface\nQuality")},
        {"actionAssignSurfaceQuality", QT_TR_NOOP("Assign\nSurface Quality")},
        {"actionMeshSnow", QT_TR_NOOP("Assign\nSnow")},
        {"actionMeshHeatFromRaster", QT_TR_NOOP("Heat from\nRaster")},
        {"actionMeshProfile", QT_TR_NOOP("Mesh\nProfile")},
        // Terrain
        {"actionTerrainProfile", QT_TR_NOOP("Terrain\nProfile")},
        {"actionSaveOnlineTerrain", QT_TR_NOOP("Save Online\nTerrain")},
        // Analysis
        {"actionSummarizeResults", QT_TR_NOOP("Summarize")},
        {"actionTabularView", QT_TR_NOOP("Tabular\nView")},
        {"actionTabularResults", QT_TR_NOOP("Tabular\nResults")},
        {"actionPlotTimeSeries", QT_TR_NOOP("Time\nSeries")},
        {"actionPlotProfile", QT_TR_NOOP("1D Profile")},
        {"actionPlotProfile2D", QT_TR_NOOP("2D Profile")},
        {"actionRainfallVisualization", QT_TR_NOOP("Rainfall Visualization")},
        {"actionSavedProfiles", QT_TR_NOOP("Saved Profiles")},
        {"actionSaved2DSections", QT_TR_NOOP("Saved 2D Sections")},
        {"actionFlowBalanceDownstream", QT_TR_NOOP("Flow Balance Downstream")},
        {"actionFlowBalanceUpstream", QT_TR_NOOP("Flow Balance Upstream")},
        {"actionTravelTimeDownstream", QT_TR_NOOP("Travel Time Downstream")},
        {"actionTravelTimeUpstream", QT_TR_NOOP("Travel Time Upstream")},
        {"actionParticleTracer", QT_TR_NOOP("Particle\nTracking")},
        {"actionExport2DResults", QT_TR_NOOP("Export\n2D Results")},
        {"actionToggleDockToolbox", QT_TR_NOOP("Analysis\nToolbox")},
        // Animation
        {"actionSkipBack", QT_TR_NOOP("Skip\nBack")},
        {"actionSkipForward", QT_TR_NOOP("Skip\nForward")},
        {"actionShowLegend", QT_TR_NOOP("Show\nLegend")},
        {"actionSetStyle", QT_TR_NOOP("Set\nStyle")},
    };
    for (const auto &entry : kShortLabels)
        if (auto *act = findChild<QAction *>(QLatin1String(entry.name)))
            act->setIconText(tr(entry.label));

    // ── Home: project files, navigation, derived selection, data in, run,
    //    and the window (panels and styling) that replaced the View tab.
    //    Fold order (D3): Import folds first, then Window; Run and Selection
    //    never fold.
    mToolBarHome = new QToolBar(tr("Home"), this);
    mToolBarHome->setObjectName(QStringLiteral("toolBarHome"));
    addStacks(addGroup(mToolBarHome, tr("Project"), {"actionNew", "actionOpen", "actionSave"}),
              {{"actionSaveAs", "actionExportMap"}, {"actionCopy"}});
    addGroup(mToolBarHome, tr("Navigate"),
             {"actionSelect", "actionPan", "actionZoomIn", "actionZoomOut", "actionZoomExtent",
              "actionZoomToSelection", "actionIdentify", "actionMeasure"});
    // Select by Location and Search keep large faces; the three one-click commands share
    // stacks so the group fits the Home row at common widths.
    {
        auto *group =
            addGroup(mToolBarHome, tr("Selection"), {"actionSelectByLocation", "actionSearch"});
        addStacks(group,
                  {{"actionInvertSelection", "actionSelectUpstream"}, {"actionSelectDownstream"}});
        group->setFoldPriority(RibbonFoldPriority::Never);
    }
    {
        auto *group = addGroup(mToolBarHome, tr("Import"), {});
        addStacks(group, {{"actionAddSWMMOutput", "actionAdd2DResults"},
                          {"actionAddMesh2D", "actionAddVectorData"},
                          {"actionAddRasterData", "actionAddDelimeteredData"},
                          {"actionAddWMSData", "actionAddWFSData"},
                          {"actionAddBasemap"}});
        group->setFoldPriority(RibbonFoldPriority::First);
        group->setGroupIcon(IconFactory::icon(QStringLiteral("ImportData")));
    }
    {
        // Simulation Options sits with Run (owner 2026-12-18): changing the options and running
        // again is one loop, so neither takes a trip to another tab.
        auto *group = addGroup(mToolBarHome, tr("Run"), {"actionExecute"});
        addStacks(group, {{"actionPauseExecution", "actionCancelExecution"},
                          {"actionToggleDockSimulationStatus", "actionOptions"}});
        group->setFoldPriority(RibbonFoldPriority::Never);
    }

    // ── View (owner 2026-12-09): the renderer, the 3D display settings that apply with or
    //    without a terrain (1D and 2D results render in 3D on their own), the 3D camera, the sun
    //    and the window faces. Terrain-only controls stay on the contextual Terrain tab. The bar
    //    owns its groups; the commands are the menu's actions, so their enabling follows the
    //    document (SceneViewActions::refresh).
    mViewToolbar = new openswmmvis::ui::ViewToolbar(tr("View"), this);
    fill(mViewToolbar->rendererGroup(), {"actionMapRenderer2D", "actionMapRenderer3D"});
    fill(mViewToolbar->view3DGroup(),
         {"actionView3DPerspective", "actionView3DOrtho", "actionView3DPlan"});
    addStacks(mViewToolbar->view3DGroup(),
              {{"actionView3DLockPlan", "actionView3DNorthUp"}, {"actionShowViewControls"}});
    // Lighting is the 3D sun (every 3D view, so not a Terrain control): it opens the view's sun
    // popover and is enabled while the active document shows the 3D scene.
    fill(mViewToolbar->lightingGroup(), {"actionView3DLighting"});
    {
        // Every dock toggle stays one click away behind the same View →
        // Panels menu (the former View tab repeated all sixteen as faces).
        auto *group = mViewToolbar->windowGroup();
        auto *panels =
            new QAction(IconFactory::icon(QStringLiteral("PanelLeft")), tr("Panels"), this);
        panels->setObjectName(QStringLiteral("actionPanelsMenu"));
        panels->setToolTip(tr("Show or hide a panel — the same list as View → Panels"));
        panels->setMenu(findChild<QMenu *>(QStringLiteral("menuViewPanels")));
        group->addAction(panels)->setPopupMode(QToolButton::InstantPopup);
        addStacks(group, {{"actionLayerStylingDock", "actionStyleManager"}, {"actionShowWelcome"}});
    }

    // ── Model: network authoring, catchment and climate.
    mToolBarModel = new QToolBar(tr("Model"), this);
    mToolBarModel->setObjectName(QStringLiteral("toolBarModel"));
    addGroup(mToolBarModel, tr("Edit"), {"actionEditExisting"});
    addStacks(addGroup(mToolBarModel, tr("Nodes"), {}),
              {{"actionAddJunction", "actionAddOutfall"},
               {"actionAddStorage", "actionAddFlowDivider"},
               {"actionAddVirtualJunction", "actionAddInletJunction"},
               {"actionAddLidNode"}});
    addStacks(addGroup(mToolBarModel, tr("Links"), {}),
              {{"actionAddPipe", "actionAddPump"},
               {"actionAddOrifice", "actionAddWeir"},
               {"actionAddOutlet"}});
    {
        // Subcatchment and Rain Gage are drawing tools like the node and link
        // tools, so they take stack rows too; Climate keeps its split face.
        auto *group = addGroup(mToolBarModel, tr("Catchment"), {});
        addStacks(group, {{"actionAddSubcatchment", "actionRainGauge"},
                          {"actionAssignRainGages", "actionNewSnowpack"},
                          {"actionNewUnitHydrograph"}});
        // R4 — last-used split-button family: the face is the last-used
        // member (persisted per family id) and mirrors its checked state.
        group->addFamily(QStringLiteral("climate"),
                         resolve({"actionTemperature", "actionWind", "actionSnow",
                                  "actionEvaporation", "actionSolarRadiation",
                                  "actionFrozenGround"}));
    }
    // Generate Mesh lives here, not on the contextual Mesh 2D tab: it is how
    // a project gets its first mesh, before that tab can appear.
    addGroup(mToolBarModel, tr("2D Mesh"), {"actionGenerateMesh"});

    // ── Data (D2-B): data objects, process definitions and project setup, moved from Model so
    //    both tabs keep every label open at 1440 px.
    mToolBarData = new QToolBar(tr("Data"), this);
    mToolBarData->setObjectName(QStringLiteral("toolBarData"));
    addStacks(addGroup(mToolBarData, tr("Data Objects"), {}),
              {{"actionNewTimeSeries", "actionNewCurve"},
               {"actionNewPattern", "actionNewTransect"},
               {"actionNewStreet", "actionNewInlet"},
               {"actionNewAquifer", "actionNewLidControl"},
               {"actionNewControlRule"}});
    addStacks(addGroup(mToolBarData, tr("Processes"), {}),
              {{"actionNewPollutant", "actionNewLandUse"},
               {"actionEditReactionSystem", "actionEditInitialQuality"},
               {"actionEditWaterAgeSources", "actionEditHeatConfig"}});
    if (ui->actionAddText) {
        ui->actionAddText->setText(tr("Text Layers…"));
        ui->actionAddText->setToolTip(
            tr("Manage text layers, generate labels and edit text on the map"));
    }
    addStacks(addGroup(mToolBarData, tr("Setup"), {"actionImportFeatureLayer"}),
              {{"actionUserFlags", "actionSetProjectCRS"}, {"actionAddText"}});

    // Features — editable, GeoPackage-backed layers the user draws
    // (MESH_DIALOG_TABS_AND_FEATURE_LAYERS_PLAN §5.1). Its own tab rather
    // than a Model group: the drawing tools are modal, and none of it edits
    // the SWMM network. Returning to plain selection after a drawing tool is
    // the Map tools Select button, on every map.
    mToolBarFeatures = new QToolBar(tr("Features"), this);
    mToolBarFeatures->setObjectName(QStringLiteral("toolBarFeatures"));
    addGroup(mToolBarFeatures, tr("Layer"), {"actionNewFeatureLayer"});
    addGroup(mToolBarFeatures, tr("Edit"), {"actionFeatureEditMode", "actionFeatureDelete"});
    addGroup(mToolBarFeatures, tr("Draw"),
             {"actionFeatureDrawPoint", "actionFeatureDrawLine", "actionFeatureDrawPolygon"});
    addStacks(addGroup(mToolBarFeatures, tr("Modify"), {}),
              {{"actionFeatureAddPart", "actionFeatureAddHole"},
               {"actionFeatureEditVertex", "actionFeatureMove"}});

    // Mesh 2D (contextual) is one bar: MeshEditingToolbar builds Mesh →
    // Process → Select → the active process's group → Cell Data → Profile
    // (process-aware editing plan §4.2). Burn Channels joins its Mesh group.
    if (mMeshEditingToolbar)
        for (QAction *act : resolve({"actionBurnChannels"}))
            mMeshEditingToolbar->addMeshAction(act);

    // Analysis: the "Results Layers" widget group is added in
    // initializeAnalysisLayerCombos; action groups follow here. Show Mass
    // Balance stays menu-only — it opens the same viewer as Report.
    addGroup(mToolBarAnalysis, tr("Report"),
             {"actionSummarizeResults", "actionReport", "actionTabularView",
              "actionTabularResults"});
    mGroupPlots = addGroup(mToolBarAnalysis, tr("Plots"),
                           {"actionPlotTimeSeries", "actionPlotProfile", "actionPlotProfile2D"});
    addStacks(mGroupPlots,
              {{"actionRainfallVisualization", "actionSavedProfiles"}, {"actionSaved2DSections"}});
    addStacks(addGroup(mToolBarAnalysis, tr("Network"), {}),
              {{"actionFlowBalanceDownstream", "actionFlowBalanceUpstream"},
               {"actionTravelTimeDownstream", "actionTravelTimeUpstream"}});
    addGroup(mToolBarAnalysis, tr("2D"), {"actionParticleTracer"});
    addGroup(mToolBarAnalysis, tr("Export"), {"actionExport2DResults"});
    addGroup(mToolBarAnalysis, tr("Toolbox"), {"actionToggleDockToolbox"});

    // Scenario Manager (design screens 01 and 22).
    addGroup(mToolBarHistory, tr("Workspace"), {"actionScenarioManager"});
    addGroup(mToolBarHistory, tr("Scenario"),
             {"actionNewScenario", "actionSwitchScenario", "actionMilestone",
              "actionUpdateFromBaseline", "actionFollowBaseline"});
    addGroup(mToolBarHistory, tr("Revision"), {"actionCommitRevision", "actionUndoRevision"});
    addGroup(mToolBarHistory, tr("Compare"), {"actionCompareWith", "actionCombineInto"});
    addGroup(mToolBarHistory, tr("Patch"), {"actionExportPatch", "actionApplyPatch"});
    addGroup(mToolBarHistory, tr("Results"),
             {"actionResultDeltas", "actionPlotVsBaseline", "actionControlActions"});
    addGroup(mToolBarHistory, tr("File"), {"actionCleanUpHistory"});

    // Left-pack (iteration 3): groups are horizontally Fixed, so an
    // Expanding zero-min trailing spacer absorbs the leftover row width
    // — set icon separation, unused gap at the end by design.
    // RibbonCompactor discounts the spacer's one inter-item spacing by
    // objectName.
    for (QToolBar *bar : {mToolBarHome, mToolBarModel, mToolBarData, mToolBarAnalysis,
                          mToolBarFeatures, mToolBarHistory}) {
        auto *spacer = new QWidget(bar);
        spacer->setObjectName(QStringLiteral("ribbonBarSpacer"));
        spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        spacer->setMinimumSize(0, 0);
        bar->addWidget(spacer);
    }

    mCompactToolbar = new CompactToolbarController(this);
    mCompactToolbar->setContextualTabIcon(openswmmvis::ui::contextualTabFlagIcon());
    mCompactToolbar->addTab(QStringLiteral("home"), tr("Home"), {mToolBarHome});
    // View has no canvas modes, so the map tool wheel shows only its core there (as on Home).
    mCompactToolbar->addTab(QStringLiteral("view"), tr("View"),
                            QList<QToolBar *>{static_cast<QToolBar *>(mViewToolbar)});
    mCompactToolbar->addTab(QStringLiteral("model"), tr("Model"), {mToolBarModel});
    // Data has no canvas modes, so the map tool wheel shows only its core there (as on Home).
    mCompactToolbar->addTab(QStringLiteral("data"), tr("Data"), {mToolBarData});
    // Contextual tabs appear with their content (updateContextualTabs):
    // Terrain with a raster, Mesh 2D with a mesh or 2D results. Playback is
    // not a tab: the strip above the status bar shows with any results layer.
    mCompactToolbar->addTab(QStringLiteral("terrain"), tr("Terrain"),
                            QList<QToolBar *>{static_cast<QToolBar *>(mTerrainToolbar)},
                            /*contextual*/ true);
    mCompactToolbar->addTab(QStringLiteral("mesh2d"), tr("Mesh 2D"),
                            QList<QToolBar *>{static_cast<QToolBar *>(mMeshEditingToolbar)},
                            /*contextual*/ true);
    // Non-contextual: the New Feature Layer action must be reachable before
    // any feature layer exists, so the tab cannot be gated on having one.
    // Its actions are still project-gated by applyProjectOpenToActions.
    mCompactToolbar->addTab(QStringLiteral("features"), tr("Features"), {mToolBarFeatures});
    mCompactToolbar->addTab(QStringLiteral("analysis"), tr("Analysis"), {mToolBarAnalysis});
    mCompactToolbar->addTab(QStringLiteral("history"), tr("Scenario Manager"), {mToolBarHistory});

    // Undo and Redo sit at the right end of the tab strip, before the command palette launcher,
    // on every tab (Map tools plan D1). Explicit buttons, unlike QToolBar::addAction faces, keep
    // them in the Tab order.
    {
        QToolBar *strip = mCompactToolbar->stripToolBar();
        for (QAction *act : resolve({"actionUndo", "actionRedo"})) {
            auto *button = new QToolButton(strip);
            button->setDefaultAction(act);
            button->setAutoRaise(true);
            button->setToolButtonStyle(Qt::ToolButtonIconOnly);
            // 30 px faces with 18 px glyphs (interface modernization spec §3, Tab strip).
            button->setIconSize(QSize(18, 18));
            button->setFixedSize(30, 30);
            strip->addWidget(button);
        }
    }

    // Map tools: the core tools on every tab, then the current tab's canvas modes (plan D2: the
    // ribbon keeps its labeled faces; these are the same QActions, so checked state, shortcuts and
    // enabled state follow everywhere). A family name makes a split button with a last-used face.
    {
        using openswmmvis::ui::MapToolEntry;
        const auto plain = [&resolve](std::initializer_list<const char *> names) {
            QList<MapToolEntry> out;
            for (QAction *act : resolve(names))
                out.append({QString(), {act}});
            return out;
        };
        const auto split = [&resolve](const char *family, const QString &label,
                                      std::initializer_list<const char *> names) {
            const QList<QAction *> members = resolve(names);
            return members.isEmpty()
                       ? QList<MapToolEntry>{}
                       : QList<MapToolEntry>{{QString::fromLatin1(family), members, label}};
        };
        mMapTools->setCoreTools(plain(
            {"actionSelect", "actionSelectByPolygon", "actionPan", "actionZoomIn", "actionZoomOut",
             "actionZoomExtent", "actionZoomToSelection", "actionIdentify", "actionMeasure"}));
        mMapTools->setContextTools(
            QStringLiteral("model"),
            plain({"actionEditExisting"}) +
                split("mapToolsAddNode", tr("Add Node"),
                      {"actionAddJunction", "actionAddOutfall", "actionAddStorage",
                       "actionAddFlowDivider", "actionAddVirtualJunction", "actionAddInletJunction",
                       "actionAddLidNode"}) +
                split("mapToolsAddLink", tr("Add Link"),
                      {"actionAddPipe", "actionAddPump", "actionAddOrifice", "actionAddWeir",
                       "actionAddOutlet"}) +
                split("mapToolsAddCatchment", tr("Add Catchment"),
                      {"actionAddSubcatchment", "actionRainGauge"}),
            tr("Model"));
        mMapTools->setContextTools(QStringLiteral("terrain"), plain({"actionTerrainProfile"}),
                                   tr("Terrain"));
        mMapTools->setContextTools(QStringLiteral("mesh2d"),
                                   plain({"actionPick2DCells", "actionMeshSelectVertex",
                                          "actionMeshSelectEdge", "actionMeshProfile"}),
                                   tr("Mesh 2D"));
        mMapTools->setContextTools(
            QStringLiteral("features"),
            plain({"actionFeatureEditMode", "actionFeatureEditVertex", "actionFeatureMove"}) +
                split("mapToolsDraw", tr("Draw"),
                      {"actionFeatureDrawPoint", "actionFeatureDrawLine",
                       "actionFeatureDrawPolygon"}),
            tr("Features"));
        mMapTools->setContextTools(QStringLiteral("analysis"),
                                   plain({"actionPlotProfile", "actionPlotProfile2D"}),
                                   tr("Analysis"));
        connect(mCompactToolbar, &CompactToolbarController::currentTabChanged, mMapTools,
                &openswmmvis::ui::MapToolsModel::setContext);
    }
    mCompactToolbar->finalize();
    mMapTools->setContext(mCompactToolbar->currentTab());

    // R5 — responsive ribbon: one compactor per group-bearing bar folds
    // groups into labeled group buttons as width shrinks, in fold order
    // (promotions only past the 32 px dead band). The Mesh 2D bar's
    // process groups that are hidden are left out of the solve.
    for (QToolBar *bar :
         {mToolBarHome, static_cast<QToolBar *>(mViewToolbar), mToolBarModel, mToolBarData,
          static_cast<QToolBar *>(mTerrainToolbar), static_cast<QToolBar *>(mMeshEditingToolbar),
          mToolBarAnalysis, mToolBarFeatures, mToolBarHistory}) {
        const auto groups = bar->findChildren<RibbonGroup *>(Qt::FindDirectChildrenOnly);
        if (!groups.isEmpty())
            new openswmmvis::ui::RibbonCompactor(bar, groups);
    }

    // Right corner of the tab strip: the command-palette launcher (P7), drawn as a "Search
    // commands" field with its shortcut (interface modernization V2b).
    if (auto *paletteAction = findChild<QAction *>(QStringLiteral("actionCommandPalette"))) {
        QToolBar *strip = mCompactToolbar->stripToolBar();
        strip->addWidget(new openswmmvis::ui::CommandPaletteLauncher(paletteAction, strip));
        // 8 px from the window edge with the strip's 2 px spacing (spec §3, Tab strip).
        auto *edge = new QWidget(strip);
        edge->setObjectName(QStringLiteral("tabStripEndMargin"));
        edge->setFixedWidth(6);
        strip->addWidget(edge);
    }
}

void SWMMVis::updateContextualTabs()
{
    const bool haveProject = activeProjectWindow() != nullptr;
    for (const char *name : {"actionAddVectorData", "actionAddRasterData", "actionAddSWMMOutput",
                             "actionAddMesh2D", "actionAdd2DResults", "actionAddWMSData",
                             "actionAddWFSData", "actionAddBasemap", "actionAddDelimeteredData"}) {
        if (auto *action = findChild<QAction *>(QLatin1String(name)))
            action->setEnabled(haveProject);
    }
    if (!mCompactToolbar)
        return;

    disconnect(mMeshTabConnAdd);
    disconnect(mMeshTabConnRemove);
    disconnect(mTerrainTabConn);
    disconnect(mTerrainTabChoicesConn);

    auto *pw = activeProjectWindow();
    MapCanvas *canvas = pw ? pw->canvas() : nullptr;

    // Results layers count too: SWMM2DResultsLayer is a SIBLING of
    // SWMM2DMeshLayer, and the 2D-results tools on the Mesh Editing bar
    // (cell picking, mesh profile) must be reachable with a results-only
    // file loaded.
    /**
     * @brief Test contextual mesh-tab eligibility. Argument `c`: nullable borrowed canvas read
     * synchronously. Returns: true if any layer is a mesh or 2D results (visibility is irrelevant),
     * false otherwise.
     */
    const auto hasMesh2DContent = [](MapCanvas *c) {
        if (!c)
            return false;
        const auto layers = c->layers();
        for (OpenSWMMVisLayer *layer : layers) {
            if (qobject_cast<SWMM2DMeshLayer *>(layer) || qobject_cast<SWMM2DResultsLayer *>(layer))
                return true;
        }
        return false;
    };
    // The Terrain tab reveals once any raster (DEM candidate) is loaded.
    /**
     * @brief Test contextual terrain-tab eligibility. Argument `c`: nullable borrowed canvas.
     * Returns: true if any GISRasterLayer exists, including invisible/basemap rasters; false
     * otherwise.
     */
    const auto hasRaster = [](MapCanvas *c) {
        if (!c)
            return false;
        const auto layers = c->layers();
        for (OpenSWMMVisLayer *layer : layers) {
            if (qobject_cast<GISRasterLayer *>(layer))
                return true;
        }
        return false;
    };

    // So does a map on the Earth (owner 2026-12-20), and online terrain as the Ground: the tab
    // saves online terrain as a raster and takes Mapterhorn as the DEM, for who has no raster yet.
    auto *ground = pw ? pw->terrainDisplay() : nullptr;
    const auto hasTerrain = [hasRaster, ground](MapCanvas *c) {
        return hasRaster(c) ||
               (ground && (ground->onlineAvailable() ||
                           ground->heightSource() == openswmmvis::scene::HeightSource::Online));
    };

    // The playback strip shows with any results layer (1D or 2D, including
    // the live layer a running simulation attaches).
    /**
     * @brief Test whether there is anything to play. Argument `c`: nullable borrowed canvas.
     * Returns: true if any 1D or 2D results layer exists; false otherwise.
     */
    const auto hasResults = [](MapCanvas *c) {
        if (!c)
            return false;
        const auto layers = c->layers();
        for (OpenSWMMVisLayer *layer : layers) {
            if (qobject_cast<SWMMResultsLayer *>(layer) || qobject_cast<SWMM2DResultsLayer *>(layer))
                return true;
        }
        return false;
    };

    mCompactToolbar->setTabVisible(QStringLiteral("mesh2d"), hasMesh2DContent(canvas));
    mCompactToolbar->setTabVisible(QStringLiteral("terrain"), hasTerrain(canvas));
    mPlaybackStrip->setResultsAvailable(hasResults(canvas));
    if (canvas) {
        /**
         * @brief Refresh Terrain/Mesh 2D tab and playback strip visibility on the captured active canvas.
         * Takes no arguments and returns no value; connections use the compact-controller lifetime
         * and are explicitly replaced on project switches. Does not own the raw canvas.
         */
        const auto refresh = [this, canvas, hasMesh2DContent, hasTerrain, hasResults] {
            mCompactToolbar->setTabVisible(QStringLiteral("mesh2d"), hasMesh2DContent(canvas));
            mCompactToolbar->setTabVisible(QStringLiteral("terrain"), hasTerrain(canvas));
            mPlaybackStrip->setResultsAvailable(hasResults(canvas));
        };
        // Receiver context is the CONTROLLER, not `this`:
        // onActiveSubWindowChanged later blanket-disconnects
        // (canvas, layerAdded, this, nullptr) for the results combos,
        // which silently killed this refresh — the mesh loads
        // asynchronously AFTER activation, so the Mesh 2D tab never
        // appeared (iteration-3 regression fix).
        mMeshTabConnAdd = connect(canvas, &MapCanvas::layerAdded, mCompactToolbar, refresh);
        mMeshTabConnRemove = connect(canvas, &MapCanvas::layerRemoved, mCompactToolbar, refresh);
        mTerrainTabConn =
            connect(ground, &openswmmvis::scene::TerrainDisplayModel::displayChanged,
                    mCompactToolbar, refresh);
        mTerrainTabChoicesConn =
            connect(ground, &openswmmvis::scene::TerrainDisplayModel::groundChoicesChanged,
                    mCompactToolbar, refresh);
    }
}

QMenu *SWMMVis::createPopupMenu()
{
    // Dock toggles only — the compact-toolbar rows are tab-managed and
    // individually hiding them would break the tab illusion.
    auto *menu = new QMenu(this);
    for (const char *name :
         {"actionToggleDockToolbox", "actionToggleDockLayers", "actionToggleDockObjectBrowser",
          "actionToggleDockProperties", "actionToggleDockSectionView", "actionToggleDockGroundwater",
          "actionToggleDockAttributeTable", "actionToggleDockLegend", "actionToggleDockSimulationStatus", "actionToggleDockMessageLogs"}) {
        if (auto *act = findChild<QAction *>(QLatin1String(name)))
            menu->addAction(act);
    }
    return menu;
}

void SWMMVis::rebindUndoRedoActions(SWMMVisProjectWindow *pw)
{
    auto *undo = findChild<QAction *>(QStringLiteral("actionUndo"));
    auto *redo = findChild<QAction *>(QStringLiteral("actionRedo"));
    if (!undo || !redo)
        return;

    disconnect(mUndoEnableConn);
    disconnect(mRedoEnableConn);

    MapUndoStack *stack = (pw && pw->canvas()) ? pw->canvas()->undoStack() : nullptr;
    if (!stack) {
        undo->setEnabled(false);
        redo->setEnabled(false);
        return;
    }
    undo->setEnabled(stack->canUndo());
    redo->setEnabled(stack->canRedo());
    mUndoEnableConn = connect(stack, &QUndoStack::canUndoChanged, undo, &QAction::setEnabled);
    mRedoEnableConn = connect(stack, &QUndoStack::canRedoChanged, redo, &QAction::setEnabled);
}
