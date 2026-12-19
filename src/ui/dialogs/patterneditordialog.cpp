/**
 * @file      patterneditordialog.cpp
 * @brief     time patterns.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/patterneditordialog.h"
#include "plot/axisnumberformat.h"
#include "ui/util/usernotice.h"
#include "core/swmmidentifier.h"
#include "ui/theme/iconfactory.h"
#include "ui/theme/themehelpers.h"
#include "ui/dialogs/dialoglayoutpersistence.h"

#include "core/preferencesmanager.h"
#include "pattern/patternprovider.h"
#include "pattern/patternregistry.h"
#include "pattern/patternundocommands.h"
#include "ui/panels/patternfactortablemodel.h"
#include "ui/widgets/chartaxisformatcontroller.h"
#include "ui/widgets/interactivechartview.h"
#include "ui/widgets/patterneditchartview.h"
#include "ui/util/tableclipboard.h"
#include "ui/editors/dataobjectdraftsession.h"
#include "ui/editors/dataobjectstructureedit.h"

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QCategoryAxis>
#include <QChart>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelection>
#include <QItemSelectionModel>
#include <QInputDialog>
#include <QLabel>
#include <QLegend>
#include <QLineEdit>
#include <QLineSeries>
#include <QListView>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScatterSeries>
#include <QSettings>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QStatusBar>
#include <QStringList>
#include <QSvgGenerator>
#include <QTableView>
#include <QToolButton>
#include <QUndoStack>
#include <QValueAxis>
#include <QVBoxLayout>

#include <algorithm>

#include <openswmm/engine/openswmm_tables.h>

namespace openswmmvis::ui
{

using openswmmvis::pattern::PatternProvider;
using openswmmvis::pattern::PatternRegistry;
using openswmmvis::pattern::PatternType;

namespace
{

/**
 * @brief Translate the editor label and expected slot count for a pattern type.
 * @param t Monthly, Daily, Hourly or Weekend enum; unknown values have no fallback label.
 * @return Owned translated label, or empty for an unrecognized type; no provider mutation.
 */
QString typeLabel(PatternType t)
{
    switch (t) {
    case PatternType::Monthly:
        return QObject::tr("Monthly (12 factors)");
    case PatternType::Daily:
        return QObject::tr("Daily (7 factors)");
    case PatternType::Hourly:
        return QObject::tr("Hourly (24 factors, weekday)");
    case PatternType::Weekend:
        return QObject::tr("Weekend (24 factors)");
    }
    return {};
}

/*! Put \p target into \p live (the registry mirrors it to the engine), read
 *  the engine back and say whether the model kept it. Used by Apply, its undo
 *  / redo, and to restore a deleted pattern when Undo brings it back. */
bool writePattern(PatternRegistry *registry, PatternProvider *live,
                  const PatternProvider::Params &target)
{
    if (!live->setParams(target))
        return false;
    if (void *engine = registry->engineHandle())
        registry->loadFromEngine(engine, live->name()); // what the model holds now
    return live->params().sameAs(target, 1e-9);
}
} // namespace

// ─────────────────────────────────────────────────────────────────────────────
// Construction
// ─────────────────────────────────────────────────────────────────────────────

PatternEditorDialog::PatternEditorDialog(PatternRegistry *registry, QUndoStack *undoStack,
                                         QWidget *parent)
    : QDialog(parent, openswmmvis::ui::floatingPanelFlags()), m_registry(registry),
      m_undoStack(undoStack)
{
    setWindowTitle(tr("Time Pattern Editor"));
    resize(900, 520);

    buildUi_();
    buildCreateCard_();
    if (m_createCard)
        m_createCard->hide(); // hidden by default; Edit mode.

    if (m_registry) {
        connect(m_registry, &PatternRegistry::providerAdded, this,
                &PatternEditorDialog::onProviderAdded_);
        connect(m_registry, &PatternRegistry::providerAboutToBeRemoved, this,
                &PatternEditorDialog::onProviderRemoved_);
        connect(m_registry, &PatternRegistry::providerRenamed, this,
                &PatternEditorDialog::onProviderRenamed_);
    }
    // Edits reach the model at Apply (the registry mirrors each applied change
    // to the engine), so closing writes nothing.

    rebuildListModel_();
    // Pre-select the first pattern if any exist (use the proxy index so the
    // selection model receives the same index type currentIndex() returns).
    if (m_listProxy && m_listProxy->rowCount() > 0) {
        m_listView->setCurrentIndex(m_listProxy->index(0, 0));
    } else if (m_listModel->rowCount() > 0) {
        m_listView->setCurrentIndex(m_listModel->index(0, 0));
    } else {
        bindProvider_(nullptr);
    }

    // Iteration 2 (D2) — geometry/splitter persistence moved to the
    // app-wide DialogLayoutWatcher (naming below); restoreDialogSettings_
    // still restores the plot-style toggles.
    setObjectName(QStringLiteral("PatternEditorDialog"));
    if (m_splitter)
        m_splitter->setObjectName(QStringLiteral("main"));
    restoreDialogSettings_();
    setAccessibleDescription(tr("Changes are held until you choose Apply. Apply writes them to "
                                "the model as one step you can undo."));
    if (m_table)
        m_table->setAccessibleName(tr("Pattern values"));
    if (m_listView)
        m_listView->setAccessibleName(tr("Pattern objects"));
    if (m_chartView)
        m_chartView->setAccessibleName(tr("Pattern preview"));
    if (registry)
        connect(registry, &QObject::destroyed, this, &PatternEditorDialog::invalidateContext);
    // Registries outlive an engine reload; their owning layer announces the
    // close before any cached engine handle becomes invalid.
    if (registry && registry->parent() &&
        registry->parent()->metaObject()->indexOfSignal("engineAboutToClose()") >= 0)
        connect(registry->parent(), SIGNAL(engineAboutToClose()), this, SLOT(invalidateContext()));
    if (undoStack)
        connect(undoStack, &QObject::destroyed, this, &PatternEditorDialog::invalidateContext);
}

PatternEditorDialog::~PatternEditorDialog() = default;

void PatternEditorDialog::invalidateContext()
{
    if (!m_contextValid)
        return;
    m_contextValid = false;
    setEnabled(false);
    if (m_registry)
        m_registry->disconnect(this);
    m_registry.clear();
    m_undoStack.clear();
    bindProvider_(nullptr);
    if (m_chartView)
        m_chartView->setUndoStack(nullptr);
    if (m_listModel)
        m_listModel->clear();
    reject();
}

PatternEditorDialog *PatternEditorDialog::createNew(PatternRegistry *registry,
                                                    QUndoStack *undoStack, QWidget *parent)
{
    auto *dlg = new PatternEditorDialog(registry, undoStack, parent);
    dlg->onNewClicked_();
    dlg->setWindowTitle(tr("New Time Pattern"));
    return dlg;
}

void PatternEditorDialog::openForPattern(const QString &name)
{
    show();
    raise();
    activateWindow();
    if (!m_registry || name.isEmpty())
        return;
    auto *p = m_registry->findByName(name);
    if (p) {
        if (m_mode == Mode::CreateNew)
            onCancelCreateClicked_();
        selectProviderInList_(p);
    }
}

QString PatternEditorDialog::pickPattern(PatternRegistry *registry, QUndoStack *undoStack,
                                         const QString &initialName, QWidget *parent)
{
    if (!registry)
        return {};

    PatternEditorDialog dlg(registry, undoStack, parent);
    dlg.setModal(true);
    if (initialName.isEmpty()) {
        // CreateNew — mirror createNew()'s setup without WA_DeleteOnClose.
        dlg.onNewClicked_();
        dlg.setWindowTitle(tr("New Time Pattern"));
    } else {
        dlg.setWindowTitle(tr("Edit Time Pattern"));
        if (auto *p = registry->findByName(initialName))
            dlg.selectProviderInList_(p);
    }
    dlg.exec();

    auto *p = dlg.currentProvider();
    return p ? p->name() : QString();
}

