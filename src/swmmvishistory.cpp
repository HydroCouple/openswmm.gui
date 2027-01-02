/**
 * @file      swmmvishistory.cpp
 * @brief     SWMMVis: the scenario management surfaces of the main window.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The History actions, ribbon bar and menu, the Scenarios, Changes and Change details docks and
 * the status bar's Scenario item (HydroCouple/openswmm.gui#20, design screen 01). They show the
 * history of the active project, which its ScenarioService reads from the saved GeoPackage.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "swmmvis.h"
#include "ui_swmmvis.h"

#include "animation/animationcontroller.h"
#include "history/changesetmodel.h"
#include "history/cleanupmodel.h"
#include "history/combineplanmodel.h"
#include "history/controlactionsmodel.h"
#include "history/engineobjectdescriber.h"
#include "history/exportprojectmodel.h"
#include "history/exportseriesmodel.h"
#include "history/lanecolors.h"
#include "history/patchapplymodel.h"
#include "history/patchseriesmodel.h"
#include "history/revisiongraphmodel.h"
#include "history/savedview.h"
#include "history/scenariolistmodel.h"
#include "history/scenarioservice.h"
#include "history/updateplanmodel.h"
#include "layers/featurelayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "plot/gpkgrunlayer.h"
#include "simulation/simulationrunner.h"
#include "project/modelsnapshot.h"
#include "project/projectserializer.h"
#include "render/labelconfig.h"
#include "simulation/modelcheck.h"
#include "swmmvisprojectwindow.h"
#include "selection/selectionmanager.h"
#include "ui/actionregistry.h"
#include "ui/dialogs/applypatchdialog.h"
#include "ui/dialogs/cleanuphistorydialog.h"
#include "ui/dialogs/combineintodialog.h"
#include "ui/dialogs/commitrevisiondialog.h"
#include "ui/dialogs/comparisonplotdialog.h"
#include "ui/dialogs/exportpatchdialog.h"
#include "ui/dialogs/exportprojectdialog.h"
#include "ui/dialogs/milestonedialog.h"
#include "ui/dialogs/morerunresultsdialog.h"
#include "ui/dialogs/modelcheckdialog.h"
#include "ui/dialogs/newscenariodialog.h"
#include "ui/dialogs/switchscenariodialog.h"
#include "ui/dialogs/updatescenariosdialog.h"
#include "ui/editors/dataobjectdraftsession.h"
#include "ui/panels/changedetailspanel.h"
#include "ui/panels/controlactionspanel.h"
#include "ui/panels/follownotice.h"
#include "ui/panels/plotdock.h"
#include "ui/panels/propertiespanel.h"
#include "ui/panels/resultdeltasbar.h"
#include "ui/panels/scenariochangespanel.h"
#include "ui/panels/scenariocomparebar.h"
#include "ui/panels/scenariospanel.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "ui/toolbars/compacttoolbarcontroller.h"
#include "ui/widgets/cursorwindowslider.h"
#include "ui/widgets/playbackstrip.h"

#include <openswmm/engine/openswmm_scenario.h>

#include <QAction>
#include <QActionGroup>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QPointer>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QSizeGrip>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStorageInfo>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <memory>
#include <utility>

using openswmmvis::history::ScenarioService;

namespace
{

/// Set once the scenario panes were arranged as screen 01 (HydroCouple/openswmm.gui#23).
constexpr char kScenarioDocksArranged[] = "SWMMVis::History/ScenarioDocksArranged";
/// Whether the Scenario Manager workspace is on (screen 22), and the layout it replaced.
constexpr char kScenarioManagerShown[] = "SWMMVis::History/ScenarioManagerShown";
constexpr char kLayoutBeforeScenarioManager[] = "SWMMVis::History/LayoutBeforeScenarioManager";
/// The last choice of "Save the current view with this revision" (G16).
constexpr char kSaveViewWithRevision[] = "SWMMVis::History/SaveViewWithRevision";

/// The Scenario Manager commands, in ribbon order; a null name starts a new menu section.
struct HistoryCommand {
    const char *id;
    const char *name;
    const char *text;
    const char *tip;
};

const HistoryCommand kHistoryCommands[] = {
    {"history.workspace", "actionScenarioManager", QT_TRANSLATE_NOOP("SWMMVis", "Scenario Manager"),
     QT_TRANSLATE_NOOP("SWMMVis", "Show the scenario panes together, or put your layout back")},
    {nullptr, nullptr, nullptr, nullptr},
    {"history.newScenario", "actionNewScenario", QT_TRANSLATE_NOOP("SWMMVis", "New scenario…"),
     QT_TRANSLATE_NOOP("SWMMVis", "Start a scenario from a revision or a run")},
    {"history.switchScenario", "actionSwitchScenario",
     QT_TRANSLATE_NOOP("SWMMVis", "Switch scenario…"),
     QT_TRANSLATE_NOOP("SWMMVis", "Load another scenario into the working copy")},
    {"history.milestone", "actionMilestone", QT_TRANSLATE_NOOP("SWMMVis", "Milestone…"),
     QT_TRANSLATE_NOOP("SWMMVis", "Name a revision, for example the one sent for a permit")},
    {"history.updateFromBaseline", "actionUpdateFromBaseline",
     QT_TRANSLATE_NOOP("SWMMVis", "Update from Baseline…"),
     QT_TRANSLATE_NOOP("SWMMVis", "Bring Baseline's newer revisions into other scenarios")},
    {"history.followBaseline", "actionFollowBaseline",
     QT_TRANSLATE_NOOP("SWMMVis", "Follow Baseline"),
     QT_TRANSLATE_NOOP("SWMMVis", "Update this scenario each time Baseline gets a new revision; a "
                                  "conflict is never resolved on its own")},
    {nullptr, nullptr, nullptr, nullptr},
    {"history.commit", "actionCommitRevision", QT_TRANSLATE_NOOP("SWMMVis", "Commit…"),
     QT_TRANSLATE_NOOP("SWMMVis", "Record the saved working copy as a revision of its scenario")},
    {"history.undoRevision", "actionUndoRevision", QT_TRANSLATE_NOOP("SWMMVis", "Undo revision…"),
     QT_TRANSLATE_NOOP("SWMMVis", "Record a revision that reverses an earlier one")},
    {nullptr, nullptr, nullptr, nullptr},
    {"history.compareWith", "actionCompareWith", QT_TRANSLATE_NOOP("SWMMVis", "Compare with…"),
     QT_TRANSLATE_NOOP("SWMMVis",
                       "Show the changes between two revisions on the map and in a table")},
    {"history.combineInto", "actionCombineInto", QT_TRANSLATE_NOOP("SWMMVis", "Combine into…"),
     QT_TRANSLATE_NOOP("SWMMVis", "Combine one scenario's changes into another")},
    {nullptr, nullptr, nullptr, nullptr},
    {"history.exportPatch", "actionExportPatch", QT_TRANSLATE_NOOP("SWMMVis", "Export patch…"),
     QT_TRANSLATE_NOOP("SWMMVis", "Save the changes between two revisions as a patch file")},
    {"history.applyPatch", "actionApplyPatch", QT_TRANSLATE_NOOP("SWMMVis", "Apply patch…"),
     QT_TRANSLATE_NOOP("SWMMVis", "Apply a patch file to this project")},
    {nullptr, nullptr, nullptr, nullptr},
    {"history.resultDeltas", "actionResultDeltas", QT_TRANSLATE_NOOP("SWMMVis", "Result deltas"),
     QT_TRANSLATE_NOOP("SWMMVis", "Color the map by how results changed from the baseline run")},
    {"history.plotVsBaseline", "actionPlotVsBaseline",
     QT_TRANSLATE_NOOP("SWMMVis", "Plot vs baseline"),
     QT_TRANSLATE_NOOP("SWMMVis", "Plot the selected objects against the baseline run")},
    {"history.controlActions", "actionControlActions",
     QT_TRANSLATE_NOOP("SWMMVis", "Control actions"),
     QT_TRANSLATE_NOOP("SWMMVis", "List what rules and API calls set during a run")},
    {nullptr, nullptr, nullptr, nullptr},
    {"history.cleanUp", "actionCleanUpHistory", QT_TRANSLATE_NOOP("SWMMVis", "Clean up…"),
     QT_TRANSLATE_NOOP("SWMMVis",
                       "Free the space old revisions and runs take in the project file")},
};

/// The scenario Update from Baseline… takes from (C3-38).
const QString &kUpdateSource = openswmmvis::history::kBaselineScenario;

/// "Alt A: upsized trunk": the scenario and its description, as the Scenarios dock shows it.
QString scenarioTitle(const openswmmvis::history::State &state, const QString &scenario)
{
    for (const auto &ref : state.refs)
        if (ref.isScenario() && ref.name == scenario && !ref.description.isEmpty())
            return scenario + QStringLiteral(": ") + ref.description;
    return scenario;
}

/// The map as the Commit dialog describes it before it is saved; empty without a map.
QString currentViewSummary(SWMMVisProjectWindow *pw)
{
    MapCanvas *canvas = pw->canvas();
    if (!canvas || !pw->modelLayer())
        return {};
    const auto &layers = canvas->layers();
    const int count = int(std::count_if(layers.cbegin(), layers.cend(),
                                        [](const auto *layer) { return !layer->isTemporary(); }));
    return openswmmvis::history::viewSummary(
        count, pw->modelLayer()->labelConfig() != OpenSWMM::Render::LabelConfig(),
        canvas->extent().isValid());
}

/// The project settings file a reopen applies.
QString settingsPathOf(const QString &modelPath)
{
    return ProjectSerializer::sidecarPathFor(modelPath);
}

/// Save the window's project settings, as a save does, and read its map view back (G16).
QJsonObject captureView(SWMMVisProjectWindow *pw, QString *error)
{
    const QString path = settingsPathOf(pw->modelLayer()->modelFilePath());
    if (!ProjectSerializer::saveToFile(path, pw, error))
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return {};
    }
    return openswmmvis::history::viewOf(QJsonDocument::fromJson(file.readAll()).object());
}

/// The project settings at @p path (none when it does not exist) with @p view in place of
/// their own view.
bool settingsWithView(const QString &path, const QJsonObject &view, QJsonObject *out,
                      QString *error)
{
    QJsonObject settings;
    QFile in(path);
    if (in.exists()) {
        QJsonParseError parse{};
        if (in.open(QIODevice::ReadOnly))
            settings = QJsonDocument::fromJson(in.readAll(), &parse).object();
        if (!in.isOpen() || parse.error != QJsonParseError::NoError) {
            *error = in.isOpen() ? parse.errorString() : in.errorString();
            return false;
        }
    }
    if (!settings.contains(QStringLiteral("schemaVersion")))
        settings.insert(QStringLiteral("schemaVersion"), ProjectSerializer::kCurrentSchemaVersion);
    *out = openswmmvis::history::withView(settings, view);
    return true;
}

/// Write @p view into the project settings at @p path, which the next open applies.
bool writeViewInto(const QString &path, const QJsonObject &view, QString *error)
{
    QJsonObject settings;
    if (!settingsWithView(path, view, &settings, error))
        return false;
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(QJsonDocument(settings).toJson()) < 0 ||
        !out.commit()) {
        *error = out.errorString();
        return false;
    }
    return true;
}

/// The size of a map layer's file; of every part of a shapefile.
qint64 layerBytes(const QFileInfo &file)
{
    if (file.suffix().compare(QLatin1String("shp"), Qt::CaseInsensitive) != 0)
        return file.isFile() ? file.size() : -1;
    qint64 bytes = 0;
    const auto parts =
        file.dir().entryInfoList({file.completeBaseName() + QStringLiteral(".*")}, QDir::Files);
    for (const QFileInfo &part : parts)
        bytes += part.size();
    return bytes;
}

/// The files the window's map uses that are not in its project file, each once: map layers, 2D
/// results, and the project settings beside it.
QVector<openswmmvis::history::OutsideFile> filesOutside(SWMMVisProjectWindow *pw)
{
    QVector<openswmmvis::history::OutsideFile> files;
    const QString project = pw->modelFilePath();
    QSet<QString> seen{QFileInfo(project).canonicalFilePath()};
    const auto add = [&](const QString &path, const QString &what) {
        // A web service or a layer in memory is no file.
        const QFileInfo file(path);
        const QString id = path.isEmpty() ? QString() : file.canonicalFilePath();
        if (id.isEmpty() || seen.contains(id))
            return;
        seen.insert(id);
        files.push_back({file.absoluteFilePath(), what, layerBytes(file)});
    };
    if (MapCanvas *canvas = pw->canvas()) {
        for (const OpenSWMMVisLayer *layer : canvas->layers()) {
            if (const auto *mesh = qobject_cast<const SWMM2DMeshLayer *>(layer);
                mesh && mesh->isActiveMesh())
                continue; // the model's mesh, which the project file holds
            const auto *drawn = qobject_cast<const FeatureLayer *>(layer);
            QString what = SWMMVis::tr("Map layer");
            switch (layer->layerType()) {
            case OpenSWMMVisLayer::SWMMRasterLayer:
                what = SWMMVis::tr("Raster layer");
                break;
            case OpenSWMMVisLayer::SWMM2DResultsLayer:
                what = SWMMVis::tr("2D results");
                break;
            case OpenSWMMVisLayer::SWMMResultsLayer:
                what = SWMMVis::tr("Results");
                break;
            default:
                break;
            }
            add(drawn ? drawn->gpkgPath() : layer->sourceDescription(), what);
        }
    }
    add(settingsPathOf(project), SWMMVis::tr("Map styles and window layout"));
    return files;
}

} // namespace

struct SWMMVis::PendingFollow {
    QString path; ///< The project's file: a reload opens it in another window.
    openswmmvis::history::UpdateReport report;
    QHash<QString, QString> previousHeads;
};

void SWMMVis::initializeHistory()
{
    mToolBarHistory = new QToolBar(tr("Scenario Manager"), this);
    mToolBarHistory->setObjectName(QStringLiteral("toolBarHistory"));

    auto *menu = new QMenu(tr("S&cenario Manager"), this);
    menu->setObjectName(QStringLiteral("menuHistory"));
    for (const HistoryCommand &c : kHistoryCommands) {
        if (!c.name) {
            menu->addSeparator();
            continue;
        }
        auto *act = new QAction(tr(c.text), this);
        act->setObjectName(QLatin1String(c.name));
        act->setToolTip(tr(c.tip));
        act->setStatusTip(tr(c.tip));
        act->setEnabled(false);
        menu->addAction(act);
    }
    // Where the project's next runs keep their results; saved with the project's settings.
    auto *keep = menu->addMenu(tr("Keep run results in"));
    keep->setObjectName(QStringLiteral("menuKeepRunResults"));
    keep->setToolTipsVisible(true);
    keep->setEnabled(false);
    auto *stores = new QActionGroup(keep);
    const auto addStore = [&](const char *name, const QString &text, const QString &tip) {
        QAction *act = keep->addAction(text);
        act->setObjectName(QLatin1String(name));
        act->setToolTip(tip);
        act->setStatusTip(tip);
        act->setCheckable(true);
        stores->addAction(act);
        return act;
    };
    addStore("actionRunResultsInProject", tr("The project file"),
             tr("Everything in one file; a run can be plotted while it is running"))
        ->setChecked(true);
    QAction *hdf5 = addStore("actionRunResultsInHdf5", tr("HDF5 files beside the project"),
                             tr("Each run gets its own files for its time series and 2D results, "
                                "in a .results folder; the project file stays small"));
    connect(stores, &QActionGroup::triggered, this, [this, hdf5] {
        auto *pw = activeProjectWindow();
        if (!pw || pw->property("hdf5RunResults").toBool() == hdf5->isChecked())
            return;
        pw->setProperty("hdf5RunResults", hdf5->isChecked());
        pw->setHasChanges(true);
    });
    auto *more = menu->addAction(tr("More results to keep…"));
    more->setObjectName(QStringLiteral("actionMoreRunResults"));
    more->setToolTip(tr("Choose more groups of results for the project's next runs"));
    more->setStatusTip(more->toolTip());
    more->setEnabled(false);
    connect(more, &QAction::triggered, this, &SWMMVis::chooseMoreRunResults);
    ui->menubarMain->insertMenu(ui->menuTools->menuAction(), menu);

    // The Scenarios dock sits beside the Object Browser; Layers stays in front.
    mScenariosPanel = new openswmmvis::ui::ScenariosPanel(this);
    mScenariosDock = new QDockWidget(tr("Scenarios"), this);
    mScenariosDock->setObjectName(QStringLiteral("dockWidgetScenarios"));
    mScenariosDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    mScenariosDock->setWidget(mScenariosPanel);
    addDockWidget(Qt::LeftDockWidgetArea, mScenariosDock);
    if (auto *browser = findChild<QDockWidget *>(QStringLiteral("dockWidgetObjectBrowser")))
        tabifyDockWidget(browser, mScenariosDock);
    if (ui->dockWidgetSWMMLayers)
        ui->dockWidgetSWMMLayers->raise();

    const auto trigger = [this](const char *name) {
        if (auto *act = findChild<QAction *>(QLatin1String(name)); act && act->isEnabled())
            act->trigger();
    };
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::commitRequested, this,
            [trigger] { trigger("actionCommitRevision"); });
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::newScenarioRequested, this,
            [trigger] { trigger("actionNewScenario"); });
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::switchRequested, this,
            [this](const QString &name) {
                if (auto *act = findChild<QAction *>(QStringLiteral("actionSwitchScenario"));
                    act && act->isEnabled())
                    switchScenario(name);
            });
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::newScenarioFromRunRequested, this,
            &SWMMVis::newScenarioFromRun);
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::controlActionsRequested, this,
            &SWMMVis::showControlActions);
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::plotResultsRequested, this,
            [this](const QString &runId) { plotRun(runId, {}); });
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::show2DResultsRequested, this,
            [this](const QString &runId, const QString &file) {
                auto *pw = activeProjectWindow();
                ScenarioService *service = pw ? pw->scenarioService() : nullptr;
                if (!service)
                    return;
                maybeLoad2DResults(pw, pw->modelFilePath(), file);
                const openswmmvis::history::Run *run = service->state().run(runId);
                for (OpenSWMMVisLayer *layer : pw->canvas()->layers())
                    if (run && SimulationRunner::sameFilePath(
                                   layer->property("snoopy_h5_path").toString(), file))
                        layer->setName(tr("2D Results (%1)").arg(run->label));
            });
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::compareWithCurrentRunRequested, this,
            [this](const QString &runId) {
                showResultDeltas();
                auto *pw = activeProjectWindow();
                if (auto *bar = pw ? pw->resultDeltasBar() : nullptr)
                    bar->baselineCombo()->setCurrentIndex(bar->baselineCombo()->findData(runId));
            });
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::saveAsGeoPackageRequested, this,
            [this] { ui->actionSaveAs->trigger(); });
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::renameRequested, this,
            &SWMMVis::renameScenario);
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::deleteRequested, this,
            &SWMMVis::deleteScenario);
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::followRequested, this,
            &SWMMVis::setScenarioFollow);
    connect(mScenariosPanel, &openswmmvis::ui::ScenariosPanel::reviewFollowRequested, this,
            [this](const QString &scenario, const QString &source) {
                updateFromBaseline(source, {scenario});
            });
    // An edit made in QGIS or by a script while the user was away shows when they come back.
    connect(qApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state == Qt::ApplicationActive)
                    checkProjectFile();
            });

    // Changes (G7) sits with the Attribute Table at the bottom, Change details (G8) with
    // Properties; both show the active project's compare and start hidden.
    mChangesPanel = new openswmmvis::ui::ScenarioChangesPanel(this);
    mChangesDock = new QDockWidget(tr("Changes"), this);
    mChangesDock->setObjectName(QStringLiteral("dockWidgetChanges"));
    mChangesDock->setWidget(mChangesPanel);
    addDockWidget(Qt::BottomDockWidgetArea, mChangesDock);
    if (auto *table = findChild<QDockWidget *>(QStringLiteral("dockWidgetAttributeTable")))
        tabifyDockWidget(table, mChangesDock);
    mChangesDock->hide();

    // Control actions (G23) sits beside Changes: its columns are too wide for the right side.
    mControlActions = new openswmmvis::history::ControlActionsModel(this);
    mControlActionsPanel = new openswmmvis::ui::ControlActionsPanel(mControlActions, this);
    mControlActionsDock = new QDockWidget(tr("Control actions"), this);
    mControlActionsDock->setObjectName(QStringLiteral("dockWidgetControlActions"));
    mControlActionsDock->setWidget(mControlActionsPanel);
    addDockWidget(Qt::BottomDockWidgetArea, mControlActionsDock);
    tabifyDockWidget(mChangesDock, mControlActionsDock);
    mControlActionsDock->hide();
    // The toggle action, not the visibility: a tab behind another one is still open.
    connect(mControlActionsDock->toggleViewAction(), &QAction::toggled, this, [this] {
        refreshControlActions();
        updateControlActionTicks();
    });
    connect(mControlActions, &QAbstractItemModel::modelReset, this,
            &SWMMVis::updateControlActionTicks);
    connect(mAnimationController, &AnimationController::totalPeriodsChanged, this,
            &SWMMVis::updateControlActionTicks);
    connect(mControlActionsPanel, &openswmmvis::ui::ControlActionsPanel::actionPicked, this,
            &SWMMVis::showControlAction);

    mChangeDetailsPanel = new openswmmvis::ui::ChangeDetailsPanel(this);
    mChangeDetailsDock = new QDockWidget(tr("Change details"), this);
    mChangeDetailsDock->setObjectName(QStringLiteral("dockWidgetChangeDetails"));
    mChangeDetailsDock->setWidget(mChangeDetailsPanel);
    addDockWidget(Qt::RightDockWidgetArea, mChangeDetailsDock);
    if (mPropertiesPanel)
        tabifyDockWidget(mPropertiesPanel, mChangeDetailsDock);
    mChangeDetailsDock->hide();
    // While the Scenario Manager is on, the side panes keep the full height: the window state does
    // not hold the corners. A layout arranged before the toggle existed counts as on.
    if (auto *manager = findChild<QAction *>(QStringLiteral("actionScenarioManager"))) {
        manager->setProperty("historyWired", true);
        manager->setCheckable(true);
        manager->setChecked(mSettings
                                .value(QLatin1String(kScenarioManagerShown),
                                       mSettings.value(QLatin1String(kScenarioDocksArranged)))
                                .toBool());
        if (manager->isChecked()) {
            setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
            setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
        }
        connect(manager, &QAction::toggled, this, &SWMMVis::setScenarioManagerShown);
    }

    connect(mChangesPanel, &openswmmvis::ui::ScenarioChangesPanel::objectActivated, this, [this] {
        if (mChangeDetailsDock) {
            mChangeDetailsDock->show();
            mChangeDetailsDock->raise();
        }
    });
    connect(mChangeDetailsPanel, &openswmmvis::ui::ChangeDetailsPanel::zoomRequested, this,
            [this](const QRectF &extent) {
                if (auto *pw = activeProjectWindow(); pw && !pw->isClosing())
                    pw->zoomToModelRect(extent);
            });
    connect(mChangeDetailsPanel, &openswmmvis::ui::ChangeDetailsPanel::revertRequested, this,
            &SWMMVis::revertChange);

    if (auto *create = findChild<QAction *>(QStringLiteral("actionNewScenario"))) {
        create->setProperty("historyWired", true);
        // Without a run: from the working copy (HydroCouple/openswmm.gui#23).
        connect(create, &QAction::triggered, this, [this] { newScenarioFromRun({}); });
    }
    if (auto *commit = findChild<QAction *>(QStringLiteral("actionCommitRevision"))) {
        commit->setProperty("historyWired", true);
        connect(commit, &QAction::triggered, this, &SWMMVis::commitRevision);
    }
    if (auto *milestone = findChild<QAction *>(QStringLiteral("actionMilestone"))) {
        milestone->setProperty("historyWired", true);
        connect(milestone, &QAction::triggered, this, &SWMMVis::createMilestone);
    }
    if (auto *sw = findChild<QAction *>(QStringLiteral("actionSwitchScenario"))) {
        sw->setProperty("historyWired", true);
        connect(sw, &QAction::triggered, this, [this] { switchScenario(); });
    }
    if (auto *undo = findChild<QAction *>(QStringLiteral("actionUndoRevision"))) {
        undo->setProperty("historyWired", true);
        connect(undo, &QAction::triggered, this, &SWMMVis::undoRevision);
    }
    if (auto *compare = findChild<QAction *>(QStringLiteral("actionCompareWith"))) {
        compare->setProperty("historyWired", true);
        connect(compare, &QAction::triggered, this, &SWMMVis::compareWith);
    }
    if (auto *apply = findChild<QAction *>(QStringLiteral("actionApplyPatch"))) {
        apply->setProperty("historyWired", true);
        connect(apply, &QAction::triggered, this, &SWMMVis::applyPatch);
    }
    if (auto *exportPatch = findChild<QAction *>(QStringLiteral("actionExportPatch"))) {
        exportPatch->setProperty("historyWired", true);
        connect(exportPatch, &QAction::triggered, this, &SWMMVis::exportPatch);
    }
    if (auto *update = findChild<QAction *>(QStringLiteral("actionUpdateFromBaseline"))) {
        update->setProperty("historyWired", true);
        connect(update, &QAction::triggered, this, [this] { updateFromBaseline(); });
    }
    if (auto *follow = findChild<QAction *>(QStringLiteral("actionFollowBaseline"))) {
        follow->setProperty("historyWired", true);
        follow->setCheckable(true);
        // triggered: updateHistoryStatus() also checks it, to show the current scenario's setting.
        connect(follow, &QAction::triggered, this, [this](bool on) {
            if (ScenarioService *service = activeScenarioService())
                setScenarioFollow(service->state().status.scenario, on ? kUpdateSource : QString());
        });
    }
    if (auto *combine = findChild<QAction *>(QStringLiteral("actionCombineInto"))) {
        combine->setProperty("historyWired", true);
        connect(combine, &QAction::triggered, this, &SWMMVis::combineInto);
    }
    if (auto *deltas = findChild<QAction *>(QStringLiteral("actionResultDeltas"))) {
        deltas->setProperty("historyWired", true);
        connect(deltas, &QAction::triggered, this, &SWMMVis::showResultDeltas);
    }
    if (auto *plot = findChild<QAction *>(QStringLiteral("actionPlotVsBaseline"))) {
        plot->setProperty("historyWired", true);
        connect(plot, &QAction::triggered, this, &SWMMVis::plotVsBaseline);
    }
    if (auto *control = findChild<QAction *>(QStringLiteral("actionControlActions"))) {
        control->setProperty("historyWired", true);
        connect(control, &QAction::triggered, this, [this] { showControlActions(); });
    }
    if (auto *clean = findChild<QAction *>(QStringLiteral("actionCleanUpHistory"))) {
        clean->setProperty("historyWired", true);
        connect(clean, &QAction::triggered, this, &SWMMVis::cleanUpHistory);
    }
    connect(ui->actionExportProject, &QAction::triggered, this, &SWMMVis::exportProject);

    updateHistoryStatus();
}

void SWMMVis::commitRevision()
{
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing())
        return;
    // History records the saved file, so the edits are saved first (plan C4). Save says why
    // when it does not save.
    if (pw->hasChanges()) {
        onSaveProject();
        if (pw->hasChanges())
            return;
    }
    // The journal is read after the refresh the save queued, so the dialog shows the saved state.
    const QPointer<SWMMVisProjectWindow> owner(pw);
    service->journalEntries(
        [this, owner](const openswmmvis::history::Result &,
                      const QVector<openswmmvis::history::JournalEntry> &journal) {
            if (owner && !owner->isClosing())
                openCommitDialog(owner, openswmmvis::history::draftEdits(journal));
        });
}

void SWMMVis::openCommitDialog(SWMMVisProjectWindow *pw, const QStringList &edits)
{
    using namespace openswmmvis::history;
    ScenarioService *service = pw->scenarioService();
    const State &state = service->state();
    if (!state.ok())
        return; // the service reported the read failure
    const Status &status = state.status;
    const QString base = state.revisionLabel(status.baseRevisionId);
    if (!status.dirty && !base.isEmpty()) {
        statusBar()->showMessage(tr("Nothing to commit: the project matches %1.").arg(base), 8000);
        return;
    }

    const QPointer<SWMMModelLayer> layer(pw->modelLayer());
    const auto engine = [layer]() -> SWMM_Engine { return layer ? layer->engine() : nullptr; };
    ChangeSetModel changes;
    changes.setDescriber(engineObjectDescriber(engine));
    changes.setFlowUnits(engineFlowUnits(engine()));
    changes.setMapUnits(engineMapUnits(engine()));
    changes.setChanges(state.changes, {}, {}, state.patch);

    using openswmmvis::ui::CommitRevisionDialog;
    auto *dialog = new CommitRevisionDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // Revisions are numbered by age; the new one is the newest.
    dialog->setTarget(scenarioTitle(state, status.scenario),
                      tr("R%1").arg(state.revisions.size() + 1), base);
    dialog->setChanges(changes.objectChanges());
    dialog->setDraft(edits);
    dialog->setActor(service->actor());
    const QString viewHint = currentViewSummary(pw);
    dialog->setViewSummary(viewHint);
    dialog->setSaveView(mSettings.value(QLatin1String(kSaveViewWithRevision)).toBool());

    // The model check runs on a copy, as Check Model does; it informs and does not block.
    QString error;
    const QString snapshot = openswmmvis::project::writeModelSnapshot(
        pw, QStringLiteral("check"), QStringLiteral("check"), &error);
    if (!snapshot.isEmpty()) {
        using openswmmvis::simulation::ModelCheckIssue;
        using openswmmvis::simulation::ModelCheckResult;
        auto *watcher = new QFutureWatcher<ModelCheckResult>(dialog);
        connect(watcher, &QFutureWatcher<ModelCheckResult>::finished, dialog, [dialog, watcher] {
            const ModelCheckResult result = watcher->result();
            int errors = 0, warnings = 0;
            for (const ModelCheckIssue &issue : result.issues)
                ++(issue.severity == ModelCheckIssue::Severity::Error ? errors : warnings);
            dialog->setModelCheck(errors, warnings,
                                  result.issues.isEmpty() ? QString()
                                                          : result.issues.first().message);
        });
        watcher->setFuture(QtConcurrent::run([snapshot] {
            ModelCheckResult result = openswmmvis::simulation::checkModelFile(snapshot);
            openswmmvis::ui::removeModelCheckSnapshot(snapshot);
            return result;
        }));
    }

    const QPointer<SWMMVisProjectWindow> owner(pw);
    connect(dialog, &QDialog::accepted, this, [this, owner, dialog, viewHint] {
        if (!owner)
            return;
        const QString milestone = dialog->milestoneName();
        const bool runAfter = dialog->runAfterCommit();
        // The view is read now, as the map is; it is kept once the revision exists.
        QJsonObject view;
        if (!viewHint.isEmpty())
            mSettings.setValue(QLatin1String(kSaveViewWithRevision), dialog->saveView());
        if (dialog->saveView()) {
            QString error;
            view = captureView(owner, &error);
            if (view.isEmpty())
                statusBar()->showMessage(tr("The view was not saved: %1").arg(error), 15000);
        }
        const QPointer<ScenarioService> service(owner->scenarioService());
        service->commit(
            dialog->message(), [this, owner, service, milestone, runAfter, view](const Result &r) {
                if (!r.ok() || !service)
                    return; // the service reported the failure
                if (r.code == SWMM_SCN_NOTHING_TO_COMMIT) {
                    statusBar()->showMessage(tr("Nothing to commit."), 8000);
                    return;
                }
                statusBar()->showMessage(tr("Committed the working copy."), 8000);
                if (!view.isEmpty())
                    service->attach(
                        r.value, openswmmvis::history::kViewKind,
                        QString::fromUtf8(QJsonDocument(view).toJson(QJsonDocument::Compact)));
                if (!milestone.isEmpty())
                    service->tagMilestone(milestone, r.value, {});
                if (runAfter && owner && owner == activeProjectWindow())
                    if (auto *run = findChild<QAction *>(QStringLiteral("actionExecute")))
                        run->trigger();
            });
    });
    dialog->open();
}

ScenarioService *SWMMVis::activeScenarioService() const
{
    return mBoundScenarioService.data();
}

void SWMMVis::bindHistory(SWMMVisProjectWindow *pw)
{
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (mBoundScenarioService != service) {
        if (mBoundScenarioService)
            disconnect(mBoundScenarioService, nullptr, this, nullptr);
        mBoundScenarioService = service;
        if (service) {
            connect(service, &ScenarioService::stateChanged, this, &SWMMVis::updateHistoryStatus);
            connect(service, &ScenarioService::operationFailed, this,
                    [this](const QString &operation, const QString &message) {
                        statusBar()->showMessage(tr("%1 failed: %2").arg(operation, message),
                                                 10000);
                    });
            connect(service, &ScenarioService::followed, this,
                    [this, service](const openswmmvis::history::UpdateReport &report,
                                    const QHash<QString, QString> &heads) {
                        mPendingFollow = std::make_shared<PendingFollow>(
                            PendingFollow{service->projectPath(), report, heads});
                    });
            connect(service, &ScenarioService::changedOutside, this, [this, service] {
                const int n = service->changedOutsideCount();
                statusBar()->showMessage(
                    (n == 1 ? tr("The project was changed outside SWMMVis (1 object).")
                            : tr("The project was changed outside SWMMVis (%1 objects).").arg(n)) +
                        QLatin1Char(' ') +
                        tr("Reload loads the changes; saving here writes over them."),
                    30000);
            });
        }
        checkProjectFile();
    }
    if (mScenariosPanel)
        mScenariosPanel->setService(service);
    if (mChangesPanel)
        mChangesPanel->setModel(service ? service->changes() : nullptr);
    if (mChangeDetailsPanel)
        mChangeDetailsPanel->setService(service);
    updateHistoryStatus();
}

void SWMMVis::checkProjectFile()
{
    // A run writes its results into the project: its end refreshes the history.
    if (ScenarioService *service = activeScenarioService(); service && mActiveRunners.isEmpty())
        service->checkFile();
}

void SWMMVis::reloadChangedProject()
{
    auto *pw = activeProjectWindow();
    if (!pw || pw->isClosing() ||
        !openswmmvis::ui::resolveUnappliedChanges(pw->modelLayer(),
                                                  openswmmvis::ui::UnappliedAction::Close, this))
        return;
    if (!pw->hasChanges()) {
        reloadProjectWindow(pw);
        return;
    }
    // Closing offers to save, which would write over the changes to load.
    auto *ask = new QMessageBox(QMessageBox::Warning, tr("Reload the project?"),
                                tr("This project has edits that are not saved. Reloading discards "
                                   "them and loads the changes made outside SWMMVis."),
                                QMessageBox::Cancel, this);
    ask->setObjectName(QStringLiteral("reloadChangedProject"));
    ask->setAttribute(Qt::WA_DeleteOnClose);
    auto *reload = ask->addButton(tr("&Discard edits and reload"), QMessageBox::DestructiveRole);
    reload->setObjectName(QStringLiteral("reloadDiscard"));
    ask->setDefaultButton(QMessageBox::Cancel);
    const QPointer<SWMMVisProjectWindow> owner(pw);
    connect(reload, &QAbstractButton::clicked, this, [this, owner] {
        if (!owner || owner->isClosing())
            return;
        owner->setHasChanges(false);
        reloadProjectWindow(owner);
    });
    ask->open();
}

void SWMMVis::renameScenario(const QString &name)
{
    const QPointer<ScenarioService> service(activeScenarioService());
    if (!service || !service->state().scenario(name))
        return;
    auto *ask = new QInputDialog(this);
    ask->setObjectName(QStringLiteral("renameScenarioDialog"));
    ask->setAttribute(Qt::WA_DeleteOnClose);
    ask->setWindowTitle(tr("Rename scenario"));
    ask->setLabelText(tr("New name for %1:").arg(name));
    ask->setTextValue(name);
    ask->setOkButtonText(tr("Rename"));
    connect(ask, &QInputDialog::textValueSelected, this, [this, service, name](const QString &t) {
        const QString newName = t.trimmed();
        if (!service || newName.isEmpty() || newName == name)
            return;
        service->renameScenario(
            name, newName, [this, name, newName](const openswmmvis::history::Result &r) {
                if (r.ok()) // else the service reported the failure
                    statusBar()->showMessage(tr("Renamed %1 to %2.").arg(name, newName), 8000);
            });
    });
    ask->open();
}

void SWMMVis::deleteScenario(const QString &name)
{
    const QPointer<ScenarioService> service(activeScenarioService());
    if (!service || !service->state().scenario(name))
        return;
    const openswmmvis::history::State &state = service->state();
    QStringList text;
    if (const int n = state.ownRevisions(name))
        text << (n == 1 ? tr("The revision that only it holds will leave the Revisions list, and "
                             "Clean up can then free it.")
                        : tr("The %1 revisions that only it holds will leave the Revisions list, "
                             "and Clean up can then free them.")
                              .arg(n))
             << (n == 1 ? tr("To keep it, put a Milestone on its last revision first.")
                        : tr("To keep them, put a Milestone on its last revision first."));
    text << tr("Its runs stay.");
    QStringList followers;
    for (const auto &ref : state.refs)
        if (ref.follows == name)
            followers << ref.name;
    if (!followers.isEmpty())
        text << tr("These follow it, and will follow no scenario: %1.")
                    .arg(followers.join(QStringLiteral(", ")));
    auto *ask = new QMessageBox(QMessageBox::Warning, tr("Delete scenario"),
                                tr("Delete %1?").arg(name), QMessageBox::Cancel, this);
    ask->setObjectName(QStringLiteral("deleteScenarioDialog"));
    ask->setAttribute(Qt::WA_DeleteOnClose);
    ask->setInformativeText(text.join(QStringLiteral("\n\n")));
    QPushButton *remove = ask->addButton(tr("&Delete"), QMessageBox::DestructiveRole);
    ask->setDefaultButton(QMessageBox::Cancel);
    connect(remove, &QAbstractButton::clicked, this, [this, service, name] {
        if (!service)
            return;
        service->deleteScenario(name, [this, name](const openswmmvis::history::Result &r) {
            if (r.ok()) // else the service reported the failure
                statusBar()->showMessage(tr("Deleted %1.").arg(name), 8000);
        });
    });
    ask->open();
}

void SWMMVis::setScenarioFollow(const QString &scenario, const QString &source)
{
    ScenarioService *service = activeScenarioService();
    if (!service || scenario.isEmpty())
        return;
    service->setFollow(
        scenario, source, [this, scenario, source](const openswmmvis::history::Result &r) {
            if (!r.ok()) {
                updateHistoryStatus(); // the button shows the setting again
                return;                // the service reported the failure
            }
            statusBar()->showMessage(
                source.isEmpty()
                    ? tr("%1 follows no scenario.").arg(scenario)
                    : tr("%1 follows %2 from its next revision on.").arg(scenario, source),
                8000);
        });
}

void SWMMVis::showPendingFollow()
{
    using namespace openswmmvis::history;
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!mPendingFollow || !service || pw->isClosing() ||
        mPendingFollow->report.scenarios.isEmpty() ||
        service->projectPath() != mPendingFollow->path)
        return;
    // Wait for a state read after the follow: the followed scenario has its new head there.
    const State &state = service->state();
    const ScenarioRef *first = state.scenario(mPendingFollow->report.scenarios.first().name);
    const ScenarioRef *source = first ? state.scenario(first->follows) : nullptr;
    if (!source || source->revisionId == mPendingFollow->previousHeads.value(source->name))
        return;
    const auto follow = std::exchange(mPendingFollow, nullptr);
    const QPointer<SWMMModelLayer> layer(pw->modelLayer());
    const auto engine = [layer]() -> SWMM_Engine { return layer ? layer->engine() : nullptr; };
    UpdatePlanModel plan;
    plan.setSource(state, source->name, engineObjectDescriber(engine), engineFlowUnits(engine()));
    plan.setReport(follow->report);
    openswmmvis::ui::FollowNotice *notice = pw->followNotice();
    notice->setFollow(plan, follow->previousHeads);
    disconnect(notice, nullptr, this, nullptr);
    connect(notice, &openswmmvis::ui::FollowNotice::reviewRequested, this,
            [this](const QStringList &scenarios, const QString &from) {
                updateFromBaseline(from, scenarios);
            });
    const QString path = follow->path;
    connect(notice, &openswmmvis::ui::FollowNotice::undoRequested, this,
            [this, path](const QString &batch, const QStringList &moved) {
                undoScenarioUpdate(path, batch, moved);
            });
    pw->showFollowNotice();
}

void SWMMVis::compareWith()
{
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing())
        return;
    // The bar picks what to compare; it opens on the working copy against its base.
    pw->showCompareBar();
    if (auto *bar = pw->compareBar())
        if (auto *target = bar->targetCombo())
            target->setFocus(Qt::ShortcutFocusReason);
    if (mChangesDock) {
        mChangesDock->show();
        mChangesDock->raise();
    }
}

void SWMMVis::showResultDeltas()
{
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing())
        return;
    pw->showResultDeltas();
    if (auto *bar = pw->resultDeltasBar())
        if (auto *quantity = bar->quantityCombo())
            quantity->setFocus(Qt::ShortcutFocusReason);
}

void SWMMVis::plotVsBaseline()
{
    ScenarioService *service = activeScenarioService();
    if (!service || !service->isAvailable())
        return;
    const QString compared = service->latestRun();
    const QString baseline = service->baselineFor(compared);
    if (compared.isEmpty()) {
        statusBar()->showMessage(tr("No runs kept in this project yet: run the model first."),
                                 8000);
        return;
    }
    if (baseline.isEmpty()) {
        statusBar()->showMessage(
            tr("No earlier run on this line to compare with: open Result deltas to choose one."),
            8000);
        return;
    }
    plotRun(compared, baseline);
}

void SWMMVis::plotRun(const QString &runId, const QString &baseline)
{
    using openswmmvis::plot::ObjectRef;
    using PA = openswmmvis::plot::PlotAttribute;
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing())
        return;
    const openswmmvis::history::State &state = service->state();
    // Each selected object's usual series: a node's depth, a link's flow, a subcatchment's
    // runoff, in each run.
    QVector<QPair<ObjectRef, PA>> series;
    for (const SWMMObjectRef &ref : pw->selectionManager()->selection()) {
        switch (ref.objectType) {
        case SWMMObjectRef::Node:
            series.push_back({ObjectRef::forNode(ref.name), PA::NodeDepth});
            break;
        case SWMMObjectRef::Link:
            series.push_back({ObjectRef::forLink(ref.name), PA::LinkFlow});
            break;
        case SWMMObjectRef::Subcatchment:
            series.push_back({ObjectRef::forSubcatch(ref.name), PA::SubcatchRunoff});
            break;
        default:
            break;
        }
    }
    if (series.isEmpty()) {
        statusBar()->showMessage(tr("Select nodes, links or subcatchments to plot."), 8000);
        return;
    }
    std::sort(series.begin(), series.end(), [](const auto &a, const auto &b) {
        return std::pair(int(a.first.kind), a.first.name) <
               std::pair(int(b.first.kind), b.first.name);
    });
    const auto source = [&](const QString &run) {
        const openswmmvis::history::Run *r = state.run(run);
        return std::make_shared<openswmmvis::plot::GpkgRunLayer>(service->projectPath(), run,
                                                                 r ? r->label : run);
    };
    auto *dlg = ensureComparisonPlotDialog();
    const int baselineIndex =
        baseline.isEmpty() ? -1 : dlg->ensureRunSource(source(baseline), true);
    const int runIndex = dlg->ensureRunSource(source(runId));
    for (const auto &[object, attribute] : series) {
        if (baselineIndex >= 0)
            dlg->addSeries(baselineIndex, object, attribute);
        dlg->addSeries(runIndex, object, attribute);
    }
    mTimeSeriesDock->reveal(dlg);
}

void SWMMVis::showControlActions(const QString &runId)
{
    ScenarioService *service = activeScenarioService();
    if (!service || !service->isAvailable() || !mControlActionsDock)
        return;
    mControlActionsRun = runId;
    mControlActionsDock->show();
    mControlActionsDock->raise();
    refreshControlActions();
}

void SWMMVis::refreshControlActions()
{
    if (!mControlActionsDock || !mControlActionsDock->toggleViewAction()->isChecked())
        return;
    ScenarioService *service = activeScenarioService();
    const bool available = service && service->isAvailable();
    const openswmmvis::history::Run *run = nullptr;
    if (available) {
        // A run chosen in another project, or deleted since, gives way to the newest one.
        run = service->state().run(mControlActionsRun);
        if (!run)
            run = service->state().run(service->latestRun());
    }
    // A run read while it was still going is read again once it has finished.
    const QString wanted =
        run ? QStringList{service->projectPath(), run->id, run->finishedAt.toString(Qt::ISODate)}
                  .join(QLatin1Char('\n'))
            : QString();
    if (!run) {
        mControlActionsShown.clear();
        mControlActions->clear();
        mControlActionsPanel->setMessage(
            available ? tr("No run of this scenario is kept in the project yet: run the model, "
                           "then see here what its controls did.")
                      : tr("Open a project with history to see what a run's controls did."));
        return;
    }
    if (wanted == mControlActionsShown)
        return;
    mControlActionsShown = wanted;
    const QPointer<ScenarioService> from(service);
    service->readControlRecord(
        run->id, [this, from, wanted, id = run->id](const openswmmvis::history::Result &r,
                                                    const openswmmvis::history::ControlRecord &c) {
            if (!from || wanted != mControlActionsShown)
                return; // another run was asked for meanwhile
            if (r.ok()) {
                mControlActions->setRecord(from->state(), id, c);
                mControlActionsPanel->setMessage({});
            } else {
                mControlActions->clear();
                mControlActionsPanel->setMessage(
                    tr("The run's control actions could not be read: %1").arg(r.error));
            }
        });
}

void SWMMVis::updateControlActionTicks()
{
    if (!mAnimationSlider || !mLabelAnimationMarks)
        return;
    QVector<qreal> marks;
    const QDateTime start = mAnimationController->driverStartTime();
    const QDateTime end = mAnimationController->driverEndTime();
    const qint64 span = start.isValid() && end.isValid() ? start.msecsTo(end) : 0;
    if (span > 0 && mControlActionsDock && mControlActionsDock->toggleViewAction()->isChecked())
        for (const QDateTime &at : mControlActions->times())
            if (const qint64 ms = start.msecsTo(at); ms >= 0 && ms <= span)
                marks << qreal(ms) / qreal(span);
    mAnimationSlider->setMarks(marks);
    // A toolbar shows and hides a widget through its action.
    for (QAction *a : mPlaybackStrip->actions())
        if (mPlaybackStrip->widgetForAction(a) == mLabelAnimationMarks)
            a->setVisible(!marks.isEmpty());
}

void SWMMVis::showControlAction(const QString &link, const QDateTime &at, const QString &change)
{
    auto *pw = activeProjectWindow();
    if (!pw || pw->isClosing())
        return;
    QStringList missed;
    if (!pw->showControlAction(link, change))
        missed << tr("%1 is not in the model on the map.").arg(link);
    const QDateTime start = mAnimationController->driverStartTime();
    const QDateTime end = mAnimationController->driverEndTime();
    if (!start.isValid() || !end.isValid() || start >= end)
        missed << tr("No results are on the map to move through.");
    else if (at < start || at > end)
        missed << tr("The results on the map do not cover %1.")
                      .arg(at.toString(QStringLiteral("MM/dd/yyyy hh:mm:ss")));
    else {
        mAnimationController->pause();
        mAnimationController->seekToTime(at);
    }
    statusBar()->showMessage(missed.join(QLatin1Char(' ')), 8000); // empty: clears the last one
}

void SWMMVis::revertChange(const QString &kind, const QString &id)
{
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing() || !service->comparesWorkingCopy() ||
        !prepareWorkingCopyReplacement(pw))
        return;
    const QPointer<SWMMVisProjectWindow> owner(pw);
    service->revertObject(kind, id, [this, owner, id](const openswmmvis::history::Result &r) {
        if (!r.ok() || !owner)
            return; // the service reported the failure
        statusBar()->showMessage(tr("Put %1 back as the base revision has it.").arg(id), 8000);
        reloadProjectWindow(owner);
    });
}

void SWMMVis::arrangeScenarioDocksOnce()
{
    if (!mScenariosDock || !mChangesDock || !mChangeDetailsDock ||
        mSettings.value(QLatin1String(kScenarioDocksArranged)).toBool())
        return;
    mSettings.setValue(QLatin1String(kScenarioDocksArranged), true);
    if (auto *manager = findChild<QAction *>(QStringLiteral("actionScenarioManager")))
        manager->setChecked(true);
}

void SWMMVis::setScenarioManagerShown(bool shown)
{
    mSettings.setValue(QLatin1String(kScenarioManagerShown), shown);
    // Changes comes after Control actions, to be the tab in front.
    const QList<QDockWidget *> panes = {mScenariosDock, mControlActionsDock, mChangesDock,
                                        mChangeDetailsDock};
    if (!shown) {
        setCorner(Qt::BottomLeftCorner, Qt::BottomDockWidgetArea);
        setCorner(Qt::BottomRightCorner, Qt::BottomDockWidgetArea);
        restoreState(mSettings.value(QLatin1String(kLayoutBeforeScenarioManager)).toByteArray(),
                     kWindowStateVersion);
        // The state also holds the ribbon rows and the playback strip, which follow the project.
        if (mCompactToolbar)
            mCompactToolbar->restoreLayout();
        if (mPlaybackStrip)
            mPlaybackStrip->refresh();
        for (QDockWidget *dock : panes)
            dock->hide();
        return;
    }
    mSettings.setValue(QLatin1String(kLayoutBeforeScenarioManager), saveState(kWindowStateVersion));
    // Scenarios down the left, Change details down the right in a tab beside Properties, Changes
    // and Control actions under the map; another pane on the right would halve Change details, so
    // it is hidden.
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    for (QDockWidget *dock : findChildren<QDockWidget *>())
        if (dock->isVisible() && dockWidgetArea(dock) == Qt::RightDockWidgetArea &&
            dock != mChangeDetailsDock && dock != mPropertiesPanel)
            dock->hide();
    for (QDockWidget *dock : panes) {
        dock->show();
        dock->raise();
    }
    resizeDocks({mScenariosDock, mChangeDetailsDock}, {320, 320}, Qt::Horizontal);
    resizeDocks({mChangesDock}, {290}, Qt::Vertical);
}

void SWMMVis::updateHistoryStatus()
{
    ScenarioService *service = activeScenarioService();
    const bool available = service && service->isAvailable();
    if (available && !service->state().revisions.isEmpty())
        arrangeScenarioDocksOnce();
    showPendingFollow();
    refreshControlActions();
    const QString text = available ? service->statusText() : QString();
    if (mScenarioStatusLabel) {
        mScenarioStatusLabel->setText(text);
        mScenarioStatusLabel->setToolTip(
            available && service->isChangedOutside()
                ? tr("Something else changed the project's file while it was open here. Reload "
                     "loads the changes; saving here writes over them.")
                : QString());
        if (!mScenarioReload) {
            // Right after the label: its place among the status bar's widgets, which are its
            // children in the order they were added (the size grip is not one of them).
            int place = 0;
            for (QWidget *w :
                 statusBar()->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
                place += qobject_cast<QSizeGrip *>(w) ? 0 : 1;
                if (w == mScenarioStatusLabel)
                    break;
            }
            mScenarioReload = new QToolButton(this);
            mScenarioReload->setText(tr("Reload"));
            mScenarioReload->setObjectName(QStringLiteral("statusBarScenarioReload"));
            mScenarioReload->setAccessibleName(tr("Reload the project"));
            mScenarioReload->setToolTip(
                tr("Open the project again with the changes made outside SWMMVis"));
            statusBar()->insertPermanentWidget(place, mScenarioReload);
            connect(mScenarioReload, &QToolButton::clicked, this, &SWMMVis::reloadChangedProject);
        }
        mScenarioReload->setVisible(available && service->isChangedOutside());
        for (QWidget *w : {static_cast<QWidget *>(mScenarioStatusCaption),
                           static_cast<QWidget *>(mScenarioStatusLabel),
                           static_cast<QWidget *>(mScenarioStatusSeparator)})
            if (w)
                w->setVisible(!text.isEmpty());
    }

    // A command is enabled once a slice has wired it (property "historyWired") and the project
    // has history; a disabled command says why.
    auto *registry = openswmmvis::ui::ActionRegistry::instance();
    const QString reason = !service ? tr("Open a project first.")
                                    : (available ? QString() : service->unavailableReason());
    for (const HistoryCommand &c : kHistoryCommands) {
        if (!c.name)
            continue;
        auto *act = findChild<QAction *>(QLatin1String(c.name));
        if (!act)
            continue;
        const bool wired = act->property("historyWired").toBool();
        QString why = reason;
        if (why.isEmpty() && qstrcmp(c.name, "actionNewScenario") == 0 &&
            service->state().status.baseRevisionId.isEmpty())
            why = tr("Commit a first revision: a scenario starts from one.");
        else if (why.isEmpty() && qstrcmp(c.name, "actionUpdateFromBaseline") == 0) {
            const auto &refs = service->state().refs;
            const auto scenario = [](const openswmmvis::history::ScenarioRef &r) {
                return r.isScenario();
            };
            if (std::none_of(refs.cbegin(), refs.cend(), [](const auto &r) {
                    return r.isScenario() && r.name == kUpdateSource;
                }))
                why = tr("Needs a scenario named %1: the others are updated from it.")
                          .arg(kUpdateSource);
            else if (std::count_if(refs.cbegin(), refs.cend(), scenario) < 2)
                why = tr("Needs another scenario to update from %1.").arg(kUpdateSource);
        } else if (qstrcmp(c.name, "actionFollowBaseline") == 0) {
            const openswmmvis::history::State *state = available ? &service->state() : nullptr;
            const auto *ref = state ? state->scenario(state->status.scenario) : nullptr;
            act->setChecked(ref && ref->follows == kUpdateSource);
            if (!why.isEmpty()) {
                // No project with history.
            } else if (!state->scenario(kUpdateSource))
                why = tr("Needs a scenario named %1 to follow.").arg(kUpdateSource);
            else if (!ref)
                why = tr("Needs a current scenario: switch to one.");
            else if (ref->name == kUpdateSource)
                why = tr("%1 is the scenario the others follow.").arg(kUpdateSource);
        } else if (why.isEmpty() && qstrcmp(c.name, "actionCombineInto") == 0) {
            const auto &refs = service->state().refs;
            if (std::count_if(refs.cbegin(), refs.cend(),
                              [](const auto &r) { return r.isScenario(); }) < 2)
                why = tr("Needs two scenarios: one is combined into the other.");
        } else if (why.isEmpty() && qstrcmp(c.name, "actionControlActions") == 0) {
            if (service->state().runs.isEmpty())
                why = tr("No runs kept in this project yet: run the model first.");
        } else if (!wired && why.isEmpty())
            why = tr("Not available yet.");
        // The panes can be closed whatever the project.
        if (qstrcmp(c.name, "actionScenarioManager") == 0 && act->isChecked())
            why.clear();
        act->setEnabled(why.isEmpty());
        registry->setDisabledReason(QLatin1String(c.id), why);
    }
    if (auto *keep = findChild<QMenu *>(QStringLiteral("menuKeepRunResults"))) {
        const auto *pw = activeProjectWindow();
        keep->setEnabled(available);
        const bool hdf5 = pw && pw->property("hdf5RunResults").toBool();
        findChild<QAction *>(hdf5 ? QStringLiteral("actionRunResultsInHdf5")
                                  : QStringLiteral("actionRunResultsInProject"))
            ->setChecked(true);
    }
    // Any model's results can hold more: a project without history keeps them in its .out.
    if (auto *more = findChild<QAction *>(QStringLiteral("actionMoreRunResults"))) {
        const auto *pw = activeProjectWindow();
        more->setEnabled(pw && pw->modelLayer() && pw->modelLayer()->engine());
    }
    ui->actionExportProject->setEnabled(available);
    registry->setDisabledReason(QStringLiteral("file.exportProject"), reason);
}

void SWMMVis::chooseMoreRunResults()
{
    auto *pw = activeProjectWindow();
    const SWMM_Engine engine = pw && pw->modelLayer() ? pw->modelLayer()->engine() : nullptr;
    if (!engine)
        return;
    const QStringList before = pw->property("moreRunResults").toStringList();
    auto *dialog = new openswmmvis::ui::MoreRunResultsDialog(
        openswmmvis::simulation::runResultGroups(engine),
        openswmmvis::simulation::runReportSteps(engine), before, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, pw, [pw, dialog, before] {
        const QStringList chosen = dialog->chosen();
        if (chosen == before)
            return;
        pw->setProperty("moreRunResults", chosen);
        pw->setHasChanges(true);
    });
    dialog->open();
}

void SWMMVis::createMilestone()
{
    using namespace openswmmvis::history;
    ScenarioService *service = activeScenarioService();
    if (!service || !service->isAvailable())
        return;
    const State &state = service->state();
    if (state.revisions.isEmpty()) {
        statusBar()->showMessage(tr("Commit a revision first: a milestone names one."), 8000);
        return;
    }
    auto *dialog = new openswmmvis::ui::MilestoneDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    for (const Revision &r : state.revisions) // newest first
        dialog->addRevision(r.id, tr("%1 · %2").arg(state.revisionLabel(r.id),
                                                    r.message.section(QLatin1Char('\n'), 0, 0)));
    dialog->setCurrentRevision(state.status.baseRevisionId);
    QStringList taken;
    for (const ScenarioRef &ref : state.refs)
        taken << ref.name;
    dialog->setTakenNames(taken);

    const QPointer<ScenarioService> guard(service);
    connect(dialog, &QDialog::accepted, this, [this, guard, dialog] {
        if (!guard)
            return;
        const QString name = dialog->name();
        guard->tagMilestone(
            name, dialog->revisionId(), dialog->note(), [this, name](const Result &r) {
                if (r.ok())
                    statusBar()->showMessage(tr("Milestone %1 created.").arg(name), 8000);
            });
    });
    dialog->open();
}

bool SWMMVis::prepareWorkingCopyReplacement(SWMMVisProjectWindow *pw)
{
    // The model is loaded from the file again afterwards, as after a close: editors' unapplied
    // changes are settled first. History records the saved file, so the edits are saved.
    using openswmmvis::ui::UnappliedAction;
    if (!openswmmvis::ui::resolveUnappliedChanges(pw->modelLayer(), UnappliedAction::Close, this))
        return false;
    if (pw->hasChanges()) {
        onSaveProject();
        if (pw->hasChanges())
            return false;
    }
    return true;
}

void SWMMVis::reloadProjectWindow(SWMMVisProjectWindow *pw)
{
    reloadProjectWindow(pw, QJsonObject());
}

void SWMMVis::reloadProjectWindow(SWMMVisProjectWindow *pw, const QJsonObject &view)
{
    // After the service's callback returns: closing the window ends its service.
    const QPointer<SWMMVisProjectWindow> owner(pw);
    const QString path = pw->modelFilePath();
    QTimer::singleShot(0, this, [this, owner, path, view] {
        if (!owner || owner->isClosing() || path.isEmpty())
            return;
        // Without a saved view to restore, the current view comes back, held in memory: the
        // project settings file keeps what was last saved (the owner, 2026-12-22).
        QJsonObject current;
        if (view.isEmpty()) {
            QJsonObject settings;
            if (ProjectSerializer::rootJsonOf(settingsPathOf(path), {owner.data()}, &settings))
                current = openswmmvis::history::viewOf(settings);
        }
        if (!owner->close()) {
            statusBar()->showMessage(
                tr("Close and open %1 again to load the new working copy.").arg(path), 15000);
            return;
        }
        // A view to restore goes into the project settings, which the open applies (G16).
        QString error;
        if (!view.isEmpty() && !writeViewInto(settingsPathOf(path), view, &error))
            statusBar()->showMessage(tr("The saved view was not restored: %1").arg(error), 15000);
        if (!current.isEmpty())
            mHeldViews.insert(path, current);
        openSingleINP(path);
    });
}

bool SWMMVis::applySettingsWithView(SWMMVisProjectWindow *window, const QString &oswp,
                                    const QJsonObject &view, QString *error, QStringList *warnings,
                                    int sessionIndex)
{
    QJsonObject settings;
    return settingsWithView(oswp, view, &settings, error) &&
           ProjectSerializer::applyFromJson(settings, oswp, window, error, warnings, sessionIndex);
}

void SWMMVis::switchScenario(const QString &name)
{
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing() ||
        !prepareWorkingCopyReplacement(pw))
        return;
    // The draft is read after the refresh the save queued, so the dialog shows the saved state.
    const QPointer<SWMMVisProjectWindow> owner(pw);
    service->journalDraft([this, owner, name](const openswmmvis::history::Result &draft) {
        if (owner && !owner->isClosing())
            openSwitchDialog(owner, name, draft.ok() ? draft.value : QString());
    });
}

void SWMMVis::openSwitchDialog(SWMMVisProjectWindow *pw, const QString &name, const QString &draft)
{
    using namespace openswmmvis::history;
    using openswmmvis::ui::SwitchScenarioDialog;
    ScenarioService *service = pw->scenarioService();
    const State &state = service->state();
    if (!state.ok())
        return; // the service reported the read failure
    auto *dialog = new SwitchScenarioDialog(service->scenarios(), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setScenario(name);
    if (state.status.dirty)
        dialog->setUncommitted(state.changedObjects(), scenarioTitle(state, state.status.scenario),
                               state.status.baseRevisionId, draft);

    // The views saved with the scenarios' heads (G16), read once; the dialog offers them.
    QStringList heads;
    QHash<QString, QString> headOf, labels;
    for (const ScenarioRef &ref : state.refs)
        if (ref.isScenario() && !ref.revisionId.isEmpty()) {
            headOf.insert(ref.name, ref.revisionId);
            labels.insert(ref.revisionId, state.revisionLabel(ref.revisionId));
            if (!heads.contains(ref.revisionId))
                heads << ref.revisionId;
        }
    auto views = std::make_shared<QHash<QString, QJsonObject>>();
    const QPointer<SwitchScenarioDialog> asking(dialog);
    service->attachmentsOf(
        heads, kViewKind, [this, asking, views, labels](const QHash<QString, Attachment> &found) {
            if (!asking)
                return;
            QHash<QString, SwitchScenarioDialog::ViewOffer> offers;
            for (auto it = found.cbegin(); it != found.cend(); ++it) {
                const QJsonObject view = QJsonDocument::fromJson(it->content.toUtf8()).object();
                if (view.isEmpty())
                    continue;
                views->insert(it.key(), view);
                const QDate day =
                    QDateTime::fromString(it->createdAt, Qt::ISODate).toLocalTime().date();
                offers.insert(it.key(),
                              {labels.value(it.key()),
                               tr("Saved by %1, %2: %3.")
                                   .arg(it->actor, QLocale().toString(day, QStringLiteral("MMM d")),
                                        viewSummary(view))});
            }
            asking->setViewOffers(offers);
        });

    const QPointer<SWMMVisProjectWindow> owner(pw);
    connect(dialog, &QDialog::accepted, this, [this, owner, dialog, views, headOf] {
        if (!owner)
            return;
        const QString target = dialog->scenario();
        const QString head = headOf.value(target);
        // Unchecked, or with no view to offer, the current view stays (reloadProjectWindow).
        const QJsonObject view = dialog->restoreView() ? views->value(head) : QJsonObject();
        const QPointer<ScenarioService> service(owner->scenarioService());
        const auto switchTo = [this, owner, service, target, view](int onDirty) {
            service->switchTo(target, onDirty, [this, owner, target, view](const Result &r) {
                if (!r.ok() || !owner)
                    return; // the service reported the failure
                statusBar()->showMessage(tr("Switched to %1.").arg(target), 8000);
                reloadProjectWindow(owner, view);
            });
        };
        switch (dialog->uncommitted()) {
        case SwitchScenarioDialog::Uncommitted::Commit:
            service->commit(dialog->commitMessage(), [service, switchTo](const Result &r) {
                if (r.ok() && service)
                    switchTo(SWMM_SCN_REFUSE);
            });
            break;
        case SwitchScenarioDialog::Uncommitted::Park:
            switchTo(SWMM_SCN_PARK);
            break;
        case SwitchScenarioDialog::Uncommitted::Discard:
            switchTo(SWMM_SCN_DISCARD);
            break;
        case SwitchScenarioDialog::Uncommitted::None:
            switchTo(SWMM_SCN_REFUSE);
            break;
        }
    });
    dialog->open();
}

void SWMMVis::newScenarioFromRun(const QString &runId)
{
    using namespace openswmmvis::history;
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing() ||
        !prepareWorkingCopyReplacement(pw))
        return;
    // The draft is read after the refresh the save queued, so the dialog shows the saved state.
    const QPointer<SWMMVisProjectWindow> owner(pw);
    const auto open = [this, owner, runId] {
        if (!owner || owner->isClosing())
            return;
        owner->scenarioService()->journalDraft([this, owner, runId](const Result &draft) {
            if (owner && !owner->isClosing())
                openNewScenarioDialog(owner, runId, draft.ok() ? draft.value : QString());
        });
    };
    const Run *run = service->state().run(runId);
    if (!run || !run->revisionId.isEmpty()) {
        open();
        return;
    }
    // A run older than the history: its model becomes an import revision first (plan, "New
    // scenario from an existing simulation", step 2). The refresh is queued here, ahead of the
    // draft, so the dialog reads the new revision.
    const QPointer<ScenarioService> guard(service);
    service->adoptHistory([guard, open](const Result &r) {
        if (!r.ok() || !guard)
            return; // the service reported the failure
        guard->refresh();
        open();
    });
}

void SWMMVis::openNewScenarioDialog(SWMMVisProjectWindow *pw, const QString &runId,
                                    const QString &draft)
{
    using namespace openswmmvis::history;
    using openswmmvis::ui::NewScenarioDialog;
    ScenarioService *service = pw->scenarioService();
    const State &state = service->state();
    const Run *run = state.run(runId);
    if (!state.ok() || (!runId.isEmpty() && !run))
        return; // the service reported the read failure
    if (run && run->revisionId.isEmpty()) {
        statusBar()->showMessage(
            tr("%1 is older than the project's history: no scenario can start from it.")
                .arg(run->label),
            10000);
        return;
    }
    auto *dialog = new NewScenarioDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    if (run)
        dialog->setRun(state, runId);
    else
        dialog->setSource(state);
    QStringList taken;
    for (const ScenarioRef &ref : state.refs)
        taken << ref.name;
    dialog->setTakenNames(taken);
    // Screen 02 names the scenario alone: "Alt A has 5 uncommitted changes".
    if (state.status.dirty)
        dialog->setUncommitted(state.changedObjects(), state.status.scenario,
                               state.status.baseRevisionId, draft);

    const QPointer<SWMMVisProjectWindow> owner(pw);
    connect(dialog, &QDialog::accepted, this, [this, owner, dialog, runId] {
        if (!owner)
            return;
        const QPointer<ScenarioService> service(owner->scenarioService());
        const QString name = dialog->name();
        const QString start = dialog->startRevision();
        const QString description = dialog->description();
        const QString baseline = dialog->keepRunAsBaseline() ? runId : QString();
        const bool switchNow = dialog->switchNow();
        // The scenario starts at the revision the dialog showed, even when a commit first moves
        // the current scenario.
        const auto create = [this, owner, service, name, start, description, baseline,
                             switchNow](int onDirty) {
            service->createScenario(
                name, start, description,
                [this, owner, service, name, baseline, switchNow, onDirty](const Result &r) {
                    if (!r.ok() || !service)
                        return; // the service reported the failure
                    service->setBaselineRun(name, baseline);
                    if (!switchNow) {
                        statusBar()->showMessage(tr("Created %1.").arg(name), 8000);
                        return;
                    }
                    service->switchTo(name, onDirty, [this, owner, name](const Result &s) {
                        if (!s.ok() || !owner)
                            return; // the service reported the failure
                        statusBar()->showMessage(tr("Created %1 and switched to it.").arg(name),
                                                 8000);
                        reloadProjectWindow(owner);
                    });
                });
        };
        switch (dialog->uncommitted()) {
        case NewScenarioDialog::Uncommitted::Commit:
            service->commit(dialog->commitMessage(), [service, create](const Result &r) {
                if (r.ok() && service)
                    create(SWMM_SCN_REFUSE);
            });
            break;
        case NewScenarioDialog::Uncommitted::Park:
            create(SWMM_SCN_PARK);
            break;
        case NewScenarioDialog::Uncommitted::Discard:
            create(SWMM_SCN_DISCARD);
            break;
        case NewScenarioDialog::Uncommitted::None:
            create(SWMM_SCN_REFUSE);
            break;
        }
    });
    dialog->open();
}

void SWMMVis::undoRevision()
{
    using namespace openswmmvis::history;
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing() ||
        !prepareWorkingCopyReplacement(pw))
        return;
    // The working copy's base: the newest revision it holds.
    const State &state = service->state();
    const QString target = state.status.baseRevisionId;
    const Revision *revision = state.revision(target);
    if (!revision) {
        statusBar()->showMessage(tr("Commit a revision first: there is nothing to undo."), 8000);
        return;
    }
    if (revision->parents.isEmpty()) {
        statusBar()->showMessage(tr("%1 is the first revision: there is nothing before it.")
                                     .arg(state.revisionLabel(target)),
                                 8000);
        return;
    }
    // What the undo records: the revision's changes, from it back to its parent.
    const QPointer<SWMMVisProjectWindow> owner(pw);
    service->readChanges(target, revision->parents.first(),
                         [this, owner, target](const Result &r, const QVector<Change> &changes,
                                               const QString &patch) {
                             if (r.ok() && owner && !owner->isClosing())
                                 openUndoDialog(owner, target, changes, patch);
                         });
}

void SWMMVis::openUndoDialog(SWMMVisProjectWindow *pw, const QString &revisionId,
                             const QVector<openswmmvis::history::Change> &changes,
                             const QString &patch)
{
    using namespace openswmmvis::history;
    ScenarioService *service = pw->scenarioService();
    const State &state = service->state();
    const Revision *revision = state.revision(revisionId);
    if (!state.ok() || !revision)
        return;
    const Status &status = state.status;
    if (status.dirty) {
        statusBar()->showMessage(
            tr("Commit or discard the working copy's changes before undoing a revision."), 8000);
        return;
    }

    const QPointer<SWMMModelLayer> layer(pw->modelLayer());
    const auto engine = [layer]() -> SWMM_Engine { return layer ? layer->engine() : nullptr; };
    ChangeSetModel model;
    model.setDescriber(engineObjectDescriber(engine));
    model.setFlowUnits(engineFlowUnits(engine()));
    model.setMapUnits(engineMapUnits(engine()));
    model.setChanges(changes, {}, {}, patch);

    const QString label = state.revisionLabel(revisionId);
    auto *dialog = new openswmmvis::ui::CommitRevisionDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setTarget(scenarioTitle(state, status.scenario),
                      tr("R%1").arg(state.revisions.size() + 1),
                      state.revisionLabel(status.baseRevisionId));
    dialog->setChanges(model.objectChanges());
    dialog->setActor(service->actor());
    dialog->setUndo(label, revision->message.section(QLatin1Char('\n'), 0, 0));

    const QPointer<SWMMVisProjectWindow> owner(pw);
    connect(dialog, &QDialog::accepted, this, [this, owner, dialog, revisionId, label] {
        if (!owner)
            return;
        owner->scenarioService()->revert(
            revisionId, dialog->message(), [this, owner, label](const Result &r) {
                if (!r.ok() || !owner)
                    return; // the service reported the failure
                if (r.code == SWMM_SCN_NOTHING_TO_COMMIT) {
                    statusBar()->showMessage(
                        tr("Nothing to undo: the working copy holds none of %1's changes.")
                            .arg(label),
                        8000);
                    return;
                }
                statusBar()->showMessage(tr("Undid %1.").arg(label), 8000);
                reloadProjectWindow(owner);
            });
    });
    dialog->open();
}

namespace
{

using PatchMatching = openswmmvis::history::PatchSeriesModel::Matching;

/// A project's name in the settings and the cache.
QString projectKey(const QString &projectPath)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(QFileInfo(projectPath).absoluteFilePath().toUtf8(),
                                 QCryptographicHash::Sha1)
            .toHex());
}

/// How the project last matched renamed objects (owner, M-4); off for a new one.
PatchMatching rememberedMatching(const QString &projectPath)
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("PatchMatching/") + projectKey(projectPath));
    PatchMatching m;
    m.idMapPath = settings.value(QStringLiteral("idMap")).toString();
    if (!QFileInfo::exists(m.idMapPath))
        m.idMapPath.clear();
    m.byLocation = settings.value(QStringLiteral("byLocation"), m.byLocation).toBool();
    const double tolerance = settings.value(QStringLiteral("tolerance"), m.tolerance).toDouble();
    if (tolerance > 0)
        m.tolerance = tolerance;
    return m;
}

void rememberMatching(const QString &projectPath, const PatchMatching &m)
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("PatchMatching/") + projectKey(projectPath));
    settings.setValue(QStringLiteral("idMap"), m.idMapPath);
    settings.setValue(QStringLiteral("byLocation"), m.byLocation);
    settings.setValue(QStringLiteral("tolerance"), m.tolerance);
}

/// The options of a check or an apply. Picks go to the engine as an ID map (owner, M-2): the
/// person's own map and the picks, in one file in the app's cache.
openswmmvis::history::MatchOptions
matchOptions(const openswmmvis::history::PatchSeriesModel &series, const QString &projectPath,
             QString *error)
{
    openswmmvis::history::MatchOptions out;
    out.tolerance = series.tolerance();
    out.idMapPath = series.matching().idMapPath;
    if (!series.hasPicks())
        return out;
    const QString text = series.idMapText(error);
    if (!error->isEmpty())
        return out;
    const QDir cache(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
                     QStringLiteral("/patch-id-maps"));
    out.idMapPath = cache.filePath(projectKey(projectPath) + QStringLiteral(".csv"));
    QSaveFile f(out.idMapPath);
    if (!cache.mkpath(QStringLiteral(".")) || !f.open(QIODevice::WriteOnly) ||
        f.write(text.toUtf8()) < 0 || !f.commit())
        *error = SWMMVis::tr("cannot write %1").arg(QDir::toNativeSeparators(out.idMapPath));
    return out;
}

} // namespace

void SWMMVis::applyPatch()
{
    using namespace openswmmvis::history;
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing())
        return;
    const QStringList paths =
        QFileDialog::getOpenFileNames(this, tr("Apply patch (select several to apply a series)"),
                                      QFileInfo(service->projectPath()).absolutePath(),
                                      tr("Patches (*.swmmpatch);;All files (*)"));
    if (paths.isEmpty() || !prepareWorkingCopyReplacement(pw))
        return;
    // The headers are read after the refresh the save queued, so the state below is the saved one.
    const QPointer<SWMMVisProjectWindow> owner(pw);
    auto infos = std::make_shared<QHash<QString, PatchInfo>>();
    auto failed = std::make_shared<bool>(false);
    for (const QString &path : paths)
        service->inspectPatch(path, [this, owner, path, paths, infos,
                                     failed](const Result &r, const PatchInfo &info) {
            if (!owner || owner->isClosing() || *failed)
                return;
            if (!r.ok()) {
                *failed = true;
                statusBar()->showMessage(tr("%1 is not a patch this version can read: %2")
                                             .arg(QFileInfo(path).fileName(), r.error),
                                         15000);
                return;
            }
            infos->insert(path, info);
            if (infos->size() < paths.size())
                return;
            if (owner->scenarioService()->state().status.dirty) {
                statusBar()->showMessage(
                    tr("Commit or discard the working copy's changes before applying a patch."),
                    8000);
                return;
            }
            startPatches(owner, paths, *infos, true);
        });
}

void SWMMVis::checkPatches(SWMMVisProjectWindow *pw, const QStringList &paths, int mode,
                           const QVector<openswmmvis::history::PatchResolution> &answers,
                           const openswmmvis::history::MatchOptions &match, PatchesChecked done)
{
    using namespace openswmmvis::history;
    const QPointer<SWMMVisProjectWindow> owner(pw);
    if (paths.size() == 1) {
        // A strict check lists every conflict of one patch; the model decides the rest.
        const QString path = paths.front();
        const auto one = [path](const Result &r, const PatchReport &report) {
            SeriesPatch p;
            p.index = 1;
            p.path = path;
            p.hasReport = r.ok();
            p.report = report;
            SeriesReport out;
            out.patches.append(p);
            return out;
        };
        pw->scenarioService()->checkPatch(
            path, SWMM_SCN_APPLY_STRICT, {},
            [owner, path, match, done, one](const Result &r, const PatchReport &strict) {
                if (!owner || owner->isClosing())
                    return;
                if (!r.ok()) {
                    done(r, {}, r, {});
                    return;
                }
                // Three-way needs the patch's from revision in this project; the engine checks.
                owner->scenarioService()->checkPatch(
                    path, SWMM_SCN_APPLY_THREE_WAY, {},
                    [r, strict, done, one](const Result &t, const PatchReport &merged) {
                        done(r, one(r, strict), t, one(t, merged));
                    },
                    match);
            },
            match);
        return;
    }
    // A series stops at the first conflict without an answer, so the shown mode's check takes them.
    const bool threeWay = mode == SWMM_SCN_APPLY_THREE_WAY;
    pw->scenarioService()->checkPatchSeries(
        paths, threeWay ? int(SWMM_SCN_APPLY_INTERACTIVE) : mode,
        threeWay ? QVector<PatchResolution>{} : answers, match,
        [owner, paths, threeWay, answers, match, done](const Result &r,
                                                       const SeriesReport &report) {
            if (!owner || owner->isClosing())
                return;
            if (!r.ok()) {
                done(r, {}, r, {});
                return;
            }
            owner->scenarioService()->checkPatchSeries(
                paths, SWMM_SCN_APPLY_THREE_WAY, threeWay ? answers : QVector<PatchResolution>{},
                match, [r, report, done](const Result &t, const SeriesReport &merged) {
                    done(r, report, t, merged);
                });
        });
}

void SWMMVis::startPatches(SWMMVisProjectWindow *pw, const QStringList &paths,
                           const QHash<QString, openswmmvis::history::PatchInfo> &infos,
                           bool matching)
{
    using namespace openswmmvis::history;
    const PatchMatching m =
        matching ? rememberedMatching(pw->scenarioService()->projectPath()) : PatchMatching{};
    MatchOptions match;
    match.idMapPath = m.idMapPath;
    match.tolerance = m.byLocation ? m.tolerance : 0.0;
    const bool matches = !match.idMapPath.isEmpty() || match.tolerance > 0;
    const QPointer<SWMMVisProjectWindow> owner(pw);
    checkPatches(pw, paths, SWMM_SCN_APPLY_STRICT, {}, match,
                 [this, owner, paths, infos, matching,
                  matches](const Result &r, const SeriesReport &report, const Result &threeWay,
                           const SeriesReport &merged) {
                     if (!owner || owner->isClosing())
                         return;
                     if (r.ok()) {
                         openApplyPatchDialog(owner, infos, report, threeWay, merged, matching);
                         return;
                     }
                     // What matched the last patch may not suit this one (another CRS, a changed
                     // map): it still opens, without it.
                     statusBar()->showMessage(
                         (matches ? tr("Matching renamed objects is off for this patch: %1")
                                  : tr("Could not check the patch: %1"))
                             .arg(r.error),
                         15000);
                     if (matches)
                         startPatches(owner, paths, infos, false);
                 });
}

void SWMMVis::openApplyPatchDialog(SWMMVisProjectWindow *pw,
                                   const QHash<QString, openswmmvis::history::PatchInfo> &infos,
                                   const openswmmvis::history::SeriesReport &report,
                                   const openswmmvis::history::Result &threeWay,
                                   const openswmmvis::history::SeriesReport &merged, bool matching)
{
    using namespace openswmmvis::history;
    ScenarioService *service = pw->scenarioService();
    const State &state = service->state();
    if (!state.ok() || report.patches.isEmpty())
        return;
    const Status &status = state.status;
    const QString project = service->projectPath();
    const PatchMatching remembered = matching ? rememberedMatching(project) : PatchMatching{};

    const QPointer<SWMMModelLayer> layer(pw->modelLayer());
    const auto engine = [layer]() -> SWMM_Engine { return layer ? layer->engine() : nullptr; };
    auto *series = new PatchSeriesModel(this);
    QVector<PatchApplyModel *> models;
    QStringList paths; // in the order the engine applies them
    for (const SeriesPatch &p : report.patches) {
        QString text;
        if (QFile f(p.path); f.open(QIODevice::ReadOnly | QIODevice::Text))
            text = QString::fromUtf8(f.readAll());
        auto *model = new PatchApplyModel(series);
        model->setPatch(infos.value(p.path), p.report, text, status.scenario,
                        engineObjectDescriber(engine), engineFlowUnits(engine()),
                        engineMapUnits(engine()));
        models.append(model);
        paths.append(p.path);
    }
    series->setPatches(models, paths);
    series->setMatching(remembered);
    // The strict check read the patch, so an invalid request is the missing from revision.
    const auto show = [series](const SeriesReport &checked, const Result &three,
                               const SeriesReport &mergedReport) {
        series->setCheck(checked, three.ok() ? &mergedReport : nullptr,
                         three.ok() || three.code == SWMM_SCN_ERR_INVALID ? QString()
                                                                          : three.error);
    };
    show(report, threeWay, merged);

    auto *dialog = new openswmmvis::ui::ApplyPatchDialog(series, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    series->setParent(dialog);
    const QVector<ScenarioRef> scenarios = scenariosInLaneOrder(state);
    QColor lane;
    for (int i = 0; i < scenarios.size(); ++i)
        if (scenarios[i].name == status.scenario)
            lane = laneColor(
                i, openswmmvis::ui::ThemeManager::instance()->colors().surfaceRaised.lightnessF() <
                       0.5);
    dialog->setPatchFile(QFileInfo(paths.front()).fileName(),
                         state.revisionLabel(models.front()->info().fromRevision),
                         state.revisionLabel(models.back()->info().toRevision));
    dialog->setTarget(scenarioTitle(state, status.scenario), lane);
    dialog->setNetwork(engineNetworkSketch(engine()));

    // Where each conflicting value came from: the newest revision on the working copy's line
    // that changed the object, for the objects a check finds in conflict.
    const QPointer<openswmmvis::ui::ApplyPatchDialog> card(dialog);
    const QPointer<SWMMVisProjectWindow> owner(pw);
    const QHash<QString, int> lanes = revisionLanes(state);
    const QString base = status.baseRevisionId;
    auto asked = std::make_shared<QSet<QPair<QString, QString>>>();
    const auto askOrigins = [this, card, owner, scenarios, lanes, base,
                             asked](const SeriesReport &checked) {
        for (const SeriesPatch &p : checked.patches)
            for (const PatchChange &c : p.report.changes) {
                const QString kind = c.objectKind;
                const QString id = c.targetId.isEmpty() ? c.objectId : c.targetId;
                if (c.status != QLatin1String("conflict") || asked->contains({kind, id}))
                    continue;
                asked->insert({kind, id});
                owner->scenarioService()->objectHistory(
                    kind, id, base,
                    [this, card, kind, id, owner, scenarios,
                     lanes](const QVector<QPair<QString, QString>> &entries) {
                        if (!card || !owner || entries.isEmpty())
                            return;
                        const State &now = owner->scenarioService()->state();
                        const Revision *r = now.revision(entries.front().first);
                        if (!r)
                            return;
                        const int at = lanes.value(r->id, -1);
                        const QString line =
                            at >= 0 && at < scenarios.size() ? scenarios[at].name : QString();
                        const QString who = r->agentSession.isEmpty()
                                                ? r->author
                                                : tr("%1 for %2").arg(r->agentSession, r->author);
                        const QString why =
                            tr("%1: %2").arg(who, r->message.section(QLatin1Char('\n'), 0, 0));
                        const QString label = now.revisionLabel(r->id);
                        card->setOrigin(
                            kind, id,
                            line.isEmpty() ? tr("Last changed in %1 (%2).").arg(label, why)
                                           : tr("%1 changed it in %2 (%3).").arg(line, label, why));
                    });
            }
    };
    askOrigins(report);
    askOrigins(merged);

    // Another way to match, a pick, a mode, or answers that let a series go on: check again.
    // Only the newest check asked for is shown.
    auto newest = std::make_shared<int>(0);
    const auto checkAgain = [this, series, card, owner, paths, project, newest, show, askOrigins] {
        if (!owner || owner->isClosing())
            return;
        const int mine = ++*newest;
        QString error;
        const MatchOptions match = matchOptions(*series, project, &error);
        if (!error.isEmpty()) {
            series->setCheckFailed(error);
            return;
        }
        checkPatches(owner, paths, int(series->mode()), series->resolutions(), match,
                     [series, card, mine, newest, show,
                      askOrigins](const Result &r, const SeriesReport &checked, const Result &three,
                                  const SeriesReport &mergedReport) {
                         if (!card || mine != *newest) // the dialog owns the series
                             return;
                         if (!r.ok()) {
                             series->setCheckFailed(r.error);
                             return;
                         }
                         show(checked, three, mergedReport);
                         askOrigins(checked);
                         askOrigins(mergedReport);
                     });
    };
    connect(series, &PatchSeriesModel::checkWanted, dialog, checkAgain);
    connect(series, &PatchSeriesModel::matchingChanged, dialog, [series, project, checkAgain] {
        rememberMatching(project, series->matching());
        checkAgain();
    });

    connect(dialog, &QDialog::accepted, this, [this, owner, series, paths, project] {
        if (!owner)
            return;
        QString error;
        const MatchOptions match = matchOptions(*series, project, &error);
        if (!error.isEmpty()) {
            statusBar()->showMessage(tr("The patch was not applied: %1").arg(error), 15000);
            return;
        }
        if (series->isSeries()) {
            owner->scenarioService()->applyPatchSeries(
                paths, int(series->mode()), series->resolutions(), match,
                [this, owner](const Result &r, const SeriesReport &applied) {
                    if (!r.ok() || !owner)
                        return; // the service reported the failure
                    statusBar()->showMessage(
                        applied.written == 1
                            ? tr("Applied 1 patch as a revision.")
                            : tr("Applied %1 patches, a revision each.").arg(applied.written),
                        8000);
                    reloadProjectWindow(owner);
                });
            return;
        }
        const QString name = QFileInfo(paths.front()).fileName();
        owner->scenarioService()->applyPatch(
            paths.front(), int(series->mode()), series->resolutions(), {},
            [this, owner, name](const Result &r, const PatchReport &applied) {
                if (!r.ok() || !owner)
                    return; // the service reported the failure
                statusBar()->showMessage(
                    applied.written == 1
                        ? tr("Applied %1: 1 change written.").arg(name)
                        : tr("Applied %1: %2 changes written.").arg(name).arg(applied.written),
                    8000);
                reloadProjectWindow(owner);
            },
            match);
    });
    dialog->open();
}

void SWMMVis::exportPatch()
{
    using namespace openswmmvis::history;
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing())
        return;
    // A patch from the working copy reads the saved file, so the edits are saved first.
    if (pw->hasChanges()) {
        onSaveProject();
        if (pw->hasChanges())
            return;
    }
    auto *dialog = new openswmmvis::ui::ExportPatchDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setState(service->state());
    const QPointer<ScenarioService> guard(service);
    {
        // A series goes into a new folder beside the project, named after its scenario.
        const QFileInfo project(service->projectPath());
        const QString scenario = service->state().status.scenario;
        const QString name = openswmmvis::history::ExportSeriesModel::slug(
            scenario.isEmpty() ? project.completeBaseName() : scenario);
        dialog->setFolder(project.absoluteDir().filePath(name + QStringLiteral("-series")));
    }
    // Each revision's objects, from its compare with its first parent; none means skipped.
    const QPointer<openswmmvis::ui::ExportPatchDialog> counted(dialog);
    connect(dialog, &openswmmvis::ui::ExportPatchDialog::seriesRangeChanged, this,
            [guard, counted] {
                if (!guard || !counted)
                    return;
                auto *model = counted->series();
                for (const QString &revision : model->revisionIds())
                    guard->readChanges(
                        model->parentOf(revision), revision,
                        [counted, revision](const Result &r, const QVector<Change> &changes,
                                            const QString &) {
                            if (!counted || !r.ok())
                                return;
                            QSet<QString> objects;
                            for (const Change &c : changes)
                                objects.insert(c.objectKind + QLatin1Char('\n') + c.objectId);
                            counted->series()->setObjectCount(revision, int(objects.size()));
                        });
            });
    connect(dialog, &QDialog::accepted, this, [this, guard, dialog] {
        if (!guard)
            return;
        if (dialog->isSeries()) {
            const QString folder = dialog->folder();
            guard->exportPatchSeries(
                dialog->fromRef(), dialog->toRef(), folder,
                [this, folder](const Result &r, const SeriesReport &report) {
                    if (!r.ok())
                        return; // the service reported the failure
                    const int n = report.skipped;
                    const QString skipped =
                        n == 0   ? QString()
                        : n == 1 ? tr(" (1 revision with no change skipped)")
                                 : tr(" (%1 revisions with no change skipped)").arg(n);
                    const QString where = QDir::toNativeSeparators(folder);
                    statusBar()->showMessage(
                        (report.written == 1
                             ? tr("Exported 1 patch to %1%2.").arg(where, skipped)
                             : tr("Exported %1 patches to %2%3.")
                                   .arg(QString::number(report.written), where, skipped)),
                        10000);
                });
            return;
        }
        // Read before the file dialog: this dialog is deleted once it closes.
        const QString from = dialog->fromRef(), to = dialog->toRef(), title = dialog->title();
        const QFileInfo project(guard->projectPath());
        const QString path = QFileDialog::getSaveFileName(
            this, tr("Export patch"),
            project.absoluteDir().filePath(project.completeBaseName() +
                                           QStringLiteral(".swmmpatch")),
            tr("Patches (*.swmmpatch)"));
        if (path.isEmpty())
            return;
        guard->exportPatch(from, to, title, path, [this, path](const Result &r) {
            if (r.ok())
                statusBar()->showMessage(tr("Exported the patch to %1.").arg(path), 8000);
        });
    });
    dialog->open();
}

void SWMMVis::updateFromBaseline(const QString &from, const QStringList &only)
{
    using namespace openswmmvis::history;
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing() ||
        !prepareWorkingCopyReplacement(pw))
        return;
    // The dry run follows the refresh the save queued, so the state read with it is the saved one.
    const QPointer<SWMMVisProjectWindow> owner(pw);
    UpdateOptions first; // as the dialog starts: rebase, everything missing, children too
    first.includeChildren = true;
    const QString source = from.isEmpty() ? kUpdateSource : from;
    service->checkUpdate(source, {}, first,
                         [this, owner, source, only](const Result &r, const UpdateReport &report) {
                             if (!owner || owner->isClosing())
                                 return;
                             if (!r.ok() && r.code != SWMM_SCN_ERR_CONFLICT) {
                                 statusBar()->showMessage(
                                     tr("Could not check the update: %1").arg(r.error), 15000);
                                 return;
                             }
                             openUpdateDialog(owner, report, source, only);
                         });
}

void SWMMVis::cleanUpHistory()
{
    using namespace openswmmvis::history;
    using openswmmvis::ui::CleanUpHistoryDialog;
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing())
        return;
    if (!mActiveRunners.isEmpty()) {
        statusBar()->showMessage(
            tr("Wait for the run to finish: it writes its results into the project."), 8000);
        return;
    }
    const State &state = service->state();
    auto *model = new CleanUpModel(this);
    model->setSource(state);
    QHash<QString, QString> baselines;
    for (const ScenarioRef &ref : state.refs)
        if (const QString run = ref.isScenario() ? service->baselineRun(ref.name) : QString();
            !run.isEmpty())
            baselines.insert(run, ref.name);
    model->setBaselineRuns(baselines);
    model->setDiskFree(QStorageInfo(QFileInfo(service->projectPath()).path()).bytesAvailable());

    // The dialog opens with the first dry run's numbers.
    const QPointer<SWMMVisProjectWindow> owner(pw);
    const int runs = int(state.runs.size());
    service->checkPrune(model->checkOptions(), [this, owner, model,
                                                runs](const Result &r, const PruneReport &all,
                                                      const PruneReport &runsKept) {
        if (!r.ok() || !owner || owner->isClosing()) {
            model->deleteLater();
            if (!r.ok())
                statusBar()->showMessage(
                    tr("Could not check what can be cleaned up: %1").arg(r.error), 15000);
            return;
        }
        model->setReports(all, runsKept);
        ScenarioService *service = owner->scenarioService();
        auto *dialog = new CleanUpHistoryDialog(model, QFileInfo(service->projectPath()).fileName(),
                                                runs, this);
        model->setParent(dialog);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        const QPointer<CleanUpHistoryDialog> card(dialog);

        // New run rules: a new dry run; only the newest one counts.
        auto generation = std::make_shared<int>(0);
        const auto check = [card, model, owner, generation] {
            if (!card || !owner)
                return;
            const int mine = ++*generation;
            card->setChecking(true);
            owner->scenarioService()->checkPrune(
                model->checkOptions(),
                [card, model, generation, mine](const Result &r, const PruneReport &all,
                                                const PruneReport &runsKept) {
                    if (!card || mine != *generation)
                        return;
                    if (r.ok())
                        model->setReports(all, runsKept);
                    card->setChecking(false);
                    if (!r.ok())
                        card->setFailure(
                            tr("Could not check what can be cleaned up: %1").arg(r.error));
                });
        };
        connect(model, &CleanUpModel::checkNeeded, dialog, check);
        connect(dialog, &CleanUpHistoryDialog::freeRequested, dialog,
                [this, card, model, owner, check] {
                    if (!owner || owner->isClosing())
                        return;
                    card->setFreeing(true);
                    const PruneOptions options = model->options();
                    const qint64 unused = model->unusedBytes();
                    owner->scenarioService()->prune(
                        options, [this, card, check, options, unused](const Result &r,
                                                                      const PruneReport &done) {
                            if (card)
                                card->setFreeing(false);
                            if (!r.ok()) { // compacting can fail after the rest was freed
                                check();
                                if (card)
                                    card->setFailure(r.error);
                                return;
                            }
                            const auto size = &CleanUpModel::sizeText;
                            statusBar()->showMessage(
                                options.compact
                                    ? tr("Cleaned up the history: the file went from %1 to %2.")
                                          .arg(size(done.fileBytes), size(done.compactedBytes))
                                    : tr("Cleaned up the history: %1 more is free inside the "
                                         "file.")
                                          .arg(size(done.freeBytes - unused)),
                                15000);
                            if (card)
                                card->accept();
                        });
                });
        dialog->open();
    });
}

void SWMMVis::exportProject()
{
    using namespace openswmmvis::history;
    using openswmmvis::ui::ExportProjectDialog;
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing())
        return;
    if (!mActiveRunners.isEmpty()) {
        statusBar()->showMessage(
            tr("Wait for the run to finish: it writes its results into the project."), 8000);
        return;
    }
    const QPointer<SWMMVisProjectWindow> owner(pw);
    service->checkExport([this, owner](const Result &r, const ExportReport &report) {
        if (!owner || owner->isClosing())
            return;
        if (!r.ok()) {
            statusBar()->showMessage(tr("Could not read what the project holds: %1").arg(r.error),
                                     15000);
            return;
        }
        auto *model = new ExportProjectModel(this);
        model->setSource(owner->scenarioService()->projectPath(), report, filesOutside(owner));
        auto *dialog = new ExportProjectDialog(model, owner->hasChanges(), this);
        model->setParent(dialog);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        const QPointer<ExportProjectDialog> card(dialog);
        connect(dialog, &ExportProjectDialog::exportRequested, dialog, [this, card, model, owner] {
            if (!owner || owner->isClosing())
                return;
            const QString path = model->path();
            const QString shown = QDir::toNativeSeparators(path);
            for (const auto *other : findChildren<SWMMVisProjectWindow *>())
                if (!other->isClosing() && QFileInfo(other->modelFilePath()) == QFileInfo(path)) {
                    card->setFailure(
                        tr("%1 is open here: close it first, or choose another name.").arg(shown));
                    return;
                }
            if (QFileInfo::exists(path) &&
                QMessageBox::question(card, tr("Export project"),
                                      tr("%1 exists already. Replace it?").arg(shown),
                                      QMessageBox::Yes | QMessageBox::Cancel,
                                      QMessageBox::Cancel) != QMessageBox::Yes)
                return;
            if (!card || !owner)
                return;
            card->setExporting(true);
            owner->scenarioService()->exportProject(
                path, model->options(), [this, card, path, shown](const Result &r) {
                    if (card)
                        card->setExporting(false);
                    if (!r.ok()) {
                        if (card)
                            card->setFailure(r.error);
                        return;
                    }
                    statusBar()->showMessage(
                        tr("Exported the project to %1 (%2).")
                            .arg(shown, CleanUpModel::sizeText(QFileInfo(path).size())),
                        15000);
                    if (card)
                        card->accept();
                });
        });
        dialog->open();
    });
}

void SWMMVis::openUpdateDialog(SWMMVisProjectWindow *pw,
                               const openswmmvis::history::UpdateReport &report,
                               const QString &source, const QStringList &only)
{
    using namespace openswmmvis::history;
    using openswmmvis::ui::UpdateScenariosDialog;
    ScenarioService *service = pw->scenarioService();
    const State &state = service->state();
    if (!state.ok())
        return;
    const QPointer<SWMMModelLayer> layer(pw->modelLayer());
    const auto engine = [layer]() -> SWMM_Engine { return layer ? layer->engine() : nullptr; };
    auto *model = new UpdatePlanModel(this);
    model->setSource(state, source, engineObjectDescriber(engine), engineFlowUnits(engine()));
    model->setReport(report);
    if (!only.isEmpty()) {
        // The scenarios to review and those they are built on, which they need updated first.
        QSet<int> keep;
        for (const QString &name : only)
            for (int row = model->rowOf(name); row >= 0 && !keep.contains(row);
                 row = model->parentRow(row))
                keep.insert(row);
        for (int row = 0; row < model->rowCount(); ++row)
            model->setIncluded(row, keep.contains(row));
    }
    auto *dialog = new UpdateScenariosDialog(model, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    model->setParent(dialog);
    if (!only.isEmpty())
        dialog->selectScenario(only.first());
    const QPointer<UpdateScenariosDialog> card(dialog);
    const QPointer<SWMMVisProjectWindow> owner(pw);

    // The header: Baseline's head and what it changed.
    if (const Revision *head = state.revision(model->sourceHead())) {
        const QString message = head->message;
        const QString who = head->agentSession.isEmpty()
                                ? head->author
                                : tr("%1 for %2").arg(head->agentSession, head->author);
        const QDateTime at = head->createdAt;
        dialog->setSourceRevision(message, who, at);
        if (!head->parents.isEmpty())
            service->readChanges(head->parents.front(), head->id,
                                 [card, model, message, who, at](const Result &r,
                                                                 const QVector<Change> &changes,
                                                                 const QString &) {
                                     if (!card || !r.ok())
                                         return;
                                     model->setSourceChanges(changes);
                                     card->setSourceRevision(message, who, at);
                                 });
    }

    // Where each scenario's conflicting value came from: the newest revision on its line that
    // changed the object. Asked once per scenario and object, as dry runs bring new conflicts.
    auto asked = std::make_shared<QSet<QString>>();
    const auto askOrigins = [this, card, model, owner, asked] {
        if (!card || !owner)
            return;
        for (const UpdatePlanModel::ConflictRef &at : model->conflicts()) {
            const UpdateScenario &s = model->scenario(at.row);
            const UpdateChange &c = s.changes[at.change];
            const QString key =
                QStringList{s.name, c.objectKind, c.objectId}.join(QLatin1Char('\n'));
            QString head;
            for (const ScenarioRef &ref : model->state().refs)
                if (ref.isScenario() && ref.name == s.name)
                    head = ref.revisionId;
            if (asked->contains(key) || head.isEmpty())
                continue;
            asked->insert(key);
            const QString scenario = s.name, kind = c.objectKind, id = c.objectId;
            owner->scenarioService()->objectHistory(
                kind, id, head,
                [this, card, owner, scenario, kind,
                 id](const QVector<QPair<QString, QString>> &entries) {
                    if (!card || !owner || entries.isEmpty())
                        return;
                    const State &now = owner->scenarioService()->state();
                    const Revision *r = now.revision(entries.front().first);
                    if (!r)
                        return;
                    const QString who = r->agentSession.isEmpty()
                                            ? r->author
                                            : tr("%1 for %2").arg(r->agentSession, r->author);
                    card->setOrigin(scenario, kind, id,
                                    tr("%1 changed it in %2 (%3: %4).")
                                        .arg(scenario, now.revisionLabel(r->id), who,
                                             r->message.section(QLatin1Char('\n'), 0, 0)));
                });
        }
    };
    askOrigins();

    // A new method, what to send or the children: a new dry run; only the newest one counts.
    auto generation = std::make_shared<int>(0);
    connect(model, &UpdatePlanModel::checkNeeded, dialog,
            [this, card, model, owner, generation, askOrigins] {
                if (!card || !owner)
                    return;
                const int mine = ++*generation;
                card->setChecking(true);
                owner->scenarioService()->checkUpdate(
                    model->source(), {}, model->dryRunOptions(),
                    [this, card, model, generation, mine, askOrigins](const Result &r,
                                                                      const UpdateReport &again) {
                        if (!card || mine != *generation)
                            return;
                        card->setChecking(false);
                        if (!r.ok() && r.code != SWMM_SCN_ERR_CONFLICT) {
                            statusBar()->showMessage(
                                tr("Could not check the update: %1").arg(r.error), 15000);
                            return;
                        }
                        model->setReport(again);
                        askOrigins();
                    });
            });

    connect(dialog, &QDialog::accepted, this, [this, owner, model, source] {
        if (!owner || owner->isClosing())
            return;
        const QString path = owner->modelFilePath();
        const QString open = owner->scenarioService()->state().status.scenario;
        owner->scenarioService()->updateFrom(
            model->source(), model->targets(), model->options(),
            [this, owner, path, open, source](const Result &r, const UpdateReport &done) {
                if (!r.ok() && r.code != SWMM_SCN_ERR_CONFLICT)
                    return; // the service reported the failure
                QStringList moved, left;
                for (const UpdateScenario &s : done.scenarios) {
                    if (!s.revisionId.isEmpty())
                        moved << s.name;
                    else if (s.outcome == SWMM_SCN_UPDATE_CONFLICT)
                        left << s.name;
                }
                QString text =
                    moved.size() == 1
                        ? tr("Updated 1 scenario from %1: %2.").arg(source, moved.front())
                        : tr("Updated %1 scenarios from %2: %3.")
                              .arg(moved.size())
                              .arg(source, moved.join(QStringLiteral(", ")));
                if (moved.isEmpty())
                    text = tr("No scenario was updated from %1.").arg(source);
                if (!left.isEmpty())
                    text += QLatin1Char(' ') +
                            (left.size() == 1 ? tr("%1 kept a conflict and stayed as it was.")
                                              : tr("%1 kept conflicts and stayed as they were."))
                                .arg(left.join(QStringLiteral(", ")));
                // The notice of an earlier follow no longer says where they are.
                if (!moved.isEmpty() && owner)
                    owner->followNotice()->hide();
                bool reload = moved.contains(open);
                if (r.follow) // the open scenario may have followed an updated one
                    for (const UpdateScenario &s : r.follow->scenarios)
                        reload = reload || (s.name == open && !s.revisionId.isEmpty());
                if (reload && owner)
                    reloadProjectWindow(owner);
                if (done.batch.isEmpty()) {
                    statusBar()->showMessage(text, 10000);
                    return;
                }
                // The notice, with Undo update (C3-39).
                auto *notice = new QMessageBox(QMessageBox::Information, tr("Update scenarios"),
                                               text, QMessageBox::Close, this);
                notice->setObjectName(QStringLiteral("updateScenariosNotice"));
                notice->setAttribute(Qt::WA_DeleteOnClose);
                notice->setWindowModality(Qt::NonModal);
                auto *undo = notice->addButton(tr("&Undo update"), QMessageBox::ActionRole);
                undo->setObjectName(QStringLiteral("updateScenariosUndo"));
                const QString batch = done.batch;
                connect(undo, &QAbstractButton::clicked, this,
                        [this, path, batch, moved] { undoScenarioUpdate(path, batch, moved); });
                notice->show();
            });
    });
    dialog->open();
}

void SWMMVis::undoScenarioUpdate(const QString &path, const QString &batch,
                                 const QStringList &moved)
{
    // The window may have been opened again since the update: find the project by its file.
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || pw->isClosing() || pw->modelFilePath() != path) {
        statusBar()->showMessage(tr("Open %1 to undo the update.").arg(path), 10000);
        return;
    }
    if (!prepareWorkingCopyReplacement(pw))
        return;
    const bool movesOpen = moved.contains(service->state().status.scenario);
    const QPointer<SWMMVisProjectWindow> owner(pw);
    service->undoUpdate(
        batch, movesOpen, [this, owner, movesOpen, batch](const openswmmvis::history::Result &r) {
            if (!r.ok() || !owner)
                return; // the service reported the failure
            statusBar()->showMessage(
                tr("Undid the update: every scenario is back at its old head."), 8000);
            if (owner->followNotice()->batch() == batch)
                owner->followNotice()->hide();
            if (movesOpen)
                reloadProjectWindow(owner);
        });
}

void SWMMVis::combineInto()
{
    auto *pw = activeProjectWindow();
    ScenarioService *service = pw ? pw->scenarioService() : nullptr;
    if (!service || !service->isAvailable() || pw->isClosing() ||
        !prepareWorkingCopyReplacement(pw))
        return;
    // The draft is read after the refresh the save queued, so the dialog shows the saved state.
    const QPointer<SWMMVisProjectWindow> owner(pw);
    service->journalDraft([this, owner](const openswmmvis::history::Result &draft) {
        if (owner && !owner->isClosing())
            openCombineDialog(owner, draft.ok() ? draft.value : QString());
    });
}

void SWMMVis::openCombineDialog(SWMMVisProjectWindow *pw, const QString &draft)
{
    using namespace openswmmvis::history;
    using openswmmvis::ui::CombineIntoDialog;
    ScenarioService *service = pw->scenarioService();
    const State &state = service->state();
    if (!state.ok())
        return; // the service reported the read failure
    const QPointer<SWMMModelLayer> layer(pw->modelLayer());
    const auto engine = [layer]() -> SWMM_Engine { return layer ? layer->engine() : nullptr; };
    auto *model = new CombinePlanModel(this);
    model->setProject(state, engineObjectDescriber(engine), engineFlowUnits(engine()));

    // The open scenario goes into Baseline; from Baseline, the first other scenario comes in.
    const QString open = state.status.scenario;
    const QStringList names = model->scenarios();
    const QString target = names.contains(kUpdateSource) ? kUpdateSource : names.value(0);
    QString source = open;
    if (source.isEmpty() || source == target) {
        source.clear();
        for (const QString &name : names)
            if (name != target) {
                source = name;
                break;
            }
    }
    model->setPair(source, target);
    auto *dialog = new CombineIntoDialog(model, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    model->setParent(dialog);
    // Giving up returns to what was open: its scenario, or the revision it is on.
    const QString returnTo = open.isEmpty() ? state.status.baseRevisionId : open;
    dialog->setWorkingCopy(open.isEmpty() ? state.revisionLabel(state.status.baseRevisionId) : open,
                           state.status.dirty ? std::max(1, state.changedObjects()) : 0, draft);

    const QPointer<CombineIntoDialog> card(dialog);
    const QPointer<SWMMVisProjectWindow> owner(pw);
    auto switched = std::make_shared<bool>(false); // the working copy left returnTo
    auto ended = std::make_shared<bool>(false);
    auto generation = std::make_shared<int>(0);

    // Cancel, or a dialog closed while a combine was starting: back to what was open, discarding
    // the merge (C3-42).
    const auto giveUp = [this, owner, returnTo, switched, ended] {
        if (*ended || !*switched || !owner || owner->isClosing())
            return;
        *ended = true;
        owner->scenarioService()->switchTo(
            returnTo, SWMM_SCN_DISCARD, [this, owner, returnTo](const Result &r) {
                if (!r.ok() || !owner)
                    return; // the service reported the failure
                statusBar()->showMessage(
                    tr("Combine cancelled: the working copy is back on %1.").arg(returnTo), 8000);
                reloadProjectWindow(owner);
            });
    };

    // Where each side's value of a conflict came from: the newest revision on its line that
    // changed the object. Asked once per object and pair.
    auto asked = std::make_shared<QSet<QString>>();
    auto origins = std::make_shared<QHash<QString, QStringList>>();
    const auto askOrigins = [this, card, model, owner, asked, origins, generation] {
        if (!card || !owner)
            return;
        const MergeState &m = model->plan().merge;
        const int mine = *generation;
        for (const MergeConflict &c : m.conflicts) {
            const QString key = c.objectKind + QLatin1Char('\n') + c.objectId;
            if (asked->contains(key))
                continue;
            asked->insert(key);
            origins->insert(key, {QString(), QString()});
            const QString sides[2][2] = {{model->target(), m.ours}, {model->source(), m.theirs}};
            for (int at = 0; at < 2; ++at) {
                const QString kind = c.objectKind, id = c.objectId, scenario = sides[at][0];
                owner->scenarioService()->objectHistory(
                    kind, id, sides[at][1],
                    [this, card, model, origins, generation, mine, key, kind, id, scenario,
                     at](const QVector<QPair<QString, QString>> &entries) {
                        if (!card || mine != *generation)
                            return;
                        const State &now = model->state();
                        for (const auto &entry : entries) {
                            if (entry.second == QLatin1String("untouched"))
                                continue;
                            if (const Revision *r = now.revision(entry.first)) {
                                const QString who =
                                    r->agentSession.isEmpty()
                                        ? r->author
                                        : tr("%1 for %2").arg(r->agentSession, r->author);
                                (*origins)[key][at] =
                                    tr("%1 changed it in %2 (%3: %4).")
                                        .arg(scenario, now.revisionLabel(r->id), who,
                                             r->message.section(QLatin1Char('\n'), 0, 0));
                            }
                            break;
                        }
                        QStringList parts = origins->value(key);
                        parts.removeAll(QString());
                        card->setOrigin(kind, id, parts.join(QLatin1Char(' ')));
                    });
            }
        }
    };

    // Start the combine of the model's pair: switch to the target and merge. Once switched, a
    // new pair starts over from the merge, which the switch discards.
    const auto start = [this, card, model, owner, switched, generation, asked, askOrigins,
                        giveUp](int onDirty) {
        if (!card || !owner)
            return;
        const int mine = ++*generation;
        asked->clear();
        card->setBusy(true, tr("Switching the working copy to %1 and combining %2 into it…")
                                .arg(model->target(), model->source()));
        owner->scenarioService()->startCombine(model->source(), model->target(),
                                               *switched ? SWMM_SCN_DISCARD : onDirty,
                                               [card, model, switched, generation, mine, askOrigins,
                                                giveUp](const Result &r, const CombinePlan &plan) {
                                                   if (plan.switched)
                                                       *switched = true;
                                                   if (!card) {
                                                       giveUp();
                                                       return;
                                                   }
                                                   if (mine != *generation)
                                                       return;
                                                   card->setBusy(false);
                                                   model->setPlan(r, plan);
                                                   askOrigins();
                                               });
    };

    // The banner's answer about uncommitted changes, then the start.
    connect(dialog, &CombineIntoDialog::continueRequested, this, [this, card, owner, model, start] {
        if (!card || !owner)
            return;
        switch (card->uncommitted()) {
        case CombineIntoDialog::Uncommitted::Commit: {
            QString message = card->commitMessage();
            if (message.isEmpty())
                message = tr("Changes before combining into %1").arg(model->target());
            card->setBusy(true, tr("Committing the uncommitted changes…"));
            owner->scenarioService()->commit(message, [card, start](const Result &r) {
                if (!card)
                    return;
                card->setBusy(false);
                if (!r.ok())
                    return; // the service reported the failure
                card->setStarted();
                start(SWMM_SCN_REFUSE);
            });
            break;
        }
        case CombineIntoDialog::Uncommitted::Park:
            card->setStarted();
            start(SWMM_SCN_PARK);
            break;
        case CombineIntoDialog::Uncommitted::Discard:
            card->setStarted();
            start(SWMM_SCN_DISCARD);
            break;
        }
    });
    connect(model, &CombinePlanModel::checkNeeded, dialog, [card, start] {
        if (card && card->isStarted())
            start(SWMM_SCN_REFUSE);
    });

    connect(dialog, &CombineIntoDialog::combineRequested, this, [this, card, model, owner] {
        if (!card || !owner)
            return;
        const QString source = model->source(), target = model->target();
        card->setBusy(true, tr("Combining %1 into %2…").arg(source, target));
        owner->scenarioService()->finishCombine(
            model->answers(),
            [this, card, model, owner, source, target](const Result &r, const CombinePlan &done) {
                if (!card)
                    return;
                card->setBusy(false);
                if (!r.ok()) {
                    // The model did not load, or the engine refused: the note says why.
                    CombinePlan next = model->plan();
                    if (!done.merge.ours.isEmpty())
                        next.merge = done.merge;
                    model->setPlan(r, next);
                    return;
                }
                statusBar()->showMessage(tr("Combined %1 into %2.").arg(source, target), 10000);
                card->accept();
                if (owner)
                    reloadProjectWindow(owner);
            });
    });
    connect(dialog, &QDialog::rejected, this, giveUp);

    dialog->open();
    if (dialog->isStarted())
        start(SWMM_SCN_REFUSE);
}