PatternProvider *PatternEditorDialog::currentProvider() const noexcept
{
    return m_current.data();
}

// ─────────────────────────────────────────────────────────────────────────────
// UI assembly
// ─────────────────────────────────────────────────────────────────────────────

void PatternEditorDialog::buildUi_()
{
    auto *outer = new QVBoxLayout(this);

    // Edits go to a draft copy of each pattern; the model changes at Apply.
    m_draftUndo = new QUndoStack(this);
    m_session = new DataObjectDraftSession({{}, // every edit goes to the draft at once
                                            [this] { return dirtyCount_(); },
                                            [this](QString *why) { return applyDrafts_(why); },
                                            [this] { revertDrafts_(); }},
                                           this);
    if (m_registry) // the registry belongs to the model layer
        m_session->setModel(m_registry->parent()); // Save / Run / Close ask about drafts
    connect(m_draftUndo, &QUndoStack::indexChanged, m_session, &DataObjectDraftSession::noteEdited);
    connect(m_session, &DataObjectDraftSession::changed, this,
            &PatternEditorDialog::refreshDraftMarks_);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->setHandleWidth(6);
    outer->addWidget(m_splitter, /*stretch=*/1);

    // ── Left pane: patterns list + search + CRUD buttons ────────────────────
    {
        auto *leftHost = new QWidget(m_splitter);
        auto *leftLay = new QVBoxLayout(leftHost);
        leftLay->setContentsMargins(8, 8, 8, 8);
        leftLay->addWidget(new QLabel(tr("Patterns"), leftHost));

        m_searchEdit = new QLineEdit(leftHost);
        m_searchEdit->setPlaceholderText(tr("Search patterns…"));
        m_searchEdit->setClearButtonEnabled(true);
        m_searchEdit->setToolTip(tr("Filter the list by case-insensitive name substring."));
        leftLay->addWidget(m_searchEdit);

        m_listModel = new QStandardItemModel(this);
        m_listProxy = new QSortFilterProxyModel(this);
        m_listProxy->setSourceModel(m_listModel);
        m_listProxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
        m_listProxy->setFilterKeyColumn(0);

        m_listView = new QListView(leftHost);
        // Inline rename via SelectedClicked / F2; itemChanged routes through
        // the registry (replaces the old QInputDialog rename prompt).
        m_listView->setEditTriggers(QAbstractItemView::SelectedClicked |
                                    QAbstractItemView::EditKeyPressed);
        m_listView->setSelectionMode(QAbstractItemView::SingleSelection);
        m_listView->setUniformItemSizes(true);
        m_listView->setContextMenuPolicy(Qt::CustomContextMenu);
        m_listView->setModel(m_listProxy);
        leftLay->addWidget(m_listView, /*stretch=*/1);

        connect(m_listView->selectionModel(), &QItemSelectionModel::currentChanged, this,
                [this](const QModelIndex &, const QModelIndex &) { onListSelectionChanged_(); });
        connect(m_listView, &QListView::customContextMenuRequested, this,
                &PatternEditorDialog::onListContextMenu_);
        connect(m_searchEdit, &QLineEdit::textChanged, this,
                &PatternEditorDialog::onSearchTextChanged_);
        connect(m_listModel, &QStandardItemModel::itemChanged, this,
                &PatternEditorDialog::onListItemRenamed_);

        // CRUD buttons row.
        auto *crudRow = new QHBoxLayout();
        m_newBtn = new QPushButton(openswmmvis::ui::IconFactory::icon(QStringLiteral("Add")),
                                   tr("New"), leftHost);
        m_duplicateBtn =
            new QPushButton(openswmmvis::ui::IconFactory::icon(QStringLiteral("Duplicate")),
                            tr("Duplicate"), leftHost);
        m_renameBtn = new QPushButton(openswmmvis::ui::IconFactory::icon(QStringLiteral("Rename")),
                                      tr("Rename"), leftHost);
        m_deleteBtn = new QPushButton(openswmmvis::ui::IconFactory::icon(QStringLiteral("Delete")),
                                      tr("Delete"), leftHost);
        m_newBtn->setToolTip(tr("Create a new time pattern."));
        m_duplicateBtn->setToolTip(tr("Clone the selected pattern under a new name."));
        m_renameBtn->setToolTip(tr("Rename the selected pattern."));
        m_deleteBtn->setToolTip(tr("Delete the selected pattern."));
        connect(m_newBtn, &QPushButton::clicked, this, &PatternEditorDialog::onNewClicked_);
        connect(m_duplicateBtn, &QPushButton::clicked, this,
                &PatternEditorDialog::onDuplicateClicked_);
        connect(m_renameBtn, &QPushButton::clicked, this, &PatternEditorDialog::onRenameClicked_);
        connect(m_deleteBtn, &QPushButton::clicked, this, &PatternEditorDialog::onDeleteClicked_);
        crudRow->addWidget(m_newBtn);
        crudRow->addWidget(m_duplicateBtn);
        crudRow->addStretch(1);
        crudRow->addWidget(m_renameBtn);
        crudRow->addWidget(m_deleteBtn);
        leftLay->addLayout(crudRow);

        m_splitter->addWidget(leftHost);
    }

    // ── Center pane: factor table + normalize controls + status ─────────────
    {
        auto *centerHost = new QWidget(m_splitter);
        auto *centerLay = new QVBoxLayout(centerHost);
        centerLay->setContentsMargins(8, 8, 8, 8);

        m_typeLabel = new QLabel(centerHost);
        m_typeLabel->setStyleSheet(openswmmvis::ui::theme::hintStyle());
        centerLay->addWidget(m_typeLabel);

        m_table = new QTableView(centerHost);
        m_tableModel = new PatternFactorTableModel(this);
        m_tableModel->setUndoStack(m_draftUndo); // cell edits undo in the editor
        m_table->setModel(m_tableModel);
        m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
        m_table->horizontalHeader()->setSectionsClickable(false);
        m_table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        m_table->verticalHeader()->setDefaultSectionSize(22);
        m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_table->setAlternatingRowColors(true);
        TableClipboard::Options clipboard;
        clipboard.undoStack = m_draftUndo; // one paste, one undo step
        openswmmvis::ui::TableClipboard::install(m_table, clipboard);
        centerLay->addWidget(m_table, /*stretch=*/1);

        // Normalize row.
        auto *normRow = new QHBoxLayout();
        // Draft edits undo here, step by step; Apply is one step on the
        // project's undo stack.
        for (const bool undo : {true, false}) {
            QAction *action = undo ? m_draftUndo->createUndoAction(this, tr("Undo"))
                                   : m_draftUndo->createRedoAction(this, tr("Redo"));
            action->setIcon(openswmmvis::ui::IconFactory::icon(undo ? QStringLiteral("Undo")
                                                                    : QStringLiteral("Redo")));
            action->setShortcut(undo ? QKeySequence::Undo : QKeySequence::Redo);
            action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            addAction(action);
            auto *button = new QToolButton(centerHost);
            button->setDefaultAction(action);
            button->setToolButtonStyle(Qt::ToolButtonIconOnly);
            normRow->addWidget(button);
        }
        normRow->addWidget(new QLabel(tr("Normalize to sum ="), centerHost));
        m_normalizeTargetSpin = new QDoubleSpinBox(centerHost);
        m_normalizeTargetSpin->setDecimals(4);
        m_normalizeTargetSpin->setRange(0.0001, 1.0e9);
        m_normalizeTargetSpin->setValue(1.0);
        m_normalizeTargetSpin->setSingleStep(0.1);
        normRow->addWidget(m_normalizeTargetSpin);
        normRow->addStretch(1);
        m_normalizeBtn = new QPushButton(tr("Normalize"), centerHost);
        m_normalizeBtn->setToolTip(
            tr("Rescale every factor so that all factors sum to the target value."));
        connect(m_normalizeBtn, &QPushButton::clicked, this,
                &PatternEditorDialog::onNormalizeClicked_);
        normRow->addWidget(m_normalizeBtn);
        centerLay->addLayout(normRow);

        m_splitter->addWidget(centerHost);
    }

    // ── Right pane: step-line preview + plot toolbar ────────────────────────
    {
        auto *rightHost = new QWidget(m_splitter);
        auto *rightLay = new QVBoxLayout(rightHost);
        rightLay->setContentsMargins(0, 0, 0, 0);
        rightLay->setSpacing(2);

        m_chart = new QChart();
        m_chart->setBackgroundRoundness(0);
        m_chart->legend()->hide();
        m_chart->setMargins(QMargins(8, 8, 8, 8));

        m_lineSeries = new QLineSeries(m_chart);
        m_lineSeries->setName(tr("Factor"));
        m_chart->addSeries(m_lineSeries);

        m_scatterSeries = new QScatterSeries(m_chart);
        m_scatterSeries->setName(tr("Slot"));
        m_scatterSeries->setMarkerSize(7.0);
        m_chart->addSeries(m_scatterSeries);

        m_xAxis = new QCategoryAxis(m_chart);
        m_xAxis->setLabelsPosition(QCategoryAxis::AxisLabelsPositionOnValue);
        m_chart->addAxis(m_xAxis, Qt::AlignBottom);
        // Qt Charts would cut each label to its equal share of the axis (width / (labels + 1),
        // Qt 6.9 horizontalaxis.cpp), far less than the room between them; relabelXAxis_()
        // keeps whole labels apart instead, for the plot width and zoom.
        m_xAxis->setTruncateLabels(false);
        connect(m_chart, &QChart::plotAreaChanged, this, [this] { relabelXAxis_(); });
        connect(m_xAxis, &QValueAxis::rangeChanged, this, [this] { relabelXAxis_(); });
        m_lineSeries->attachAxis(m_xAxis);
        m_scatterSeries->attachAxis(m_xAxis);

        m_yAxis = new QValueAxis(m_chart);
        openswmmvis::plot::applyAxisNumberFormat(m_yAxis,
                                                 PreferencesManager::instance()->plotYAxisFormat());
        openswmmvis::plot::followRoundTicks(m_yAxis);
        m_yAxis->setTitleText(tr("Factor"));
        m_chart->addAxis(m_yAxis, Qt::AlignLeft);
        m_lineSeries->attachAxis(m_yAxis);
        m_scatterSeries->attachAxis(m_yAxis);

        // Per-chart axis number format (decimals / sig figs / custom printf),
        // editable via the plot context menu's "Chart Properties…" entry.
        m_axisFmt = new ChartAxisFormatController(m_chart, this);

        // PatternEditChartView extends InteractiveChartView with vertex-drag
        // editing (vertical = factor edit; horizontal = adjacent-slot swap).
        // The chart, axes, and line/scatter series are owned by the dialog;
        // the chart view adds a selection-highlight overlay and routes mouse
        // events. All mutations flow through the bound PatternProvider (MVC).
        m_chartView = new PatternEditChartView(m_chart, m_lineSeries, rightHost);
        m_chartView->setRenderHint(QPainter::Antialiasing, true);
        m_chartView->setMinimumHeight(200);
        m_chartView->setUndoStack(m_draftUndo); // drags undo in the editor, on the draft

        // Plot toolbar — same affordance set as the Unit Hydrograph editor's
        // preview pane (zoom in/out, pan, extent, copy, export, style).
        auto *plotTools = new QHBoxLayout;
        plotTools->setContentsMargins(2, 2, 2, 0);
        plotTools->setSpacing(2);

        auto makePlotBtn = [rightHost](const QString &iconAlias, const QString &tip) {
            auto *b = new QToolButton(rightHost);
            // IconFactory (not a raw resource path) so the glyph recolors
            // with the theme like every other dialog toolbar.
            b->setIcon(openswmmvis::ui::IconFactory::icon(iconAlias));
            b->setToolTip(tip);
            b->setAccessibleName(tip);
            b->setToolButtonStyle(Qt::ToolButtonIconOnly);
            b->setAutoRaise(true);
            b->setIconSize({20, 20});
            return b;
        };
        auto *selectBtn = makePlotBtn(QStringLiteral("Select"), tr("Select / hover mode"));
        selectBtn->setCheckable(true);
        selectBtn->setChecked(true);
        auto *panBtn = makePlotBtn(QStringLiteral("Move"), tr("Pan mode (drag the chart)"));
        panBtn->setCheckable(true);
        auto *zoomInBtn =
            makePlotBtn(QStringLiteral("ZoomIn"), tr("Zoom in (also: scroll wheel up)"));
        zoomInBtn->setCheckable(true);
        auto *zoomOutBtn =
            makePlotBtn(QStringLiteral("ZoomOut"), tr("Zoom out (also: scroll wheel down)"));
        zoomOutBtn->setCheckable(true);

        // Single-selection mode group so only one tool is active at a time.
        auto *modeGroup = new QButtonGroup(this);
        modeGroup->setExclusive(true);
        modeGroup->addButton(selectBtn);
        modeGroup->addButton(panBtn);
        modeGroup->addButton(zoomInBtn);
        modeGroup->addButton(zoomOutBtn);

        auto *extentBtn =
            makePlotBtn(QStringLiteral("Extent"), tr("Zoom to extent — reset to full range"));
        auto *copyBtn = makePlotBtn(QStringLiteral("Copy"), tr("Copy chart to clipboard (PNG)"));
        auto *exportBtn =
            makePlotBtn(QStringLiteral("ExportImage"), tr("Export chart… (PNG or SVG)"));
        auto *styleBtn = makePlotBtn(QStringLiteral("PlotStyle"),
                                     tr("Plot style — markers and step/smooth toggle"));

        using Mode = InteractiveChartView::Mode;
        connect(selectBtn, &QToolButton::clicked, this, [this] {
            if (m_chartView)
                m_chartView->setMode(Mode::Select);
        });
        connect(panBtn, &QToolButton::clicked, this, [this] {
            if (m_chartView)
                m_chartView->setMode(Mode::Pan);
        });
        connect(zoomInBtn, &QToolButton::clicked, this, [this] {
            if (m_chartView)
                m_chartView->setMode(Mode::ZoomIn);
        });
        connect(zoomOutBtn, &QToolButton::clicked, this, [this] {
            if (m_chartView)
                m_chartView->setMode(Mode::ZoomOut);
        });
        // Reflect mode changes driven from the chart itself (right-click,
        // wheel, keyboard) into the toolbar buttons.
        connect(m_chartView, &InteractiveChartView::modeChanged, this,
                [selectBtn, panBtn, zoomInBtn, zoomOutBtn](Mode m) {
                    QToolButton *target = nullptr;
                    switch (m) {
                    case Mode::Select:
                        target = selectBtn;
                        break;
                    case Mode::Pan:
                        target = panBtn;
                        break;
                    case Mode::ZoomIn:
                        target = zoomInBtn;
                        break;
                    case Mode::ZoomOut:
                        target = zoomOutBtn;
                        break;
                    }
                    if (target)
                        target->setChecked(true);
                });
        connect(extentBtn, &QToolButton::clicked, this, [this] {
            if (m_chartView)
                m_chartView->resetZoom();
            refreshChart_();
        });
        connect(copyBtn, &QToolButton::clicked, this, &PatternEditorDialog::onCopyChartClicked_);
        connect(exportBtn, &QToolButton::clicked, this,
                &PatternEditorDialog::onExportChartClicked_);
        connect(styleBtn, &QToolButton::clicked, this, [this, styleBtn] {
            onShowPlotStyleMenu_(styleBtn->mapToGlobal(QPoint(0, styleBtn->height())));
        });
        connect(m_chartView, &InteractiveChartView::chartContextMenuRequested, this,
                &PatternEditorDialog::onShowPlotStyleMenu_);

        // Edit-points toggle — vertical drag edits the factor; horizontal
        // drag swaps adjacent slots. Mutually exclusive with Pan/Zoom modes.
        auto *editBtn =
            makePlotBtn(QStringLiteral("SelectEdit"),
                        tr("Edit vertices — vertical drag = factor; horizontal drag = swap slots"));
        editBtn->setCheckable(true);
        connect(editBtn, &QToolButton::toggled, this, [this, selectBtn](bool on) {
            if (!m_chartView)
                return;
            m_chartView->setEditMode(on ? PatternEditChartView::EditMode::EditPoints
                                        : PatternEditChartView::EditMode::None);
            if (on) {
                // Park the base mode at Select so Pan/Zoom don't
                // compete with vertex picking. selectBtn is in the
                // mode group; setChecked auto-unchecks Pan/ZoomIn/Out.
                m_chartView->setMode(InteractiveChartView::Mode::Select);
                selectBtn->setChecked(true);
            }
        });

        plotTools->addWidget(selectBtn);
        plotTools->addWidget(panBtn);
        plotTools->addWidget(zoomInBtn);
        plotTools->addWidget(zoomOutBtn);
        plotTools->addSpacing(8);
        plotTools->addWidget(editBtn);
        plotTools->addSpacing(8);
        plotTools->addWidget(extentBtn);
        plotTools->addSpacing(8);
        plotTools->addWidget(copyBtn);
        plotTools->addWidget(exportBtn);
        plotTools->addSpacing(8);
        plotTools->addWidget(styleBtn);
        plotTools->addStretch(1);
        rightLay->addLayout(plotTools);
        rightLay->addWidget(m_chartView, /*stretch=*/1);

        // MVC chart->table selection sync. Dialog mediates between the two
        // views (selection state is not part of the provider model).
        connect(m_chartView, &PatternEditChartView::selectionChanged, this,
                [this](const QVector<int> &indices) {
                    if (m_suppressTableSelectionSync)
                        return;
                    if (!m_table || !m_table->selectionModel() || !m_tableModel)
                        return;
                    m_suppressChartSelectionSync = true;
                    auto *sel = m_table->selectionModel();
                    sel->clearSelection();
                    for (int row : indices) {
                        if (row < 0 || row >= m_tableModel->rowCount())
                            continue;
                        const QModelIndex tl = m_tableModel->index(row, 0);
                        const QModelIndex br =
                            m_tableModel->index(row, m_tableModel->columnCount() - 1);
                        sel->select(QItemSelection(tl, br), QItemSelectionModel::Select);
                    }
                    if (!indices.isEmpty())
                        m_table->scrollTo(m_tableModel->index(indices.first(), 0),
                                          QAbstractItemView::EnsureVisible);
                    m_suppressChartSelectionSync = false;
                });

        m_splitter->addWidget(rightHost);
    }

    // Splitter weights — list narrow, table mid, chart wide.
    m_splitter->setStretchFactor(0, 1);
    m_splitter->setStretchFactor(1, 2);
    m_splitter->setStretchFactor(2, 3);

    // ── Apply / Revert / Close ──────────────────────────────────────────────
    // Close is wired to close() rather than accept()/reject(): on Qt >= 6.3
    // done() bypasses closeEvent(), which is where saveDialogSettings_() runs.
    // Not the default button — Enter in a factor cell must never dismiss the
    // editor.
    auto *footer = new DataObjectDraftFooter(m_session, this);
    footer->setObjectName(QStringLiteral("pattern_draftFooter"));
    footer->setContentsMargins(8, 6, 8, 6); // outer runs at 0 margins
    footer->closeButton()->setObjectName(QStringLiteral("pattern_closeBtn"));
    connect(footer, &DataObjectDraftFooter::closeRequested, this, &QDialog::close);
    outer->addWidget(footer);

    // ── Status bar ──────────────────────────────────────────────────────────
    m_status = new QStatusBar(this);
    m_sumLabel = new QLabel(m_status);
    m_status->addPermanentWidget(m_sumLabel);
    outer->addWidget(m_status);

    // Table->chart selection sync. Wired here so both widgets are alive.
    if (m_table && m_table->selectionModel() && m_chartView) {
        connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                [this](const QItemSelection &, const QItemSelection &) {
                    if (m_suppressChartSelectionSync)
                        return;
                    if (!m_chartView || !m_table->selectionModel())
                        return;
                    QVector<int> rows;
                    for (const auto &idx : m_table->selectionModel()->selectedRows())
                        rows.push_back(idx.row());
                    std::sort(rows.begin(), rows.end());
                    m_suppressTableSelectionSync = true;
                    m_chartView->setSelection(rows);
                    m_suppressTableSelectionSync = false;
                });
    }
}

void PatternEditorDialog::buildCreateCard_()
{
    auto *outer = qobject_cast<QVBoxLayout *>(layout());
    if (!outer)
        return;

    m_createCard = new QFrame(this);
    m_createCard->setFrameShape(QFrame::StyledPanel);
    m_createCard->setObjectName(QStringLiteral("patternCreateCard"));

    auto *cardLay = new QVBoxLayout(m_createCard);
    cardLay->setContentsMargins(12, 8, 12, 8);

    auto *row1 = new QHBoxLayout();
    row1->addWidget(new QLabel(tr("Name:"), m_createCard));
    m_nameEdit = new QLineEdit(m_createCard);
    m_nameEdit->setPlaceholderText(tr("Pattern name (required)"));
    row1->addWidget(m_nameEdit, /*stretch=*/1);
    cardLay->addLayout(row1);

    m_nameValidationLabel = new QLabel(m_createCard);
    m_nameValidationLabel->setStyleSheet(openswmmvis::ui::theme::errorTextStyle());
    m_nameValidationLabel->hide();
    cardLay->addWidget(m_nameValidationLabel);

    auto *row2 = new QHBoxLayout();
    row2->addWidget(new QLabel(tr("Type:"), m_createCard));
    m_typeCombo = new QComboBox(m_createCard);
    m_typeCombo->addItem(tr("Monthly (12)"), int(PatternType::Monthly));
    m_typeCombo->addItem(tr("Daily (7)"), int(PatternType::Daily));
    m_typeCombo->addItem(tr("Hourly (24)"), int(PatternType::Hourly));
    m_typeCombo->addItem(tr("Weekend (24)"), int(PatternType::Weekend));
    row2->addWidget(m_typeCombo);
    row2->addStretch(1);
    m_cancelCreateBtn = new QPushButton(tr("Cancel"), m_createCard);
    row2->addWidget(m_cancelCreateBtn);
    m_createBtn = new QPushButton(tr("Create"), m_createCard);
    m_createBtn->setDefault(true);
    m_createBtn->setEnabled(false);
    row2->addWidget(m_createBtn);
    cardLay->addLayout(row2);

    outer->insertWidget(0, m_createCard);

    connect(m_nameEdit, &QLineEdit::textChanged, this,
            &PatternEditorDialog::onCreateNewNameChanged_);
    connect(m_createBtn, &QPushButton::clicked, this, &PatternEditorDialog::onCreateNewSubmit_);
    connect(m_cancelCreateBtn, &QPushButton::clicked, this,
            &PatternEditorDialog::onCancelCreateClicked_);
}

// ─────────────────────────────────────────────────────────────────────────────
// List + provider binding
// ─────────────────────────────────────────────────────────────────────────────

void PatternEditorDialog::rebuildListModel_()
{
    m_listModel->clear();
    m_listModel->setHorizontalHeaderLabels({tr("Patterns")});
    if (!m_registry)
        return;
    for (PatternProvider *p : m_registry->providers()) {
        auto *item = new QStandardItem(p->name());
        item->setData(QVariant::fromValue(reinterpret_cast<quintptr>(p)), Qt::UserRole + 1);
        const QString sub = tr("  ·  %1").arg(typeLabel(p->type()));
        item->setToolTip(p->name() + sub);
        m_listModel->appendRow(item);
    }
}

void PatternEditorDialog::selectProviderInList_(PatternProvider *p)
{
    if (!p)
        return;
    for (int r = 0; r < m_listModel->rowCount(); ++r) {
        const auto srcIdx = m_listModel->index(r, 0);
        auto *item = m_listModel->itemFromIndex(srcIdx);
        if (!item)
            continue;
        const auto ptr =
            reinterpret_cast<PatternProvider *>(item->data(Qt::UserRole + 1).value<quintptr>());
        if (ptr == p) {
            if (m_listProxy && !m_listProxy->mapFromSource(srcIdx).isValid())
                m_searchEdit->clear();
            const QModelIndex proxyIdx = m_listProxy ? m_listProxy->mapFromSource(srcIdx) : srcIdx;
            if (proxyIdx.isValid())
                m_listView->setCurrentIndex(proxyIdx);
            return;
        }
    }
}

void PatternEditorDialog::onListSelectionChanged_()
{
    if (!m_contextValid)
        return;
    const QModelIndex proxyIdx = m_listView->currentIndex();
    const QModelIndex srcIdx =
        (m_listProxy && proxyIdx.isValid()) ? m_listProxy->mapToSource(proxyIdx) : proxyIdx;
    PatternProvider *p = nullptr;
    if (srcIdx.isValid()) {
        auto *item = m_listModel->itemFromIndex(srcIdx);
        if (item) {
            p = reinterpret_cast<PatternProvider *>(item->data(Qt::UserRole + 1).value<quintptr>());
        }
    }
    bindProvider_(p);
}

void PatternEditorDialog::bindProvider_(PatternProvider *p)
{
    if (!m_contextValid)
        p = nullptr;
    if (m_current == p && p) {
        // Same provider — refresh chart from current state.
        refreshChart_();
        updateStatusBar_();
        return;
    }
    for (const auto &c : std::as_const(m_bindConnections))
        disconnect(c);
    m_bindConnections.clear();
    m_current = QPointer<PatternProvider>(p);
    m_edited = copyFor_(p); // the table, chart and Normalize edit the draft
    PatternProvider *e = m_edited.data();

    if (m_tableModel)
        m_tableModel->setProvider(e);
    if (m_chartView)
        m_chartView->setProvider(e);

    if (m_typeLabel) {
        m_typeLabel->setText(e ? typeLabel(e->type()) : tr("(no pattern selected)"));
    }
    if (m_normalizeBtn)
        m_normalizeBtn->setEnabled(p != nullptr);
    if (m_normalizeTargetSpin)
        m_normalizeTargetSpin->setEnabled(p != nullptr);
    if (m_renameBtn)
        m_renameBtn->setEnabled(p != nullptr);
    if (m_duplicateBtn)
        m_duplicateBtn->setEnabled(p != nullptr);
    if (m_deleteBtn)
        m_deleteBtn->setEnabled(p != nullptr);

    if (e) {
        m_bindConnections << connect(e, &PatternProvider::factorChanged, this,
                                     &PatternEditorDialog::onProviderFactorChanged_)
                          << connect(e, &PatternProvider::factorsChanged, this,
                                     &PatternEditorDialog::onProviderFactorsChanged_)
                          << connect(e, &PatternProvider::typeChanged, this,
                                     &PatternEditorDialog::onProviderTypeChanged_)
                          << connect(e, &PatternProvider::mutationRejected, this,
                                     &PatternEditorDialog::onMutationRejected_);
    }

    refreshChart_();
    updateStatusBar_();
}

// ─────────────────────────────────────────────────────────────────────────────
// Chart + status
// ─────────────────────────────────────────────────────────────────────────────

void PatternEditorDialog::refreshChart_()
{
    if (!m_lineSeries || !m_scatterSeries || !m_xAxis || !m_yAxis)
        return;

    m_lineSeries->clear();
    m_scatterSeries->clear();
    m_xLabelStep = 0; // rebuild the labels
    relabelXAxis_();

    if (!m_edited || m_edited->factorCount() == 0) {
        m_xAxis->setRange(0.0, 1.0);
        m_yAxis->setRange(0.0, 1.0);
        return;
    }

    const int n = m_edited->factorCount();
    double maxV = 0.0;

    if (m_smoothPreview) {
        // Smooth mode: one point per slot at the slot center.
        for (int i = 0; i < n; ++i) {
            const double v = m_edited->factor(i);
            m_lineSeries->append(i + 0.5, v);
            maxV = std::max(maxV, v);
        }
    } else {
        // Step-line mode: emit (i, f_i) and (i+1, f_i) so each slot draws as
        // a unit-wide horizontal segment. 2·N points total.
        for (int i = 0; i < n; ++i) {
            const double v = m_edited->factor(i);
            m_lineSeries->append(double(i), v);
            m_lineSeries->append(double(i + 1), v);
            maxV = std::max(maxV, v);
        }
    }

    if (m_markersOn) {
        for (int i = 0; i < n; ++i)
            m_scatterSeries->append(i + 0.5, m_edited->factor(i));
    }
    m_scatterSeries->setVisible(m_markersOn);

    m_xAxis->setRange(0.0, double(n));
    m_yAxis->setRange(0.0, std::max(1.0, maxV * 1.1));
}

void PatternEditorDialog::relabelXAxis_()
{
    if (!m_xAxis || !m_chart)
        return;
    const int n = m_edited ? m_edited->factorCount() : 0;
    const bool hours = m_edited && (m_edited->type() == PatternType::Hourly ||
                                    m_edited->type() == PatternType::Weekend);
    // Hour boundaries k apart (00:00..24:00), or the names of every k-th slot.
    const auto labelsFor = [n, hours, this](int k) {
        QList<std::pair<QString, double>> out;
        if (hours) {
            for (int h = 0; h <= n; h += k)
                out.append({QStringLiteral("%1:00").arg(h, 2, 10, QLatin1Char('0')), double(h)});
        } else {
            for (int i = 0; i < n; i += k)
                out.append({PatternProvider::rowLabel(m_edited->type(), i), i + 0.5});
        }
        return out;
    };
    // Labels k slots apart sit plotWidth * k / span px apart: take the smallest step at which
    // the widest label and 8 px (Qt's 4 px label padding each side) fit, at the current zoom.
    const QFontMetricsF metrics(m_xAxis->labelsFont());
    const double pxPerSlot =
        m_chart->plotArea().width() / std::max(1e-9, m_xAxis->max() - m_xAxis->min());
    int step = 12;
    for (int k : {1, 2, 3, 4, 6, 12}) {
        double widest = 0.0;
        for (const auto &label : labelsFor(k))
            widest = std::max(widest, metrics.horizontalAdvance(label.first));
        if (widest + 8.0 <= pxPerSlot * k) {
            step = k;
            break;
        }
    }
    if (n > 0 && step == m_xLabelStep && n == m_xLabelSlots)
        return;
    m_xLabelStep = step;
    m_xLabelSlots = n;

    // QCategoryAxis has no clear(); rebuild by removing each existing label.
    const QStringList prevLabels = m_xAxis->categoriesLabels();
    for (const QString &lbl : prevLabels)
        m_xAxis->remove(lbl);
    if (n == 0)
        return;
    // A category is labeled at its end, so the first category starts before the range for the
    // 00:00 label to sit on the left edge.
    m_xAxis->setStartValue(hours ? -1.0 : 0.0);
    for (const auto &label : labelsFor(step))
        m_xAxis->append(label.first, label.second);
}

void PatternEditorDialog::updateStatusBar_()
{
    if (!m_sumLabel)
        return;
    if (!m_edited) {
        m_sumLabel->setText({});
        return;
    }
    m_sumLabel->setText(
        tr("Sum: %1   ·   Mean: %2   ·   Count: %3")
            .arg(m_edited->sumOfFactors(), 0, 'f', 4)
            .arg(m_edited->sumOfFactors() / std::max(1, m_edited->factorCount()), 0, 'f', 4)
            .arg(m_edited->factorCount()));
}

// ─────────────────────────────────────────────────────────────────────────────
// Mutations + slots
// ─────────────────────────────────────────────────────────────────────────────

void PatternEditorDialog::onNormalizeClicked_()
{
    if (!m_edited)
        return;
    const double target = m_normalizeTargetSpin ? m_normalizeTargetSpin->value() : 1.0;
    QString reason;
    const PatternProvider::Params before = m_edited->params();
    if (!m_edited->normalize(target, &reason)) {
        notifyUser(this, NoticeSeverity::Warning, reason, m_status, 4000);
        return;
    }
    if (!(m_edited->params() == before))
        m_draftUndo->push(new openswmmvis::pattern::SetPatternParamsCommand(
            m_edited, before, m_edited->params(), tr("Normalize")));
}

void PatternEditorDialog::invokeNormalize()
{
    onNormalizeClicked_();
}

void PatternEditorDialog::onProviderAdded_(PatternProvider *p)
{
    if (!p)
        return;
    auto *item = new QStandardItem(p->name());
    item->setData(QVariant::fromValue(reinterpret_cast<quintptr>(p)), Qt::UserRole + 1);
    item->setToolTip(p->name() + tr("  ·  %1").arg(typeLabel(p->type())));
    m_listModel->appendRow(item);
}

void PatternEditorDialog::onProviderRemoved_(PatternProvider *p)
{
    if (!p)
        return;
    for (int r = 0; r < m_listModel->rowCount(); ++r) {
        auto *item = m_listModel->item(r);
        if (!item)
            continue;
        const auto ptr =
            reinterpret_cast<PatternProvider *>(item->data(Qt::UserRole + 1).value<quintptr>());
        if (ptr == p) {
            m_listModel->removeRow(r);
            break;
        }
    }
    if (m_current == p) {
        bindProvider_(nullptr);
    }
    dropDraft_(p);
}

void PatternEditorDialog::onProviderRenamed_(PatternProvider *p, const QString &,
                                             const QString &now)
{
    if (!p)
        return;
    for (int r = 0; r < m_listModel->rowCount(); ++r) {
        auto *item = m_listModel->item(r);
        if (!item)
            continue;
        const auto ptr =
            reinterpret_cast<PatternProvider *>(item->data(Qt::UserRole + 1).value<quintptr>());
        if (ptr == p) {
            m_suppressListItemRename = true;
            item->setText(now);
            m_suppressListItemRename = false;
            break;
        }
    }
    if (m_current == p)
        setWindowTitle(tr("Time Pattern Editor — %1").arg(now));
}

void PatternEditorDialog::onProviderFactorChanged_()
{
    refreshChart_();
    updateStatusBar_();
}

void PatternEditorDialog::onProviderFactorsChanged_()
{
    refreshChart_();
    updateStatusBar_();
}

void PatternEditorDialog::onProviderTypeChanged_()
{
    if (m_typeLabel && m_edited)
        m_typeLabel->setText(typeLabel(m_edited->type()));
    refreshChart_();
    updateStatusBar_();
}

void PatternEditorDialog::onMutationRejected_(const QString &reason)
{
    notifyUser(this, NoticeSeverity::Warning, reason, m_status, 4000);
}

// ─────────────────────────────────────────────────────────────────────────────
// List CRUD: New / Rename / Delete + context menu
// ─────────────────────────────────────────────────────────────────────────────

void PatternEditorDialog::onNewClicked_()
{
    if (!m_contextValid || !m_registry || !m_createCard)
        return;
    if (m_listView) {
        m_listView->clearSelection();
        m_listView->setCurrentIndex({});
    }
    bindProvider_(nullptr);
    m_mode = Mode::CreateNew;
    if (m_nameEdit) {
        m_nameEdit->clear();
        m_nameEdit->setFocus();
    }
    m_createCard->show();
}

void PatternEditorDialog::invokeNew()
{
    onNewClicked_();
}

void PatternEditorDialog::onCancelCreateClicked_()
{
    if (m_createCard)
        m_createCard->hide();
    m_mode = Mode::Edit;
    if (m_nameEdit)
        m_nameEdit->clear();
}

void PatternEditorDialog::onRenameClicked_()
{
    // No intermediate dialog — open inline edit on the current list row.
    if (!m_listView)
        return;
    const QModelIndex idx = m_listView->currentIndex();
    if (!idx.isValid())
        return;
    m_listView->edit(idx);
}

void PatternEditorDialog::onListItemRenamed_(QStandardItem *item)
{
    if (!item || !m_registry || m_suppressListItemRename)
        return;
    auto *p = reinterpret_cast<PatternProvider *>(item->data(Qt::UserRole + 1).value<quintptr>());
    if (!p)
        return;
    const QString newName = item->text().trimmed();
    if (newName.isEmpty() || newName == p->name()) {
        m_suppressListItemRename = true;
        item->setText(p->name());
        m_suppressListItemRename = false;
        return;
    }
    if (!DataObjectDraftSession::commit({renameObjectEdit(m_registry.data(), p->name(), newName)},
                                        m_undoStack,
                                        tr("Rename pattern %1 to %2").arg(p->name(), newName))) {
        m_suppressListItemRename = true;
        item->setText(p->name());
        m_suppressListItemRename = false;
        notifyUser(this, NoticeSeverity::Warning,
                   tr("A pattern named “%1” already exists.").arg(newName),
                   m_status, 4000);
    }
}

bool PatternEditorDialog::renameCurrent(const QString &newName)
{
    if (!m_current || !m_registry)
        return false;
    const QString from = m_current->name(), to = newName.trimmed();
    return DataObjectDraftSession::commit({renameObjectEdit(m_registry.data(), from, to)},
                                          m_undoStack, tr("Rename pattern %1 to %2").arg(from, to));
}

void PatternEditorDialog::onDeleteClicked_()
{
    if (!m_current || !m_registry)
        return;
    const QString name = m_current->name();
    // Plan D8 — say what the engine detaches, and that Undo will not re-attach it.
    QString text = tr("Delete pattern “%1”?").arg(name);
    if (void *engine = m_registry->engineHandle()) {
        const QString uses = dataObjectUses(
            engine, swmm_pattern_analyze_impact,
            swmm_pattern_index(static_cast<SWMM_Engine>(engine), name.toUtf8().constData()));
        if (!uses.isEmpty())
            text += QLatin1String("\n\n") + uses + QLatin1Char(' ') +
                    tr("Those uses lose this pattern; Undo brings back the pattern and its "
                       "factors, but not those uses.");
    }
    const auto reply = QMessageBox::question(this, tr("Delete Pattern"), text,
                                             QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (reply != QMessageBox::Yes)
        return;
    deleteCurrentSilently();
}

void PatternEditorDialog::deleteCurrentSilently()
{
    if (!m_current || !m_registry)
        return;
    const QString name = m_current->name();
    // providerAboutToBeRemoved → onProviderRemoved_ → list refresh.
    DataObjectDraftSession::commit(
        {deleteObjectEditWith(
            m_registry.data(), name,
            [type = m_current->type()](PatternRegistry *r, const QString &n) {
                return r->create(n, type);
            },
            [registry = m_registry, kept = m_current->params()](PatternProvider *p) {
                return registry && writePattern(registry.data(), p, kept);
            })},
        m_undoStack, tr("Delete pattern %1").arg(name));
}

void PatternEditorDialog::onListContextMenu_(const QPoint &pos)
{
    if (!m_listView)
        return;
    const QModelIndex idx = m_listView->indexAt(pos);
    if (!idx.isValid())
        return;
    // Select the right-clicked item so the slots act on it.
    m_listView->setCurrentIndex(idx);

    QMenu menu(this);
    QAction *actNew = menu.addAction(tr("New…"));
    QAction *actDuplicate = menu.addAction(tr("Duplicate…"));
    QAction *actRename = menu.addAction(tr("Rename…"));
    menu.addSeparator();
    QAction *actDelete = menu.addAction(tr("Delete"));
    QAction *picked = menu.exec(m_listView->viewport()->mapToGlobal(pos));
    if (picked == actNew)
        onNewClicked_();
    else if (picked == actDuplicate)
        onDuplicateClicked_();
    else if (picked == actRename)
        onRenameClicked_();
    else if (picked == actDelete)
        onDeleteClicked_();
}

// ─────────────────────────────────────────────────────────────────────────────
// Duplicate / Search / Plot toolbar slots (Slice BR-PAT)
// ─────────────────────────────────────────────────────────────────────────────

void PatternEditorDialog::onDuplicateClicked_()
{
    if (!m_current || !m_registry)
        return;

    // Auto-suggest "<name>_copy" / "<name>_copy_2" / … and create directly.
    // The user can rename inline via the list-view edit affordance.
    const QString base = m_current->name() + QLatin1String("_copy");
    QString newName = base;
    int n = 2;
    while (m_registry->hasName(newName)) {
        newName = base + QStringLiteral("_%1").arg(n++);
    }

    PatternProvider *clone = duplicateCurrent(newName);
    if (!clone) {
        QMessageBox::warning(this, tr("Duplicate Pattern"),
                             tr("Could not duplicate to “%1” — name already in use.").arg(newName));
        return;
    }
    // Jump the user into inline-rename on the new row.
    if (m_listView && m_listView->currentIndex().isValid())
        m_listView->edit(m_listView->currentIndex());
}

PatternProvider *PatternEditorDialog::duplicateCurrent(const QString &newName)
{
    if (!m_current || !m_registry)
        return nullptr;
    // The model's pattern (not this editor's draft of it), as one undoable step.
    const auto type = m_current->type();
    const PatternProvider::Params kept = m_current->params();
    if (!DataObjectDraftSession::commit(
            {createObjectEditWith(
                m_registry.data(), newName,
                [type](PatternRegistry *r, const QString &n) { return r->create(n, type); },
                [registry = m_registry, kept](PatternProvider *p) {
                    return registry && writePattern(registry.data(), p, kept);
                })},
            m_undoStack, tr("Duplicate pattern as %1").arg(newName)))
        return nullptr;
    PatternProvider *clone = m_registry->findByName(newName);
    if (clone)
        selectProviderInList_(clone);
    return clone;
}

void PatternEditorDialog::onSearchTextChanged_(const QString &text)
{
    if (!m_listProxy)
        return;
    m_listProxy->setFilterFixedString(text);

    // If the previous selection got filtered out, clear the binding so the
    // editor doesn't appear to act on a hidden item.
    if (m_current) {
        const QModelIndex cur = m_listView->currentIndex();
        if (!cur.isValid())
            bindProvider_(nullptr);
    }
}

void PatternEditorDialog::onCopyChartClicked_()
{
    if (!m_chartView)
        return;
    QClipboard *clip = QApplication::clipboard();
    if (clip)
        clip->setPixmap(m_chartView->grab());
}

void PatternEditorDialog::onExportChartClicked_()
{
    if (!m_chartView)
        return;
    const QString suggested = (m_current ? m_current->name() : QStringLiteral("pattern")) +
                              QStringLiteral("_preview.png");
    const QString chosen =
        QFileDialog::getSaveFileName(this, tr("Export Chart"), suggested,
                                     tr("PNG Image (*.png);;Scalable Vector Graphics (*.svg)"));
    if (chosen.isEmpty())
        return;

    const QString suffix = QFileInfo(chosen).suffix().toLower();
    if (suffix == QLatin1String("svg")) {
        QSvgGenerator svg;
        svg.setFileName(chosen);
        const QSize sz = m_chartView->size();
        svg.setSize(sz);
        svg.setViewBox(QRect(QPoint(0, 0), sz));
        svg.setTitle(tr("Pattern preview"));
        QPainter painter(&svg);
        painter.setRenderHint(QPainter::Antialiasing, true);
        m_chartView->render(&painter);
        painter.end();
    } else {
        QPixmap pm = m_chartView->grab();
        if (!pm.save(chosen, "PNG")) {
            QMessageBox::warning(this, tr("Export Chart"), tr("Failed to write “%1”.").arg(chosen));
        }
    }
}

void PatternEditorDialog::onShowPlotStyleMenu_(const QPoint &globalPos)
{
    QMenu menu(this);

    QAction *actStep = menu.addAction(tr("Step-line"));
    actStep->setCheckable(true);
    actStep->setChecked(!m_smoothPreview);

    QAction *actSmooth = menu.addAction(tr("Smooth line"));
    actSmooth->setCheckable(true);
    actSmooth->setChecked(m_smoothPreview);

    menu.addSeparator();

    QAction *actMarkers = menu.addAction(tr("Show markers"));
    actMarkers->setCheckable(true);
    actMarkers->setChecked(m_markersOn);

    menu.addSeparator();
    QAction *actProps = menu.addAction(tr("Chart Properties…"));

    QAction *picked = menu.exec(globalPos);
    if (!picked)
        return;

    if (picked == actStep)
        setStepLinePreview(true);
    else if (picked == actSmooth)
        setStepLinePreview(false);
    else if (picked == actMarkers)
        setPreviewMarkersVisible(actMarkers->isChecked());
    else if (picked == actProps && m_axisFmt)
        m_axisFmt->openDialog(this);
}

void PatternEditorDialog::setStepLinePreview(bool stepLine)
{
    const bool newSmooth = !stepLine;
    if (newSmooth == m_smoothPreview)
        return;
    m_smoothPreview = newSmooth;
    refreshChart_();
}

void PatternEditorDialog::setPreviewMarkersVisible(bool visible)
{
    if (visible == m_markersOn)
        return;
    m_markersOn = visible;
    refreshChart_();
}

// ─────────────────────────────────────────────────────────────────────────────
// CreateNew mode
// ─────────────────────────────────────────────────────────────────────────────

QString PatternEditorDialog::pendingName() const
{
    return m_nameEdit ? m_nameEdit->text().trimmed() : QString();
}

int PatternEditorDialog::pendingType() const
{
    return m_typeCombo ? m_typeCombo->currentData().toInt() : 0;
}

bool PatternEditorDialog::isCreateEnabled() const
{
    return m_createBtn && m_createBtn->isEnabled();
}

void PatternEditorDialog::submitCreateNew()
{
    onCreateNewSubmit_();
}

void PatternEditorDialog::onCreateNewNameChanged_(const QString &text)
{
    if (!m_createBtn || !m_nameValidationLabel || !m_nameEdit)
        return;
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        m_createBtn->setEnabled(false);
        m_nameValidationLabel->hide();
        m_nameEdit->setStyleSheet(QString());
        return;
    }
    const QString why = openswmmvis::swmmIdentifierProblem(trimmed); // feedback C10
    const bool collides = m_registry && m_registry->hasName(trimmed);
    if (!why.isEmpty() || collides) {
        m_createBtn->setEnabled(false);
        m_nameValidationLabel->setText(
            !why.isEmpty() ? why : tr("A pattern named “%1” already exists.").arg(trimmed));
        m_nameValidationLabel->show();
        m_nameEdit->setStyleSheet(openswmmvis::ui::theme::errorBorderStyle());
    } else {
        m_createBtn->setEnabled(true);
        m_nameValidationLabel->hide();
        m_nameEdit->setStyleSheet(QString());
    }
}

void PatternEditorDialog::onCreateNewSubmit_()
{
    if (!m_registry || !m_nameEdit)
        return;
    const QString name = m_nameEdit->text().trimmed();
    if (name.isEmpty() || m_registry->hasName(name) || !openswmmvis::isValidSwmmIdentifier(name))
        return;
    const auto type =
        static_cast<PatternType>(m_typeCombo ? m_typeCombo->currentData().toInt() : 0);

    if (!DataObjectDraftSession::commit(
            {createObjectEditWith(
                m_registry.data(), name,
                [type](PatternRegistry *r, const QString &n) { return r->create(n, type); },
                [](PatternProvider *) { return true; })},
            m_undoStack, tr("Create pattern %1").arg(name)))
        return;
    PatternProvider *p = m_registry->findByName(name);
    if (!p)
        return;

    m_mode = Mode::Edit;
    if (m_createCard)
        m_createCard->hide();
    setWindowTitle(tr("Time Pattern Editor — %1").arg(name));

    // providerAdded slot already appended the row; just select it.
    selectProviderInList_(p);
}

// ─────────────────────────────────────────────────────────────────────────────
// Persistence — geometry, splitter, plot style toggles
// ─────────────────────────────────────────────────────────────────────────────

void PatternEditorDialog::closeEvent(QCloseEvent *e)
{
    saveDialogSettings_();
    QDialog::closeEvent(e);
}

void PatternEditorDialog::saveDialogSettings_() const
{
    // Iteration 2 (D2) — geometry/splitter now persist through the
    // app-wide DialogLayoutWatcher; only the plot-style toggles remain.
    QSettings s;
    s.beginGroup(QStringLiteral("dialogs/patternEditor"));
    s.setValue(QStringLiteral("plotStyle/smoothLine"), m_smoothPreview);
    s.setValue(QStringLiteral("plotStyle/markers"), m_markersOn);
    s.endGroup();
}

void PatternEditorDialog::restoreDialogSettings_()
{
    QSettings s;
    s.beginGroup(QStringLiteral("dialogs/patternEditor"));
    m_smoothPreview = s.value(QStringLiteral("plotStyle/smoothLine"), m_smoothPreview).toBool();
    m_markersOn = s.value(QStringLiteral("plotStyle/markers"), m_markersOn).toBool();
    s.endGroup();

    // Re-render with the restored toggles.
    refreshChart_();
}

// ─────────────────────────────────────────────────────────────────────────────
// Drafts — the editor edits a copy; Apply writes it to the model
// ─────────────────────────────────────────────────────────────────────────────

void PatternEditorDialog::done(int result)
{
    if (m_contextValid && m_registry && !m_session->resolveBeforeClose())
        return;
    QDialog::done(result);
}

PatternProvider *PatternEditorDialog::copyFor_(PatternProvider *live)
{
    if (!live)
        return nullptr;
    for (const auto &d : std::as_const(m_drafts))
        if (d.live == live)
            return d.copy;
    Draft d;
    d.live = live;
    d.base = live->params();
    d.copy = new PatternProvider(live->name(), live->type(), this);
    d.copy->setParams(d.base);
    m_drafts.push_back(d);

    PatternProvider *copy = d.copy;
    const auto edited = [this] { m_session->noteEdited(); }; // table, Normalize, paste
    connect(copy, &PatternProvider::factorChanged, this, edited);
    connect(copy, &PatternProvider::factorsChanged, this, edited);
    connect(live, &PatternProvider::factorChanged, this, [this, live] { onLiveChanged_(live); });
    connect(live, &PatternProvider::factorsChanged, this, [this, live] { onLiveChanged_(live); });
    // Renames take effect at once (registry); the copy follows.
    connect(live, &PatternProvider::nameChanged, copy,
            [copy](const QString &, const QString &now) { copy->setName(now); });
    return copy;
}

void PatternEditorDialog::onLiveChanged_(PatternProvider *live)
{
    if (m_applying)
        return;
    for (auto &d : m_drafts) {
        if (d.live != live)
            continue;
        if (!(d.copy->params() == d.base)) {
            m_session->noteExternalChange(); // keep the user's draft; Apply asks
            return;
        }
        d.base = live->params();
        if (!(d.copy->params() == d.base)) {
            d.copy->setParams(d.base); // unedited: follow the model
            m_draftUndo->clear();      // its steps were recorded against the old values
        }
        return;
    }
}

void PatternEditorDialog::dropDraft_(PatternProvider *live)
{
    for (int i = 0; i < m_drafts.size(); ++i) {
        if (m_drafts.at(i).live != live)
            continue;
        PatternProvider *copy = m_drafts.at(i).copy;
        m_drafts.remove(i);
        live->disconnect(this);
        if (m_edited.data() == copy)
            bindProvider_(nullptr);
        m_draftUndo->clear(); // steps may refer to the dropped copy
        copy->deleteLater();
        m_session->noteEdited();
        return;
    }
}

int PatternEditorDialog::dirtyCount_() const
{
    int n = 0;
    for (const auto &d : m_drafts)
        if (d.live && !(d.copy->params() == d.live->params()))
            ++n;
    return n;
}

bool PatternEditorDialog::applyDrafts_(QString *reason)
{
    QVector<DataObjectDraftSession::Edit> edits;
    QStringList names;
    void *engine = m_registry ? m_registry->engineHandle() : nullptr;
    for (const auto &d : std::as_const(m_drafts)) {
        if (!d.live || d.copy->params() == d.live->params())
            continue;
        names << d.live->name();
        // Replayed by Undo/Redo after this editor may have closed: guarded
        // pointers, names and values only, never `this`.
        edits.append({[registry = m_registry, engine, live = d.live, name = d.live->name(),
                       before = d.live->params(), after = d.copy->params()](bool forward) {
            if (!registry || registry->engineHandle() != engine)
                return false;
            PatternProvider *p = stepTarget(registry.data(), live, name);
            return p && writePattern(registry.data(), p, forward ? after : before);
        }});
    }
    if (edits.isEmpty())
        return true;
    m_applying = true;
    const bool ok = DataObjectDraftSession::commit(
        edits, m_undoStack,
        names.size() == 1 ? tr("Edit pattern %1").arg(names.first())
                          : tr("Edit %n pattern(s)", nullptr, int(names.size())));
    m_applying = false;
    if (!ok) {
        *reason = tr("the model did not accept %1; nothing was changed")
                      .arg(names.join(QStringLiteral(", ")));
        return false;
    }
    revertDrafts_(); // the copies now take what the model kept
    return true;
}

void PatternEditorDialog::revertDrafts_()
{
    for (auto &d : m_drafts) {
        if (!d.live)
            continue;
        d.base = d.live->params();
        d.copy->setParams(d.base);
    }
    m_draftUndo->clear();
    refreshChart_();
    updateStatusBar_();
}

void PatternEditorDialog::refreshDraftMarks_()
{
    if (!m_listModel)
        return;
    m_suppressListItemRename = true; // font changes emit itemChanged
    for (int r = 0; r < m_listModel->rowCount(); ++r) {
        QStandardItem *item = m_listModel->item(r);
        if (!item)
            continue;
        auto *live =
            reinterpret_cast<PatternProvider *>(item->data(Qt::UserRole + 1).value<quintptr>());
        bool dirty = false;
        for (const auto &d : std::as_const(m_drafts))
            if (d.live == live)
                dirty = !(d.copy->params() == live->params());
        if (item->font().italic() == dirty)
            continue;
        QFont font = item->font();
        font.setItalic(dirty);
        item->setFont(font);
        item->setData(dirty ? tr("Unapplied changes: Apply writes them to the model") : QVariant(),
                      Qt::AccessibleDescriptionRole);
    }
    m_suppressListItemRename = false;
}

} // namespace openswmmvis::ui
