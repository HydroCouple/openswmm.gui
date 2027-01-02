/**
 * @file      timeserieseditordialog.cpp
 * @brief     Hosts the multi-column grid (left) and the interactive chart (right) for one or more
 *            sibling `TimeseriesProvider` instances.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "core/swmmunits.h"
#include "ui/dialogs/timeserieseditordialog.h"
#include "ui/util/usernotice.h"
#include "core/swmmidentifier.h"
#include "ui/theme/iconfactory.h"
#include "ui/theme/themehelpers.h"

#include "core/swmmdatetime.h"
#include "io/timeseriesparse.h"
#include "ui/util/externalcolumnfile.h"
#include "timeseries/timeseriesprovider.h"
#include "timeseries/timeseriesregistry.h"
#include "timeseries/timeseriesundocommands.h"
#include "ui/dialogs/dialoglayoutpersistence.h"
#include "ui/delegates/datetimedelegate.h"
#include "ui/editors/dataobjectdraftsession.h"
#include "ui/editors/dataobjectstructureedit.h"
#include "ui/models/draftmarkproxymodel.h"
#include "ui/panels/timeseriestablemodel.h"
#include "ui/widgets/interactivechartview.h"
#include "ui/widgets/chartaxisformatcontroller.h"
#include "ui/widgets/timeserieseditchartview.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QAbstractItemDelegate>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include "ui/util/fileopendialog.h"
#include <QFileInfo>
#include <QLoggingCategory>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelection>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QInputDialog>
#include <QListView>
#include <QMessageBox>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSet>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStatusBar>
#include <QTextStream>
#include <QTableView>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUndoStack>
#include <QVBoxLayout>
#include <QVector>

#include "ui/panels/timeserieslistmodel.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace swmmunits = openswmmvis::core::units;

// Debug instrumentation for the .dat-file load stall investigation.
// Enable with: QT_LOGGING_RULES="openswmm.ts-load.*=true"
Q_LOGGING_CATEGORY(lcTsLoadDialog, "openswmm.ts-load.dialog")

namespace openswmmvis::ui
{

using openswmmvis::timeseries::TimeseriesProvider;
using openswmmvis::timeseries::TimeseriesRegistry;

// ─────────────────────────────────────────────────────────────────────────────
// Construction
// ─────────────────────────────────────────────────────────────────────────────

TimeseriesEditorDialog::TimeseriesEditorDialog(TimeseriesRegistry *registry, QUndoStack *undoStack,
                                               TimeseriesProvider *initialSelection,
                                               QWidget *parent)
    : QDialog(parent, openswmmvis::ui::floatingPanelFlags())
      // The editor keeps its OWN history. It used to push onto (and build its
      // Undo/Redo buttons from) the project's map stack, so its Undo undid
      // whatever was last on that stack — a node move, a deleted pipe. The
      // caller's stack still only decides whether undo is offered at all, and
      // its destruction still invalidates the editor (below).
      ,
      m_projectUndo(undoStack), m_undoStack(undoStack ? new QUndoStack(this) : nullptr),
      m_registry(registry)
{
    // Edits go to a draft copy of each series; the model changes at Apply.
    m_session = new DataObjectDraftSession({[this] { commitOpenCell_(); },
                                            [this] { return dirtyCount_(); },
                                            [this](QString *why) { return applyDrafts_(why); },
                                            [this] { revertDrafts_(); }},
                                           this);
    if (registry) // the registry belongs to the model layer
        m_session->setModel(registry->parent()); // Save / Run / Close ask about drafts
    // A paste or drag emits one signal per row; compare drafts once per batch.
    m_draftCheck = new QTimer(this);
    m_draftCheck->setSingleShot(true);
    m_draftCheck->setInterval(0);
    connect(m_draftCheck, &QTimer::timeout, m_session, &DataObjectDraftSession::noteEdited);

    // Default the relative-path display anchor from the registry, which the
    // model layer keeps pointed at the project's .inp directory. setProjectAnchor
    // had no production caller, so m_projectAnchor was permanently empty and
    // every file-backed series showed a raw absolute path — even though the
    // path written to the .inp was relative. An explicit setProjectAnchor()
    // still overrides this.
    if (m_registry)
        m_projectAnchor = m_registry->projectAnchor();

    // Keep the relative-mode badge honest while the Simulation Options
    // dialog edits START_DATE / START_TIME with this editor open.
    if (m_registry)
        connect(m_registry, &TimeseriesRegistry::simulationStartChanged, this,
                [this]() { refreshTimeModeRow_(); });

    setWindowTitle(tr("Time Series Editor"));
    // Step E.2 — objectName drives QSettings group + helper findChild lookup.
    setObjectName(QStringLiteral("TimeseriesEditorDialog"));
    // Step H — pin above the main window so a map click doesn't hide us.
    openswmmvis::ui::applyAlwaysOnTopPolicy(this);
    // Step D — generous default so the chart pane has room to breathe;
    // splitter sizes below force the proportions explicitly. QSettings-backed
    // restoreDialogLayout below overrides geometry + splitter state on
    // subsequent opens.
    resize(1400, 720);

    // Seed the bound-provider vector with the initial selection if any. The
    // 3-pane editor always builds the list pane (Step A removed the
    // 2-pane variants), so a null initialSelection just leaves grid + chart
    // empty until the user picks a series from the left list.
    if (initialSelection)
        m_providers.push_back(QPointer<TimeseriesProvider>(draftFor_(initialSelection)));

    buildUi_(initialSelection ? QVector<TimeseriesProvider *>{m_providers.first().data()}
                              : QVector<TimeseriesProvider *>{});
    buildListPane_();
    wireProviderSignals_();
    updateStatusBar_();

    if (initialSelection && m_listModel && m_listView) {
        const int row = m_listModel->rowOf(initialSelection);
        if (row >= 0) {
            const QModelIndex src = m_listModel->index(row, 0);
            const QModelIndex prx = viewIndexOf(m_listView, src);
            m_listView->setCurrentIndex(prx);
        }
    }

    // Step B — initial zoom-to-extent so the chart shows the full series on
    // open. Guard against empty series (degenerate axes).
    if (initialSelection && m_chartView && initialSelection->pointCount() > 0)
        m_chartView->zoomToExtent();

    // Iteration 2 (D2) — geometry + splitter persistence now runs through
    // the app-wide DialogLayoutWatcher (restore on first Show, save on
    // Hide/Close); the hard-coded defaults above are the first-run values.
    setAccessibleDescription(
        tr("Changes are held until you choose Apply, which writes them to the model as one "
           "undoable step. Creating, deleting and renaming a series take effect at once."));
    if (m_table)
        m_table->setAccessibleName(tr("Time series values"));
    if (m_listView)
        m_listView->setAccessibleName(tr("Time series objects"));
    if (m_chartView)
        m_chartView->setAccessibleName(tr("Time series preview"));
    if (registry) {
        connect(registry, &QObject::destroyed, this, &TimeseriesEditorDialog::invalidateContext);
        connect(registry, &TimeseriesRegistry::aboutToFlushEdits, this,
                &TimeseriesEditorDialog::commitOpenCell_);
        connect(registry, &TimeseriesRegistry::providerAboutToBeRemoved, this,
                &TimeseriesEditorDialog::dropDraft_);
        connect(registry, &TimeseriesRegistry::providerRenamed, this,
                [this](TimeseriesProvider *, const QString &from, const QString &to) {
                    m_session->noteApplied(tr("Renamed %1 to %2").arg(from, to));
                });
    }
    // Registries outlive an engine reload; their owning layer announces the
    // close before any cached engine handle becomes invalid.
    if (registry && registry->parent() &&
        registry->parent()->metaObject()->indexOfSignal("engineAboutToClose()") >= 0)
        connect(registry->parent(), SIGNAL(engineAboutToClose()), this, SLOT(invalidateContext()));
    if (undoStack)
        connect(undoStack, &QObject::destroyed, this, &TimeseriesEditorDialog::invalidateContext);
}

TimeseriesEditorDialog::~TimeseriesEditorDialog() = default;

void TimeseriesEditorDialog::invalidateContext()
{
    if (!m_contextValid)
        return;
    m_contextValid = false;
    setEnabled(false);
    if (m_registry)
        m_registry->disconnect(this);
    m_registry.clear();
    m_undoStack.clear();
    for (const auto &provider : m_providers)
        if (provider)
            provider->disconnect(this);
    m_providers.clear();
    for (const auto &draft : std::as_const(m_drafts))
        if (draft.live)
            draft.live->disconnect(this);
    if (m_tableModel) {
        m_tableModel->setProviders({});
        m_tableModel->setUndoStack(nullptr);
    }
    if (m_chartView) {
        m_chartView->setProvider(nullptr);
        m_chartView->setUndoStack(nullptr);
    }
    if (m_listModel)
        m_listModel->setRegistry(nullptr);
    reject();
}

void TimeseriesEditorDialog::commitOpenCell_()
{
    if (!m_contextValid || !m_table)
        return;
    // A title-bar close or a Save can arrive while the cell delegate still owns the typed value.
    const auto index = m_table->currentIndex();
    if (auto *editor = m_table->indexWidget(index)) {
        auto *delegate = m_table->itemDelegateForIndex(index);
        emit delegate->commitData(editor);
        emit delegate->closeEditor(editor);
    }
}

void TimeseriesEditorDialog::done(int result)
{
    if (m_contextValid && !m_session->resolveBeforeClose())
        return;
    QDialog::done(result);
}

// ─────────────────────────────────────────────────────────────────────────────
// Drafts — the views edit a copy; Apply writes it to the model
// ─────────────────────────────────────────────────────────────────────────────

namespace
{

/*! The installed Choose / Refresh behind the Geopackage source. */
std::pair<ObservationSourceFn, ObservationSourceFn> &observationSource()
{
    static std::pair<ObservationSourceFn, ObservationSourceFn> fns;
    return fns;
}

/*! Put \p content into the model's series and its engine table. Used for Apply,
 *  for that Apply's undo / redo, which may run after the editor has closed,
 *  and to restore a deleted series when Undo brings it back. The series is
 *  \p live, or, once that one was deleted and brought back by Undo, the
 *  series named \p name.
 * @return False when the series or its engine is gone or the engine refused. */
bool writeSeries(const QPointer<TimeseriesRegistry> &registry,
                 const QPointer<TimeseriesProvider> &series, const QString &name, void *engine,
                 const TimeseriesProvider::Content &content)
{
    if ((registry ? registry->engineHandle() : nullptr) != engine)
        return false;
    TimeseriesProvider *live = registry ? stepTarget(registry.data(), series, name) : series.data();
    if (!live)
        return false;
    live->setContent(content);
    if (!engine)
        return true; // a registry without an engine is the whole model
    // Nothing of an external source without a file reaches the model file
    // (TimeseriesRegistry::flushPendingEdit skips it the same way).
    if (content.sourceMode == TimeseriesProvider::SourceMode::ExternalFile &&
        content.filePath.isEmpty())
        return true;
    return registry->saveProviderToEngine(live);
}

/*! Rename \p live to \p name as one step on the project undo stack. */
bool renameSeries(TimeseriesRegistry *registry, QUndoStack *undo, TimeseriesProvider *live,
                  const QString &name)
{
    if (!registry || !live)
        return false;
    const QString from = live->name();
    if (from == name)
        return true;
    return DataObjectDraftSession::commit(
        {renameObjectEdit(registry, from, name)}, undo,
        QCoreApplication::translate("TimeseriesEditorDialog", "Rename time series %1 to %2")
            .arg(from, name));
}

} // namespace

void TimeseriesEditorDialog::setObservationSource(ObservationSourceFn choose,
                                                  ObservationSourceFn refresh)
{
    observationSource() = {std::move(choose), std::move(refresh)};
}

bool TimeseriesEditorDialog::useObservationCopy(const ObservationCopy &copy)
{
    auto *draft = editedSeries();
    if (!draft)
        return false;
    TimeseriesProvider::Content c = draft->content();
    c.points = copy.points;
    c.sourceMode = TimeseriesProvider::SourceMode::GeopackageObserved;
    c.observationBinding = copy.binding;
    c.filePath.clear();
    c.columnSelector.clear();
    c.fileMTime = {};
    c.relativeCount = 0; // observation times are absolute
    c.allRelative = false;
    const QString text = tr("Use observations in %1").arg(draft->name());
    if (m_undoStack)
        m_undoStack->push(new openswmmvis::timeseries::SetContentCommand(draft, c, text));
    else
        draft->setContent(c);
    refreshSourceModeCardForProvider_();
    updateStatusBar_();
    if (m_chartView && draft->pointCount() > 0)
        m_chartView->zoomToExtent();
    return true;
}

void TimeseriesEditorDialog::onChooseObservations_()
{
    auto *draft = editedSeries();
    const auto &choose = observationSource().first;
    if (!draft || !choose ||
        draft->sourceMode() != TimeseriesProvider::SourceMode::GeopackageObserved)
        return;
    ObservationCopy copy;
    QString error;
    const QObject *model = m_registry ? m_registry->parent() : nullptr;
    if (choose(this, model, draft->name(), draft->observationBinding(), &copy, &error)) {
        if (editedSeries() == draft) // the user may have switched series meanwhile
            useObservationCopy(copy);
    } else if (!error.isEmpty()) {
        notifyUser(this, NoticeSeverity::Error, error, m_status, 8000);
    }
}

void TimeseriesEditorDialog::onRefreshObservations_()
{
    auto *draft = editedSeries();
    const auto &refresh = observationSource().second;
    if (!draft || !refresh || draft->observationBinding().isEmpty() ||
        draft->sourceMode() != TimeseriesProvider::SourceMode::GeopackageObserved)
        return;
    ObservationCopy copy;
    QString error;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QObject *model = m_registry ? m_registry->parent() : nullptr;
    const bool ok = refresh(this, model, draft->name(), draft->observationBinding(), &copy, &error);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        if (!error.isEmpty())
            notifyUser(this, NoticeSeverity::Error, error, m_status, 8000);
        else if (m_status)
            m_status->showMessage(tr("Refresh canceled."), 8000);
        return;
    }
    if (editedSeries() == draft)
        useObservationCopy(copy);
    if (m_status)
        m_status->showMessage(tr("Prepared %n point(s) again from the dataset.", nullptr,
                                 int(copy.points.size())),
                              4000);
}

void TimeseriesEditorDialog::onDetachObservations_()
{
    auto *draft = editedSeries();
    if (!draft || draft->sourceMode() != TimeseriesProvider::SourceMode::GeopackageObserved)
        return;
    TimeseriesProvider::Content c = draft->content();
    c.sourceMode = TimeseriesProvider::SourceMode::Inline;
    c.observationBinding = {};
    const QString text = tr("Detach %1 from observations").arg(draft->name());
    if (m_undoStack)
        m_undoStack->push(new openswmmvis::timeseries::SetContentCommand(draft, c, text));
    else
        draft->setContent(c);
    refreshSourceModeCardForProvider_();
    if (m_status)
        m_status->showMessage(tr("Detached from the dataset — the points are now inline."), 4000);
}

TimeseriesProvider *TimeseriesEditorDialog::editedSeries() const
{
    return m_providers.isEmpty() ? nullptr : m_providers.first().data();
}

TimeseriesProvider *TimeseriesEditorDialog::draftFor_(TimeseriesProvider *live)
{
    if (!live)
        return nullptr;
    for (const auto &d : std::as_const(m_drafts))
        if (d.live == live)
            return d.copy;
    Draft d;
    d.live = live;
    d.base = live->content();
    d.copy = new TimeseriesProvider(live->name(), this);
    d.copy->setContent(d.base);
    m_drafts.push_back(d);

    TimeseriesProvider *copy = d.copy;
    for (auto signal : {&TimeseriesProvider::storageChanged, &TimeseriesProvider::metadataChanged,
                        &TimeseriesProvider::timeModeChanged}) {
        connect(copy, signal, this, [this] { m_draftCheck->start(); });
        connect(live, signal, this, [this, live] { onLiveChanged_(live); });
    }
    // Renames take effect at once (registry); the copy follows.
    connect(live, &TimeseriesProvider::nameChanged, copy,
            [copy](const QString &, const QString &now) { copy->setName(now); });
    return copy;
}

TimeseriesProvider *TimeseriesEditorDialog::liveFor_(const TimeseriesProvider *copy) const
{
    for (const auto &d : m_drafts)
        if (d.copy == copy)
            return d.live.data();
    return nullptr;
}

void TimeseriesEditorDialog::onLiveChanged_(TimeseriesProvider *live)
{
    if (m_applying)
        return;
    for (auto &d : m_drafts) {
        if (d.live != live)
            continue;
        if (!d.copy->content().sameAs(d.base)) {
            m_session->noteExternalChange(); // keep the user's draft; Apply asks
            return;
        }
        d.base = live->content();
        if (!d.copy->content().sameAs(d.base)) {
            d.copy->setContent(d.base);
            // The editor's steps were recorded against the content just replaced.
            if (m_undoStack)
                m_undoStack->clear();
        }
        return;
    }
}

void TimeseriesEditorDialog::dropDraft_(TimeseriesProvider *live)
{
    for (int i = 0; i < m_drafts.size(); ++i) {
        if (m_drafts.at(i).live != live)
            continue;
        TimeseriesProvider *copy = m_drafts.at(i).copy;
        m_drafts.remove(i);
        live->disconnect(this);
        if (editedSeries() == copy)
            rebindActiveProvider_(nullptr);
        if (m_undoStack)
            m_undoStack->clear(); // steps may refer to the dropped copy
        copy->deleteLater();
        m_draftCheck->start();
        return;
    }
}

int TimeseriesEditorDialog::dirtyCount_() const
{
    int n = 0;
    for (const auto &d : m_drafts)
        if (d.live && !d.copy->content().sameAs(d.live->content()))
            ++n;
    return n;
}

bool TimeseriesEditorDialog::applyDrafts_(QString *why)
{
    void *engine = m_registry ? m_registry->engineHandle() : nullptr;
    QVector<DataObjectDraftSession::Edit> edits;
    QStringList names;
    for (const auto &d : std::as_const(m_drafts)) {
        if (!d.live)
            continue;
        const auto before = d.live->content();
        const auto after = d.copy->content();
        if (after.sameAs(before))
            continue;
        if (after.sourceMode == TimeseriesProvider::SourceMode::ExternalFile &&
            after.filePath.isEmpty()) {
            *why = tr("%1 has an external source without a file. Choose a file, or switch it "
                      "back to Inline.")
                       .arg(d.live->name());
            return false;
        }
        if (after.sourceMode == TimeseriesProvider::SourceMode::GeopackageObserved &&
            after.observationBinding.isEmpty()) {
            *why = tr("%1 has a Geopackage source without a series. Choose a series, or switch "
                      "it back to Inline.")
                       .arg(d.live->name());
            return false;
        }
        names << d.live->name();
        edits.push_back({[registry = m_registry, live = d.live, name = d.live->name(), engine,
                          before, after](bool forward) {
            return writeSeries(registry, live, name, engine, forward ? after : before);
        }});
    }
    if (edits.isEmpty())
        return true;
    const QString text = names.size() == 1 ? tr("Edit time series %1").arg(names.first())
                                           : tr("Edit %n time series", nullptr, names.size());
    m_applying = true;
    const bool ok = DataObjectDraftSession::commit(edits, m_projectUndo, text);
    m_applying = false;
    if (!ok) {
        *why = tr("the model refused the changes to %1; nothing was applied")
                   .arg(names.join(QStringLiteral(", ")));
        return false;
    }
    for (auto &d : m_drafts)
        if (d.live)
            d.base = d.live->content();
    return true;
}

void TimeseriesEditorDialog::revertDrafts_()
{
    for (auto &d : m_drafts) {
        if (!d.live)
            continue;
        d.base = d.live->content();
        if (!d.copy->content().sameAs(d.base))
            d.copy->setContent(d.base);
    }
    if (m_undoStack)
        m_undoStack->clear();
}

// ─────────────────────────────────────────────────────────────────────────────
// Slice BM.0-Add-New — CreateNew factory + create-card
// ─────────────────────────────────────────────────────────────────────────────

TimeseriesEditorDialog *TimeseriesEditorDialog::createNew(TimeseriesRegistry *registry,
                                                          QUndoStack *undoStack, QWidget *parent)
{
    auto *dlg = new TimeseriesEditorDialog(registry, undoStack,
                                           /*initialSelection=*/nullptr, parent);
    dlg->m_mode = Mode::CreateNew;
    dlg->buildCreateCard_();
    dlg->setWindowTitle(tr("New Time Series"));
    if (dlg->m_toolbar)
        dlg->m_toolbar->setEnabled(false);
    return dlg;
}

QString TimeseriesEditorDialog::pickTimeseries(TimeseriesRegistry *registry, QUndoStack *undoStack,
                                               const QString &initialName, QWidget *parent)
{
    if (!registry)
        return {};

    // Stack-allocate so we can exec() modally without WA_DeleteOnClose.
    // Mirrors HydrographGroupEditor::pickGroup.
    TimeseriesProvider *initialProvider =
        initialName.isEmpty() ? nullptr : registry->findByName(initialName);

    TimeseriesEditorDialog dlg(registry, undoStack, initialProvider, parent);
    dlg.setModal(true);

    if (!initialProvider) {
        // Empty / unknown initial name — open in CreateNew mode.
        dlg.m_mode = Mode::CreateNew;
        dlg.buildCreateCard_();
        dlg.setWindowTitle(tr("New Time Series"));
        if (dlg.m_toolbar)
            dlg.m_toolbar->setEnabled(false);
    } else {
        dlg.setWindowTitle(tr("Time Series Editor — %1").arg(initialProvider->name()));
    }

    dlg.exec();

    return dlg.currentName();
}

QString TimeseriesEditorDialog::currentName() const
{
    if (m_providers.isEmpty())
        return {};
    auto *p = m_providers.first().data();
    return p ? p->name() : QString();
}

void TimeseriesEditorDialog::setProjectAnchor(const QString &dir)
{
    // Slice IO-11d — caller wires this to the active project's .inp dir;
    // empty disables relative-path display (legacy behavior).
    if (dir == m_projectAnchor)
        return;
    m_projectAnchor = dir;
    // Refresh the source-mode card if it's already showing; otherwise the
    // next refresh picks up the new anchor.
    if (m_sourceCard && m_sourceCard->isVisible())
        refreshSourceModeCardForProvider_();
}

void TimeseriesEditorDialog::buildCreateCard_()
{
    auto *outer = qobject_cast<QVBoxLayout *>(layout());
    if (!outer)
        return;

    m_createCard = new QFrame(this);
    m_createCard->setFrameShape(QFrame::StyledPanel);
    m_createCard->setObjectName(QStringLiteral("createCard"));

    auto *cardLayout = new QVBoxLayout(m_createCard);
    cardLayout->setContentsMargins(12, 8, 12, 8);

    // Row 1: Name + uniqueness validator label.
    auto *row1 = new QHBoxLayout();
    row1->addWidget(new QLabel(tr("Name:"), m_createCard));
    m_nameEdit = new QLineEdit(m_createCard);
    m_nameEdit->setPlaceholderText(tr("Time series name (required)"));
    row1->addWidget(m_nameEdit, /*stretch=*/1);
    cardLayout->addLayout(row1);

    m_nameValidationLabel = new QLabel(m_createCard);
    m_nameValidationLabel->setStyleSheet(openswmmvis::ui::theme::errorTextStyle());
    m_nameValidationLabel->hide();
    cardLayout->addWidget(m_nameValidationLabel);

    // Row 2: Source mode + Create button.
    auto *row2 = new QHBoxLayout();
    row2->addWidget(new QLabel(tr("Source:"), m_createCard));
    m_sourceModeCombo = new QComboBox(m_createCard);
    m_sourceModeCombo->addItem(tr("Inline (table in .inp)"),
                               int(TimeseriesProvider::SourceMode::Inline));
    m_sourceModeCombo->addItem(tr("External file (FILE \"path\")"),
                               int(TimeseriesProvider::SourceMode::ExternalFile));
    m_sourceModeCombo->addItem(tr("Geopackage observed series"),
                               int(TimeseriesProvider::SourceMode::GeopackageObserved));
    row2->addWidget(m_sourceModeCombo);
    row2->addStretch(1);
    m_createBtn = new QPushButton(tr("Create"), m_createCard);
    m_createBtn->setDefault(true);
    m_createBtn->setEnabled(false);
    row2->addWidget(m_createBtn);
    cardLayout->addLayout(row2);

    outer->insertWidget(0, m_createCard);

    connect(m_nameEdit, &QLineEdit::textChanged, this,
            &TimeseriesEditorDialog::onCreateNewNameChanged_);
    connect(m_createBtn, &QPushButton::clicked, this, &TimeseriesEditorDialog::onCreateNewSubmit_);

    m_nameEdit->setFocus();
}

void TimeseriesEditorDialog::onCreateNewNameChanged_(const QString &text)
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
            !why.isEmpty() ? why : tr("A time series named “%1” already exists.").arg(trimmed));
        m_nameValidationLabel->show();
        m_nameEdit->setStyleSheet(openswmmvis::ui::theme::errorBorderStyle());
    } else {
        m_createBtn->setEnabled(true);
        m_nameValidationLabel->hide();
        m_nameEdit->setStyleSheet(QString());
    }
}

void TimeseriesEditorDialog::onCreateNewSubmit_()
{
    if (!m_registry || !m_nameEdit)
        return;
    const QString name = m_nameEdit->text().trimmed();
    if (name.isEmpty() || m_registry->hasName(name) || !openswmmvis::isValidSwmmIdentifier(name))
        return;

    if (!DataObjectDraftSession::commit(
            {createObjectEdit(m_registry.data(), name, [](TimeseriesProvider *) { return true; })},
            m_projectUndo, tr("Create time series %1").arg(name)))
        return; // registry refused (race on uniqueness)
    TimeseriesProvider *p = m_registry->findByName(name);
    if (!p)
        return;
    m_session->noteApplied(tr("Created %1").arg(name));

    // The series is created Inline; another source is the first draft edit
    // (an external source has nothing to apply until a file is chosen).
    if (m_sourceModeCombo) {
        const auto mode =
            static_cast<TimeseriesProvider::SourceMode>(m_sourceModeCombo->currentData().toInt());
        draftFor_(p)->setSourceMode(mode);
    }
    bindNewProvider_(p);
}

void TimeseriesEditorDialog::bindNewProvider_(TimeseriesProvider *p)
{
    if (!p)
        return;
    p = draftFor_(p); // the views edit the draft

    m_providers.clear();
    m_providers.push_back(QPointer<TimeseriesProvider>(p));

    if (m_tableModel)
        m_tableModel->setProviders({p});
    if (m_chartView)
        m_chartView->setProvider(p);

    wireProviderSignals_();
    updateStatusBar_();
    // Phase 6.7.3.6 bug-fix — without this the source-mode card stays in its
    // "no provider bound → disabled" state from the initial build, so the
    // External radio + Browse button never appear after the Create flow.
    refreshSourceModeCardForProvider_();

    m_mode = Mode::Edit;
    setWindowTitle(tr("Time Series Editor — %1").arg(p->name()));
    if (m_createCard)
        m_createCard->hide();
    if (m_toolbar)
        m_toolbar->setEnabled(true);
}

QString TimeseriesEditorDialog::pendingName() const
{
    return m_nameEdit ? m_nameEdit->text().trimmed() : QString();
}

bool TimeseriesEditorDialog::isCreateEnabled() const
{
    return m_createBtn && m_createBtn->isEnabled();
}

void TimeseriesEditorDialog::submitCreateNew()
{
    onCreateNewSubmit_();
}

// ─────────────────────────────────────────────────────────────────────────────
// UI assembly
// ─────────────────────────────────────────────────────────────────────────────

void TimeseriesEditorDialog::buildUi_(const QVector<TimeseriesProvider *> &providers)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // ── Toolbar ─────────────────────────────────────────────────────────────
    m_toolbar = new QToolBar(this);
    m_toolbar->setIconSize(QSize(20, 20));
    m_toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    outer->addWidget(m_toolbar);

    auto *baseGroup = new QActionGroup(this);
    baseGroup->setExclusive(true);

    m_actSelect = m_toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Select")),
                                       tr("Select"));
    m_actPan =
        m_toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Move")), tr("Pan"));
    m_actZoomIn = m_toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ZoomIn")),
                                       tr("Zoom In"));
    m_actZoomOut = m_toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("ZoomOut")), tr("Zoom Out"));
    for (QAction *a : {m_actSelect, m_actPan, m_actZoomIn, m_actZoomOut}) {
        a->setCheckable(true);
        baseGroup->addAction(a);
    }
    m_actSelect->setChecked(true);

    // Zoom to Extent — non-checkable, one-shot fit-all. Not part of the
    // exclusive mode group; clicking refits axes without changing mode.
    m_actZoomExt = m_toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("Extent")), tr("Zoom to Extent"));
    m_actZoomExt->setToolTip(tr("Fit X and Y axes to all loaded points"));

    m_toolbar->addSeparator();

    m_actEdit = m_toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("SelectEdit")), tr("Edit Points"));
    m_actEdit->setCheckable(true);
    m_actEdit->setToolTip(tr("Y-drag to change values; Shift-drag to multi-select"));

    m_actRotate = m_toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Rotate")),
                                       tr("Rotate"));
    m_actRotate->setCheckable(true);
    m_actRotate->setToolTip(tr("Rotate the current selection around a pivot (numeric panel)"));

    m_actScale = m_toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Scale")),
                                      tr("Scale"));
    m_actScale->setCheckable(true);
    m_actScale->setToolTip(tr("Scale the current selection around an anchor (numeric panel)"));

    // The three edit-mode toggles are mutually exclusive but all-off is also
    // valid (none = base Select/Pan/Zoom only).
    auto *editModeGroup = new QActionGroup(this);
    editModeGroup->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);
    editModeGroup->addAction(m_actEdit);
    editModeGroup->addAction(m_actRotate);
    editModeGroup->addAction(m_actScale);

    m_actSnap = m_toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Snap")),
                                     tr("Snap"));
    m_actSnap->setCheckable(true);
    m_actSnap->setToolTip(tr("Snap inserted/dragged times to the reporting step"));

    m_toolbar->addSeparator();

    if (m_undoStack) {
        m_actUndo = m_undoStack->createUndoAction(this, tr("Undo"));
        m_actUndo->setIcon(openswmmvis::ui::IconFactory::icon(QStringLiteral("Undo")));
        m_actRedo = m_undoStack->createRedoAction(this, tr("Redo"));
        m_actRedo->setIcon(openswmmvis::ui::IconFactory::icon(QStringLiteral("Redo")));
        m_toolbar->addAction(m_actUndo);
        m_toolbar->addAction(m_actRedo);
    }

    m_toolbar->addSeparator();

    // ── Row editing: Add / Delete / Copy / Paste ────────────────────────────
    // Phase 6.7.3.4-followup. Add/Delete go through Insert/DeletePointsCommand;
    // Copy serializes selected rows to TSV; Paste parses via TimeseriesParse
    // (shared with file import) so Excel- and CSV-derived clipboard text
    // round-trips with the same time-format handling.
    m_actAddRow = m_toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("AddRow")),
                                       tr("Add Row"));
    m_actAddRow->setShortcut(QKeySequence(Qt::Key_Insert));
    m_actAddRow->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_actAddRow->setToolTip(tr("Insert a new point (Insert key)"));

    m_actDeleteRow = m_toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("DeleteRow")), tr("Delete Rows"));
    m_actDeleteRow->setShortcut(QKeySequence::Delete);
    m_actDeleteRow->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_actDeleteRow->setToolTip(tr("Delete selected row(s) (Delete key)"));

    m_actCopy = m_toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Copy")),
                                     tr("Copy"));
    m_actCopy->setShortcut(QKeySequence::Copy);
    m_actCopy->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_actCopy->setToolTip(tr("Copy selected row(s) as TSV (Ctrl/Cmd+C)"));

    m_actPaste = m_toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Paste")),
                                      tr("Paste"));
    m_actPaste->setShortcut(QKeySequence::Paste);
    m_actPaste->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_actPaste->setToolTip(tr("Paste rows from Excel / CSV / TSV clipboard (Ctrl/Cmd+V)"));

    // ── Source-mode card (Phase 6.7.3.6) ────────────────────────────────────
    buildSourceModeCard_();

    // ── Transform panel (Phase 6.7.3.5 follow-up — numeric Rotate/Scale) ────
    buildTransformPanel_();

    // ── Two-pane splitter: grid (left) | chart (right) ──────────────────────
    m_splitter = new QSplitter(Qt::Horizontal, this);
    // Step E.2 — objectName lets the persistence helper round-trip
    // splitter state via QSettings (per-named-splitter under the dialog).
    m_splitter->setObjectName(QStringLiteral("main"));
    outer->addWidget(m_splitter, /*stretch=*/1);

    // Grid
    m_table = new QTableView(m_splitter);
    m_tableModel = new TimeseriesTableModel(this);
    m_tableModel->setUndoStack(m_undoStack);
    m_tableModel->setRenameHandler([this](TimeseriesProvider *draft, const QString &name) {
        // Renames take effect at once (an undoable step); the draft follows.
        return renameSeries(m_registry.data(), m_projectUndo.data(), liveFor_(draft), name);
    });
    // The engine names a series' unit from the inputs that use it.
    const auto unitLabel = [this](const QString &name) {
        return m_registry ? m_registry->unitLabel(name) : QString();
    };
    m_tableModel->setUnitLabelHandler(unitLabel);
    m_tableModel->setProviders(providers);
    m_table->setModel(m_tableModel);
    // Column 0 is the time stamp in every layout mode. The default delegate
    // would hand it a locale-formatted QDateTimeEdit with no calendar; this
    // one edits in the .inp's MM/dd/yyyy HH:mm and preserves any seconds the
    // format doesn't show.
    m_table->setItemDelegateForColumn(0, new DateTimeDelegate(this));
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->horizontalHeader()->setSectionsClickable(true);
    m_table->horizontalHeader()->setSectionsMovable(false);

    // Right-click context menu on the grid surfaces the same Add/Delete/Copy
    // /Paste actions exposed in the toolbar + keyboard shortcuts, so the
    // affordance is discoverable via the QTableView idiom. Actions are shared
    // (not duplicates) — their enabled/disabled state stays in sync.
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_table, &QWidget::customContextMenuRequested, this,
            &TimeseriesEditorDialog::onGridContextMenu_);
    // Allow in-place header rename — Qt's default QHeaderView doesn't do this
    // out of the box; the dialog phase delivers the basic edit path via
    // setHeaderData (right-click header → "Rename…" action lands in a
    // follow-up sub-phase).

    // Table->chart selection sync. Skipped while the chart is driving us.
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_splitter->addWidget(m_table);

    // Chart (binds to providers[0])
    m_chartView = new TimeseriesEditChartView(providers.value(0, nullptr), m_splitter);
    m_chartView->setUndoStack(m_undoStack);
    m_chartView->setUnitLabelHandler(unitLabel);
    // Per-chart axis number format (decimals / sig figs / custom printf),
    // reachable via the chart's right-click "Chart Properties…" entry.
    m_axisFmt = new ChartAxisFormatController(m_chartView->chart(), this);
    m_chartView->setAxisFormatController(m_axisFmt);
    connect(m_chartView, &TimeseriesEditChartView::editModeChanged, this,
            [this]() { onChartEditModeChanged_(); });
    // MVC chart<->table selection sync: clicking points / rubber-band on the
    // chart mirrors into the table row selection, and vice versa. Guard with
    // recursion-suppress flags so the two views don't loop forever.
    connect(m_chartView, &TimeseriesEditChartView::selectionChanged, this,
            [this](const QVector<int> &indices) {
                if (m_suppressTableSelectionSync_ts)
                    return;
                if (!m_table || !m_table->selectionModel() || !m_tableModel)
                    return;
                m_suppressChartSelectionSync_ts = true;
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
                m_suppressChartSelectionSync_ts = false;
            });
    m_splitter->addWidget(m_chartView);

    // Step D — initial stretch factors are finalized in buildListPane_() after
    // the list pane is inserted at index 0. Setting them here would be
    // overwritten anyway. setSizes() in buildListPane_ overrides sizeHints so
    // the chart isn't squeezed to a sliver by the grid's larger sizeHint.

    // ── Apply status + Revert / Apply / Close ───────────────────────────────
    // Enter in a value cell commits the cell only; no footer button is a default.
    auto *footer = new DataObjectDraftFooter(m_session, this);
    footer->setObjectName(QStringLiteral("ts_draftFooter"));
    footer->setContentsMargins(8, 6, 8, 6); // outer runs at 0 margins
    footer->closeButton()->setObjectName(QStringLiteral("ts_closeBtn"));
    connect(footer, &DataObjectDraftFooter::closeRequested, this, &QDialog::close);
    outer->addWidget(footer);

    // ── Status bar ──────────────────────────────────────────────────────────
    m_status = new QStatusBar(this);
    m_countLabel = new QLabel(m_status);
    m_rangeLabel = new QLabel(m_status);
    m_status->addPermanentWidget(m_countLabel);
    m_status->addPermanentWidget(m_rangeLabel);
    outer->addWidget(m_status);

    // ── Wire toolbar actions ────────────────────────────────────────────────
    connect(m_actSelect, &QAction::triggered, this,
            &TimeseriesEditorDialog::onSelectModeTriggered_);
    connect(m_actPan, &QAction::triggered, this, &TimeseriesEditorDialog::onPanModeTriggered_);
    connect(m_actZoomIn, &QAction::triggered, this,
            &TimeseriesEditorDialog::onZoomInModeTriggered_);
    connect(m_actZoomOut, &QAction::triggered, this,
            &TimeseriesEditorDialog::onZoomOutModeTriggered_);
    connect(m_actZoomExt, &QAction::triggered, this, [this]() {
        if (m_chartView)
            m_chartView->zoomToExtent();
    });
    connect(m_actEdit, &QAction::triggered, this, &TimeseriesEditorDialog::onEditModeTriggered_);
    connect(m_actRotate, &QAction::triggered, this, &TimeseriesEditorDialog::onEditModeTriggered_);
    connect(m_actScale, &QAction::triggered, this, &TimeseriesEditorDialog::onEditModeTriggered_);
    connect(m_actSnap, &QAction::toggled, this, &TimeseriesEditorDialog::onSnapToggled_);

    connect(m_actAddRow, &QAction::triggered, this, &TimeseriesEditorDialog::onAddRowTriggered_);
    connect(m_actDeleteRow, &QAction::triggered, this,
            &TimeseriesEditorDialog::onDeleteRowsTriggered_);
    connect(m_actCopy, &QAction::triggered, this, &TimeseriesEditorDialog::onCopyRowsTriggered_);
    connect(m_actPaste, &QAction::triggered, this, &TimeseriesEditorDialog::onPasteRowsTriggered_);

    // Register row-editing actions on the dialog itself so the keyboard
    // shortcuts fire even when the grid doesn't have focus (WidgetWithChildren
    // covers the table view + chart view children).
    addAction(m_actAddRow);
    addAction(m_actDeleteRow);
    addAction(m_actCopy);
    addAction(m_actPaste);

    // Table->chart selection sync. Needs the table's selection model to be
    // alive, hence wired after the table is built.
    if (m_table && m_table->selectionModel()) {
        connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                [this](const QItemSelection &, const QItemSelection &) {
                    if (m_suppressChartSelectionSync_ts)
                        return;
                    if (!m_chartView)
                        return;
                    QVector<int> rows;
                    if (m_table->selectionModel()) {
                        for (const auto &idx : m_table->selectionModel()->selectedRows())
                            rows.push_back(idx.row());
                    }
                    std::sort(rows.begin(), rows.end());
                    m_suppressTableSelectionSync_ts = true;
                    m_chartView->setSelection(rows);
                    m_suppressTableSelectionSync_ts = false;
                });
    }
}

void TimeseriesEditorDialog::wireProviderSignals_()
{
    for (const auto &p : m_providers) {
        if (!p)
            continue;
        connect(p, &TimeseriesProvider::mutationRejected, this,
                &TimeseriesEditorDialog::onMutationRejected_);
        connect(p, &TimeseriesProvider::pointsChanged, this,
                &TimeseriesEditorDialog::onProviderPointsChanged_);
        connect(p, &TimeseriesProvider::pointsInserted, this,
                &TimeseriesEditorDialog::onProviderPointsInserted_);
        connect(p, &TimeseriesProvider::pointsRemoved, this,
                &TimeseriesEditorDialog::onProviderPointsRemoved_);
        // Phase 6.7.3.6 — source-mode card mirrors provider mode changes
        // (e.g. when an undo flips the mode externally).
        connect(p, &TimeseriesProvider::sourceModeChanged, this,
                [this]() { refreshSourceModeCardForProvider_(); });
        connect(p, &TimeseriesProvider::metadataChanged, this,
                [this]() { refreshSourceModeCardForProvider_(); });
        connect(p, &TimeseriesProvider::timeModeChanged, this, [this]() { refreshTimeModeRow_(); });
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Status bar
// ─────────────────────────────────────────────────────────────────────────────

void TimeseriesEditorDialog::updateStatusBar_()
{
    auto *first = m_providers.isEmpty() ? nullptr : m_providers.first().data();
    if (!first || first->pointCount() == 0) {
        m_countLabel->setText(tr("0 points"));
        m_rangeLabel->clear();
        return;
    }

    const int n = first->pointCount();
    double yMin = std::numeric_limits<double>::infinity();
    double yMax = -std::numeric_limits<double>::infinity();
    for (const auto &pt : first->points()) {
        yMin = std::min(yMin, pt.value);
        yMax = std::max(yMax, pt.value);
    }
    m_countLabel->setText(tr("%1 points").arg(n));
    m_rangeLabel->setText(
        tr("y: [%1, %2]   t: %3 → %4")
            .arg(yMin, 0, 'g', 6)
            .arg(yMax, 0, 'g', 6)
            .arg(first->pointAt(0).time.toString(openswmmvis::core::swmmDateTimeDisplayFormat()))
            .arg(first->pointAt(n - 1).time.toString(
                openswmmvis::core::swmmDateTimeDisplayFormat())));
}

// ─────────────────────────────────────────────────────────────────────────────
// Slots
// ─────────────────────────────────────────────────────────────────────────────

void TimeseriesEditorDialog::onSelectModeTriggered_()
{
    if (m_chartView)
        m_chartView->setMode(InteractiveChartView::Mode::Select);
}
void TimeseriesEditorDialog::onPanModeTriggered_()
{
    if (m_chartView)
        m_chartView->setMode(InteractiveChartView::Mode::Pan);
}
void TimeseriesEditorDialog::onZoomInModeTriggered_()
{
    if (m_chartView)
        m_chartView->setMode(InteractiveChartView::Mode::ZoomIn);
}
void TimeseriesEditorDialog::onZoomOutModeTriggered_()
{
    if (m_chartView)
        m_chartView->setMode(InteractiveChartView::Mode::ZoomOut);
}

void TimeseriesEditorDialog::onEditModeTriggered_()
{
    if (!m_chartView)
        return;
    // Three toggle actions in an ExclusiveOptional group — pick whichever is
    // checked (or None if all three are off). Same handler covers all three
    // because the group enforces at-most-one.
    auto mode = TimeseriesEditChartView::EditMode::None;
    if (m_actEdit && m_actEdit->isChecked())
        mode = TimeseriesEditChartView::EditMode::EditPoints;
    if (m_actRotate && m_actRotate->isChecked())
        mode = TimeseriesEditChartView::EditMode::RotatePoints;
    if (m_actScale && m_actScale->isChecked())
        mode = TimeseriesEditChartView::EditMode::ScalePoints;
    m_chartView->setEditMode(mode);
}

void TimeseriesEditorDialog::onSnapToggled_(bool on)
{
    if (m_chartView)
        m_chartView->setSnapToTimeStep(on);
}

void TimeseriesEditorDialog::onMutationRejected_(const QString &reason)
{
    qCWarning(lcTsLoadDialog) << "onMutationRejected_:" << reason;
    notifyUser(this, NoticeSeverity::Warning, reason, m_status, 4000);
}

void TimeseriesEditorDialog::onProviderPointsChanged_()
{
    QElapsedTimer t;
    t.start();
    updateStatusBar_();
    qCDebug(lcTsLoadDialog) << "onProviderPointsChanged_ → updateStatusBar_ took" << t.elapsed()
                            << "ms";
}
void TimeseriesEditorDialog::onProviderPointsInserted_()
{
    QElapsedTimer t;
    t.start();
    updateStatusBar_();
    qCDebug(lcTsLoadDialog) << "onProviderPointsInserted_ → updateStatusBar_ took" << t.elapsed()
                            << "ms";
}
void TimeseriesEditorDialog::onProviderPointsRemoved_()
{
    QElapsedTimer t;
    t.start();
    updateStatusBar_();
    qCDebug(lcTsLoadDialog) << "onProviderPointsRemoved_ → updateStatusBar_ took" << t.elapsed()
                            << "ms";
}

// ─────────────────────────────────────────────────────────────────────────────
// Row editing — Add / Delete / Copy / Paste (Phase 6.7.3.4-followup)
// ─────────────────────────────────────────────────────────────────────────────

namespace
{

using openswmmvis::timeseries::DeletePointsCommand;
using openswmmvis::timeseries::InsertPointCommand;
using openswmmvis::timeseries::TimeseriesPoint;

/*! Wall-clock fallback seed, on a whole minute. The editor shows HH:mm, so
 *  seconds and milliseconds from the clock were invisible but were still
 *  written to the .inp (tutorial bug report, 2026-10-17).
 * @return Current UTC clock time with seconds/milliseconds set to zero; no provider or
 *   simulation-start lookup.
 */
QDateTime wholeMinuteNowUtc()
{
    QDateTime now = QDateTime::currentDateTimeUtc();
    const QTime t = now.time();
    now.setTime(QTime(t.hour(), t.minute()));
    return now;
}

/*! \brief Pick a sensible default timestamp for a fresh row:
 *   - empty provider                → the simulation start (fallback: now UTC)
 *   - one point                     → last + 1 hour
 *   - two or more points            → last + median interval
 *  This keeps the strict-monotone-time invariant likely satisfied for ordered valid inputs without
 *  asking the user to type a date for the common "append next point" case.
 *  Seeding an empty series at the simulation start (not wall-clock "now")
 *  matches how SWMM applies the data — a series' first point is almost
 *  always meant to land inside the simulation window, and a Relative-mode
 *  series starts at elapsed 0:00 by definition.
 * @param[in] p Optional borrowed provider, assumed ordered valid times when nonempty.
 * @param[in] emptySeed Preferred seed for missing/empty provider; invalid falls back to
 *   whole-minute current UTC.
 * @return Empty seed/fallback, or last plus one hour for one point, otherwise last plus upper
 *   median consecutive seconds interval clamped to at least one second. No snap/report-step lookup
 *   or point mutation. Date overflow is not checked.
 */
QDateTime defaultNextTime(const TimeseriesProvider *p, const QDateTime &emptySeed)
{
    if (!p || p->pointCount() == 0)
        return emptySeed.isValid() ? emptySeed : wholeMinuteNowUtc();

    const auto &pts = p->points();
    const QDateTime last = pts.back().time;
    if (pts.size() == 1)
        return last.addSecs(3600);

    // Median interval between consecutive points (in seconds).
    QVector<qint64> deltas;
    deltas.reserve(pts.size() - 1);
    for (int i = 1; i < pts.size(); ++i)
        deltas.push_back(pts.at(i - 1).time.secsTo(pts.at(i).time));
    std::nth_element(deltas.begin(), deltas.begin() + deltas.size() / 2, deltas.end());
    const qint64 median = std::max<qint64>(1, deltas.at(deltas.size() / 2));
    return last.addSecs(median);
}

/*! \brief Unique sorted row indices from a QItemSelectionModel's selectedIndexes.
 * @param[in] table Optional borrowed grid; null/missing selection model yields empty.
 * @return Unique ascending zero-based rows of valid selected CELL indexes, not current row or
 *   provider-validated bounds.
 */
QVector<int> selectedRowIndices(const QTableView *table)
{
    QVector<int> rows;
    if (!table || !table->selectionModel())
        return rows;
    const auto selected = table->selectionModel()->selectedIndexes();
    for (const QModelIndex &idx : selected) {
        if (idx.isValid())
            rows.push_back(idx.row());
    }
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}

} // namespace

void TimeseriesEditorDialog::onAddRowTriggered_()
{
    if (m_providers.isEmpty())
        return;
    auto *first = m_providers.first().data();
    if (!first)
        return;
    if (first->sourceMode() != TimeseriesProvider::SourceMode::Inline) {
        notifyUser(this, NoticeSeverity::Warning,
                   tr("Add Row disabled: this series comes from an external file or "
                      "observation dataset. Detach it to Inline first."),
                   m_status, 4000);
        return;
    }

    // If a row is selected, the new point lands immediately after it (midpoint
    // between selected and next, or appended past the last with the median
    // interval when the last row is selected). With no selection the new
    // point is appended past the end.
    int selectedRow = -1;
    if (m_table && m_table->selectionModel()) {
        for (const auto &idx : m_table->selectionModel()->selectedRows())
            selectedRow = std::max(selectedRow, idx.row());
        if (selectedRow < 0) {
            const QModelIndex cur = m_table->selectionModel()->currentIndex();
            if (cur.isValid())
                selectedRow = cur.row();
        }
    }

    const int n = first->pointCount();
    const QDateTime seed = (m_registry && m_registry->simulationStart().isValid())
                               ? m_registry->simulationStart()
                               : wholeMinuteNowUtc();
    QDateTime t;
    double v = 0.0;
    if (n == 0) {
        t = seed;
        v = 0.0;
    } else if (selectedRow < 0 || selectedRow >= n - 1) {
        // No selection or last row → append after the last point.
        t = defaultNextTime(first, seed);
        v = first->pointAt(n - 1).value;
    } else {
        // Insert between selectedRow and the row after; midpoint in time
        // preserves the strict-ascending-time invariant by construction.
        const auto &a = first->pointAt(selectedRow);
        const auto &b = first->pointAt(selectedRow + 1);
        const qint64 midMs = (a.time.toMSecsSinceEpoch() + b.time.toMSecsSinceEpoch()) / 2;
        t = QDateTime::fromMSecsSinceEpoch(midMs, Qt::UTC);
        v = 0.5 * (a.value + b.value);
    }

    if (m_undoStack) {
        m_undoStack->beginMacro(tr("Add timeseries row"));
        for (const auto &pp : m_providers) {
            if (!pp)
                continue;
            m_undoStack->push(new InsertPointCommand(pp.data(), t, v));
        }
        m_undoStack->endMacro();
    } else {
        for (const auto &pp : m_providers)
            if (pp)
                pp->insertPoint(t, v);
    }

    // Find + select the row that landed at time `t` so the user can see it.
    if (m_table && m_tableModel) {
        int landedRow = -1;
        for (int i = 0; i < first->pointCount(); ++i) {
            if (first->pointAt(i).time == t) {
                landedRow = i;
                break;
            }
        }
        if (landedRow >= 0) {
            const QModelIndex idx = m_tableModel->index(landedRow, 0);
            if (idx.isValid()) {
                m_table->scrollTo(idx);
                m_table->selectRow(landedRow);
            }
        }
    }
}

void TimeseriesEditorDialog::onDeleteRowsTriggered_()
{
    if (m_providers.isEmpty())
        return;
    const QVector<int> rows = selectedRowIndices(m_table);
    if (rows.isEmpty()) {
        if (m_status)
            m_status->showMessage(tr("Select one or more rows to delete."), 3000);
        return;
    }
    auto *first = m_providers.first().data();
    if (first && first->sourceMode() != TimeseriesProvider::SourceMode::Inline) {
        notifyUser(this, NoticeSeverity::Warning,
                   tr("Delete disabled: this series comes from an external file or "
                      "observation dataset."),
                   m_status, 4000);
        return;
    }

    if (m_undoStack) {
        m_undoStack->beginMacro(tr("Delete timeseries row(s)"));
        for (const auto &pp : m_providers) {
            if (!pp)
                continue;
            m_undoStack->push(new DeletePointsCommand(pp.data(), rows));
        }
        m_undoStack->endMacro();
    } else {
        for (const auto &pp : m_providers)
            if (pp)
                pp->removePointsAt(rows);
    }
}

void TimeseriesEditorDialog::onCopyRowsTriggered_()
{
    if (m_providers.isEmpty())
        return;
    auto *first = m_providers.first().data();
    if (!first || first->pointCount() == 0)
        return;

    QVector<int> rows = selectedRowIndices(m_table);
    if (rows.isEmpty()) {
        for (int i = 0; i < first->pointCount(); ++i)
            rows.push_back(i);
    }

    // Format: timestamp \t v0 \t v1 \t ... per row, ISO 8601 timestamps.
    // Deliberately absolute even for Relative-mode series: the grid's basis
    // is absolute date/times in every mode, so copy/paste round-trips inside
    // the GUI stay unambiguous. Elapsed-time emission is the engine
    // InpWriter's job at save time, not the clipboard's.
    QStringList lines;
    lines.reserve(rows.size());
    for (int row : rows) {
        if (row < 0 || row >= first->pointCount())
            continue;
        QStringList cells;
        cells << first->pointAt(row).time.toUTC().toString(Qt::ISODate);
        for (const auto &pp : m_providers) {
            if (!pp || row >= pp->pointCount()) {
                cells << QString();
                continue;
            }
            cells << QString::number(pp->pointAt(row).value, 'g', 15);
        }
        lines << cells.join(QLatin1Char('\t'));
    }
    QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
    if (m_status)
        m_status->showMessage(tr("Copied %1 row(s) to clipboard.").arg(rows.size()), 2500);
}

void TimeseriesEditorDialog::onPasteRowsTriggered_()
{
    if (m_providers.isEmpty())
        return;
    auto *first = m_providers.first().data();
    if (!first)
        return;
    if (first->sourceMode() != TimeseriesProvider::SourceMode::Inline) {
        notifyUser(this, NoticeSeverity::Warning,
                   tr("Paste disabled: this series comes from an external file or "
                      "observation dataset."),
                   m_status, 4000);
        return;
    }

    const QString text = QApplication::clipboard()->text();
    if (text.isEmpty()) {
        if (m_status)
            m_status->showMessage(tr("Clipboard is empty."), 2500);
        return;
    }

    // Per-line delimiter + timestamp detection via the shared helper extracted
    // from ObservedCsvRunLayer — same parser handles Excel TSV, CSV exports,
    // SWMM .dat fragments, and ISO 8601 timestamps.
    const QStringList lines =
        text.split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);

    int inserted = 0;
    int rejected = 0;
    if (m_undoStack)
        m_undoStack->beginMacro(tr("Paste timeseries rows"));

    // For a Relative/Mixed series, a bare-number time cell is elapsed HOURS
    // from the series' anchor (the SWMM time-only form, e.g. "1.5<TAB>4.2"),
    // so hand parseRow that anchor as its numeric fallback base. Absolute
    // series keep the NaN base: a bare number stays unparseable rather than
    // silently landing at an arbitrary date.
    double fallbackBase = std::numeric_limits<double>::quiet_NaN();
    if (first->timeMode() != TimeseriesProvider::TimeMode::Absolute) {
        QDateTime anchor = first->relativeAnchor().isValid()
                               ? first->relativeAnchor()
                               : (m_registry ? m_registry->simulationStart() : QDateTime());
        if (anchor.isValid())
            fallbackBase = openswmmvis::core::qDateTimeToSwmmDateTime(anchor);
    }

    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith('#') || trimmed.startsWith(';'))
            continue;

        const QChar delim = openswmmvis::io::guessDelimiter(trimmed);
        double tJulian = std::numeric_limits<double>::quiet_NaN();
        std::vector<double> vals;
        if (!openswmmvis::io::parseRow(trimmed, delim, tJulian, vals, fallbackBase)) {
            ++rejected;
            continue;
        }
        const QDateTime t = openswmmvis::core::swmmDateTimeToQDateTime(tJulian);
        if (!t.isValid()) {
            ++rejected;
            continue;
        }

        // Distribute pasted value cells across sibling providers (column-wise).
        // If the paste has fewer cells than providers, missing cells get NaN
        // → the provider rejects, which we count as a skip per provider.
        bool anyInserted = false;
        for (int c = 0; c < m_providers.size(); ++c) {
            auto *pp = m_providers.at(c).data();
            if (!pp)
                continue;
            const double v = (c < static_cast<int>(vals.size()))
                                 ? vals[static_cast<std::size_t>(c)]
                                 : std::numeric_limits<double>::quiet_NaN();
            if (!std::isfinite(v))
                continue;

            bool ok = false;
            if (m_undoStack) {
                const int prev = pp->pointCount();
                m_undoStack->push(new InsertPointCommand(pp, t, v));
                ok = pp->pointCount() > prev;
            } else {
                ok = pp->insertPoint(t, v) >= 0;
            }
            if (ok)
                anyInserted = true;
        }
        if (anyInserted)
            ++inserted;
        else
            ++rejected;
    }

    if (m_undoStack)
        m_undoStack->endMacro();

    if (m_status) {
        QString msg = tr("Pasted %1 row(s)").arg(inserted);
        if (rejected > 0)
            msg += tr(" (%1 skipped — duplicate time or unparseable)").arg(rejected);
        msg += QStringLiteral(".");
        m_status->showMessage(msg, 4000);
    }
}

void TimeseriesEditorDialog::onGridContextMenu_(const QPoint &posInViewport)
{
    if (!m_table)
        return;

    QMenu menu(this);
    // Reuse the existing actions so checked/enabled state stays in sync.
    menu.addAction(m_actAddRow);
    menu.addAction(m_actDeleteRow);
    menu.addSeparator();
    menu.addAction(m_actCopy);
    menu.addAction(m_actPaste);
    menu.exec(m_table->viewport()->mapToGlobal(posInViewport));
}

// ─────────────────────────────────────────────────────────────────────────────
// Source-mode card (Phase 6.7.3.6)
// ─────────────────────────────────────────────────────────────────────────────

void TimeseriesEditorDialog::buildSourceModeCard_()
{
    auto *outer = qobject_cast<QVBoxLayout *>(layout());
    if (!outer)
        return;

    m_sourceCard = new QFrame(this);
    m_sourceCard->setFrameShape(QFrame::StyledPanel);
    m_sourceCard->setObjectName(QStringLiteral("sourceModeCard"));

    // ── Two-row layout ──────────────────────────────────────────────────────
    // Row 1: "Source:" label + radio set (always visible).
    // Row 2: External-mode sub-controls (path / Browse / column / Reload /
    //        Detach / status), visible only when External radio is checked.
    // Previously these were jammed into a single horizontal row which crowded
    // the Browse button off-screen at the default dialog width.
    auto *cardLayout = new QVBoxLayout(m_sourceCard);
    cardLayout->setContentsMargins(8, 4, 8, 4);
    cardLayout->setSpacing(4);

    // Row 1 — radio set.
    auto *row1 = new QHBoxLayout();
    row1->addWidget(new QLabel(tr("Source:"), m_sourceCard));

    auto *modeGroup = new QButtonGroup(this);
    modeGroup->setExclusive(true);
    m_radioInline = new QRadioButton(tr("Inline"), m_sourceCard);
    m_radioExternal = new QRadioButton(tr("External file"), m_sourceCard);
    m_radioGeopackage = new QRadioButton(tr("Geopackage"), m_sourceCard);
    m_radioGeopackage->setToolTip(
        tr("A copy of an observation series from a native GeoPackage dataset. The copy is "
           "saved with the model; the project remembers where it came from so it can be "
           "refreshed."));
    modeGroup->addButton(m_radioInline);
    modeGroup->addButton(m_radioExternal);
    modeGroup->addButton(m_radioGeopackage);
    row1->addWidget(m_radioInline);
    row1->addWidget(m_radioExternal);
    row1->addWidget(m_radioGeopackage);
    row1->addStretch(1);

    cardLayout->addLayout(row1);


    // Row 2 — External-file sub-controls (visible only in External mode).
    auto *row2 = new QHBoxLayout();
    row2->addWidget(new QLabel(tr("File:"), m_sourceCard));

    m_extPathEdit = new QLineEdit(m_sourceCard);
    m_extPathEdit->setReadOnly(true);
    m_extPathEdit->setPlaceholderText(tr("(no file linked)"));
    row2->addWidget(m_extPathEdit, /*stretch=*/2);

    m_extBrowseBtn = new QPushButton(tr("Browse…"), m_sourceCard);
    m_extBrowseBtn->setToolTip(tr("Pick a CSV / TSV / PCSWMM .tsf / .dat file"));
    row2->addWidget(m_extBrowseBtn);

    row2->addWidget(new QLabel(tr("Column:"), m_sourceCard));
    m_extColumnCombo = new QComboBox(m_sourceCard);
    m_extColumnCombo->setMinimumWidth(120);
    m_extColumnCombo->setToolTip(tr("Pick which column to bind to this series"));
    row2->addWidget(m_extColumnCombo);

    m_extReloadBtn = new QPushButton(tr("Reload"), m_sourceCard);
    m_extReloadBtn->setToolTip(tr("Re-read the linked file from disk"));
    row2->addWidget(m_extReloadBtn);

    m_extDetachBtn = new QPushButton(tr("Detach → Inline"), m_sourceCard);
    m_extDetachBtn->setToolTip(
        tr("Copy current points into the project and break the file link (one-way)"));
    row2->addWidget(m_extDetachBtn);

    m_extStatusLabel = new QLabel(m_sourceCard);
    m_extStatusLabel->setStyleSheet(openswmmvis::ui::theme::hintStyle());
    row2->addWidget(m_extStatusLabel, /*stretch=*/1);

    // Wrap row 2 in a holder QWidget so we can show/hide the whole row at once.
    auto *extRowHolder = new QWidget(m_sourceCard);
    extRowHolder->setLayout(row2);
    extRowHolder->setObjectName(QStringLiteral("extRowHolder"));
    cardLayout->addWidget(extRowHolder);

    // Row — Geopackage source (an observation copy): where it came from and
    // Choose / Refresh / Detach (visible only in Geopackage mode).
    auto *gpkgRow = new QHBoxLayout();
    gpkgRow->addWidget(new QLabel(tr("Observations:"), m_sourceCard));
    m_gpkgSourceLbl = new QLabel(m_sourceCard);
    m_gpkgSourceLbl->setObjectName(QStringLiteral("gpkgSourceLabel"));
    m_gpkgSourceLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_gpkgSourceLbl->setWordWrap(true);
    gpkgRow->addWidget(m_gpkgSourceLbl, /*stretch=*/1);
    m_gpkgChooseBtn = new QPushButton(tr("Choose Series…"), m_sourceCard);
    m_gpkgChooseBtn->setObjectName(QStringLiteral("gpkgChooseBtn"));
    m_gpkgChooseBtn->setToolTip(
        tr("Pick a series in a native observation GeoPackage and review its units and clock"));
    gpkgRow->addWidget(m_gpkgChooseBtn);
    m_gpkgRefreshBtn = new QPushButton(tr("Refresh"), m_sourceCard);
    m_gpkgRefreshBtn->setObjectName(QStringLiteral("gpkgRefreshBtn"));
    m_gpkgRefreshBtn->setToolTip(tr("Prepare the copy again from the dataset, with the same choices"));
    gpkgRow->addWidget(m_gpkgRefreshBtn);
    m_gpkgDetachBtn = new QPushButton(tr("Detach → Inline"), m_sourceCard);
    m_gpkgDetachBtn->setObjectName(QStringLiteral("gpkgDetachBtn"));
    m_gpkgDetachBtn->setToolTip(tr("Keep the points as an ordinary editable series"));
    gpkgRow->addWidget(m_gpkgDetachBtn);
    auto *gpkgRowHolder = new QWidget(m_sourceCard);
    gpkgRowHolder->setLayout(gpkgRow);
    gpkgRowHolder->setObjectName(QStringLiteral("gpkgRowHolder"));
    cardLayout->addWidget(gpkgRowHolder);

    // Row 3 — time mode (Inline series only). SWMM [TIMESERIES] rows are
    // either dated or elapsed-time-from-simulation-start; the grid always
    // DISPLAYS absolute date/times, so the badge is what tells the user a
    // Relative series is saved as elapsed times.
    auto *row3 = new QHBoxLayout();
    row3->addWidget(new QLabel(tr("Time mode:"), m_sourceCard));

    m_timeModeCombo = new QComboBox(m_sourceCard);
    m_timeModeCombo->addItem(tr("Absolute (dated)"), 0);
    m_timeModeCombo->addItem(tr("Relative to simulation start"), 1);
    m_timeModeCombo->setToolTip(
        tr("How the series' times are written to the project file: explicit "
           "dates, or elapsed time from the simulation START_DATE/START_TIME"));
    row3->addWidget(m_timeModeCombo);

    m_timeModeBadge = new QLabel(m_sourceCard);
    m_timeModeBadge->setObjectName(QStringLiteral("timeModeBadge"));
    m_timeModeBadge->setStyleSheet(openswmmvis::ui::theme::hintItalicStyle());
    row3->addWidget(m_timeModeBadge, /*stretch=*/1);

    auto *timeModeRowHolder = new QWidget(m_sourceCard);
    timeModeRowHolder->setLayout(row3);
    timeModeRowHolder->setObjectName(QStringLiteral("timeModeRowHolder"));
    cardLayout->addWidget(timeModeRowHolder);

    // Insert below toolbar (toolbar is at index 0).
    outer->insertWidget(1, m_sourceCard);

    // Wire signals
    connect(m_radioInline, &QRadioButton::toggled, this, [this](bool on) {
        if (on)
            onSourceModeRadioToggled_();
    });
    connect(m_radioExternal, &QRadioButton::toggled, this, [this](bool on) {
        if (on)
            onSourceModeRadioToggled_();
    });
    connect(m_radioGeopackage, &QRadioButton::toggled, this, [this](bool on) {
        if (on)
            onSourceModeRadioToggled_();
    });
    connect(m_extBrowseBtn, &QPushButton::clicked, this,
            &TimeseriesEditorDialog::onBrowseExternalFile_);
    connect(m_extColumnCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &TimeseriesEditorDialog::onColumnSelectorChanged_);
    connect(m_extReloadBtn, &QPushButton::clicked, this,
            &TimeseriesEditorDialog::onReloadExternalFile_);
    connect(m_extDetachBtn, &QPushButton::clicked, this,
            &TimeseriesEditorDialog::onDetachToInline_);
    connect(m_gpkgChooseBtn, &QPushButton::clicked, this,
            &TimeseriesEditorDialog::onChooseObservations_);
    connect(m_gpkgRefreshBtn, &QPushButton::clicked, this,
            &TimeseriesEditorDialog::onRefreshObservations_);
    connect(m_gpkgDetachBtn, &QPushButton::clicked, this,
            &TimeseriesEditorDialog::onDetachObservations_);
    connect(m_timeModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &TimeseriesEditorDialog::onTimeModeComboChanged_);

    refreshSourceModeCardForProvider_();
}

void TimeseriesEditorDialog::refreshSourceModeCardForProvider_()
{
    if (!m_sourceCard)
        return;

    if (m_providers.isEmpty() || !m_providers.first()) {
        m_sourceCard->setEnabled(false);
        return;
    }
    m_sourceCard->setEnabled(true);

    auto *p = m_providers.first().data();
    // Pick the radio without triggering our slot (block signals).
    {
        QSignalBlocker bA(m_radioInline);
        QSignalBlocker bB(m_radioExternal);
        QSignalBlocker bC(m_radioGeopackage);
        switch (p->sourceMode()) {
        case TimeseriesProvider::SourceMode::Inline:
            m_radioInline->setChecked(true);
            break;
        case TimeseriesProvider::SourceMode::ExternalFile:
            m_radioExternal->setChecked(true);
            break;
        case TimeseriesProvider::SourceMode::GeopackageObserved:
            m_radioGeopackage->setChecked(true);
            break;
        }
    }

    const bool isExternal = (p->sourceMode() == TimeseriesProvider::SourceMode::ExternalFile);
    const bool isGpkg = (p->sourceMode() == TimeseriesProvider::SourceMode::GeopackageObserved);

    // Show/hide the entire External-mode row as a unit (cleaner than
    // toggling six individual widgets, and avoids the "blank gap" effect when
    // some are hidden but others stay).
    if (auto *extHolder = m_sourceCard->findChild<QWidget *>(QStringLiteral("extRowHolder")))
        extHolder->setVisible(isExternal);
    if (auto *gpkgHolder = m_sourceCard->findChild<QWidget *>(QStringLiteral("gpkgRowHolder")))
        gpkgHolder->setVisible(isGpkg);
    if (isGpkg) {
        const QJsonObject b = p->observationBinding();
        if (b.isEmpty()) {
            m_gpkgSourceLbl->setText(tr("Choose a series — the grid and chart are read-only in "
                                        "this mode"));
        } else {
            m_gpkgSourceLbl->setText(
                tr("%1 · %2 · %3 → %4 · %5 point(s) in %6")
                    .arg(b.value(QStringLiteral("datasetTitle")).toString(),
                         b.value(QStringLiteral("seriesTitle")).toString(),
                         b.value(QStringLiteral("firstModelTime")).toString(),
                         b.value(QStringLiteral("lastModelTime")).toString())
                    .arg(b.value(QStringLiteral("points")).toInt())
                    .arg(b.value(QStringLiteral("targetUnit")).toString()));
            m_gpkgSourceLbl->setToolTip(b.value(QStringLiteral("sourcePath")).toString());
        }
        if (!observationSource().first)
            m_gpkgChooseBtn->setToolTip(tr("Observation datasets are not available here."));
    }
    const QJsonObject binding = p->observationBinding();
    m_gpkgChooseBtn->setEnabled(isGpkg && bool(observationSource().first));
    m_gpkgRefreshBtn->setEnabled(isGpkg && !binding.isEmpty() && bool(observationSource().second));
    m_gpkgDetachBtn->setEnabled(isGpkg && !binding.isEmpty());

    if (isExternal) {
        const bool hasFile = !p->filePath().isEmpty();

        // Slice IO-11d — when a project anchor is set, render the path
        // relative to it; the underlying provider still owns the absolute
        // form. Tooltip surfaces the absolute for power users.
        const QString abs = p->filePath();
        QString shown = abs;
        if (!abs.isEmpty() && !m_projectAnchor.isEmpty()) {
            QDir d(m_projectAnchor);
            const QString rel = d.relativeFilePath(abs);
            if (QFileInfo(rel).isRelative())
                shown = rel;
        }
        m_extPathEdit->setText(shown);
        m_extPathEdit->setToolTip(abs.isEmpty() ? tr("(no file linked)")
                                                : tr("Resolved: %1").arg(abs));

        // Browse is ALWAYS enabled in External mode — that's the only way the
        // user can pick a file. The other sub-controls (column selector,
        // Reload, Detach) only make sense once a file is linked, so they gate
        // on hasFile.
        m_extBrowseBtn->setEnabled(true);
        m_extColumnCombo->setEnabled(hasFile && m_extColumnCombo->count() > 0);
        m_extReloadBtn->setEnabled(hasFile);
        m_extDetachBtn->setEnabled(hasFile);

        // Status: file mtime + staleness.
        if (!hasFile) {
            m_extStatusLabel->setText(
                tr("Pick a file with Browse… — grid + chart are read-only in this mode"));
            m_extStatusLabel->setStyleSheet(openswmmvis::ui::theme::hintStyle());
        } else {
            QFileInfo fi(p->filePath());
            if (!fi.exists()) {
                m_extStatusLabel->setText(tr("⚠ File not found"));
                m_extStatusLabel->setStyleSheet(openswmmvis::ui::theme::errorTextStyle());
            } else {
                const QDateTime onDisk = fi.lastModified();
                const QDateTime cached = p->fileMTime();
                if (cached.isValid() && onDisk > cached) {
                    m_extStatusLabel->setText(tr("⚠ File changed on disk — Reload to pick up"));
                    m_extStatusLabel->setStyleSheet(openswmmvis::ui::theme::errorTextStyle());
                } else {
                    m_extStatusLabel->setText(tr("Loaded at %1 (read-only — Detach to edit)")
                                                  .arg(onDisk.toString(Qt::ISODate)));
                    m_extStatusLabel->setStyleSheet(openswmmvis::ui::theme::hintStyle());
                }
            }
        }
    }

    // Read-only state must also be reflected in the toolbar so the user can
    // see at a glance that edits are blocked (not just silently no-op'd).
    // The chart's mouse handlers and the table model's setData already refuse
    // in External mode; this just gives them a visual cue.
    const bool editsBlocked = isExternal || isGpkg;
    if (m_actEdit)
        m_actEdit->setEnabled(!editsBlocked);
    if (m_actRotate)
        m_actRotate->setEnabled(!editsBlocked);
    if (m_actScale)
        m_actScale->setEnabled(!editsBlocked);
    if (m_actAddRow)
        m_actAddRow->setEnabled(!editsBlocked);
    if (m_actDeleteRow)
        m_actDeleteRow->setEnabled(!editsBlocked);
    if (m_actPaste)
        m_actPaste->setEnabled(!editsBlocked);
    // Copy stays enabled (read-only operation).
    // Undo/Redo stay enabled (they may undo into a mutable state).

    refreshTimeModeRow_();
}

void TimeseriesEditorDialog::refreshTimeModeRow_()
{
    if (!m_timeModeCombo || !m_sourceCard)
        return;
    auto *holder = m_sourceCard->findChild<QWidget *>(QStringLiteral("timeModeRowHolder"));
    if (!holder)
        return;

    if (m_providers.isEmpty() || !m_providers.first()) {
        holder->setVisible(false);
        return;
    }
    auto *p = m_providers.first().data();

    // Relative vs absolute is an INLINE [TIMESERIES] authoring form; file
    // and geopackage sources always carry their own absolute timestamps.
    const bool isInline = (p->sourceMode() == TimeseriesProvider::SourceMode::Inline);
    holder->setVisible(isInline);
    if (!isInline)
        return;

    const auto mode = p->timeMode();
    {
        QSignalBlocker b(m_timeModeCombo);
        // The read-only "Mixed" item exists only while the provider IS mixed
        // (a loaded series with an elapsed head and dated tail).
        int mixedIdx = m_timeModeCombo->findData(2);
        if (mode == TimeseriesProvider::TimeMode::Mixed) {
            if (mixedIdx < 0) {
                m_timeModeCombo->addItem(tr("Mixed (elapsed prefix + dated rows)"), 2);
                mixedIdx = m_timeModeCombo->count() - 1;
            }
            m_timeModeCombo->setCurrentIndex(mixedIdx);
        } else {
            if (mixedIdx >= 0)
                m_timeModeCombo->removeItem(mixedIdx);
            m_timeModeCombo->setCurrentIndex(
                m_timeModeCombo->findData(mode == TimeseriesProvider::TimeMode::Relative ? 1 : 0));
        }
    }

    if (mode == TimeseriesProvider::TimeMode::Absolute) {
        m_timeModeBadge->clear();
        m_timeModeBadge->hide();
        return;
    }
    QDateTime anchor = p->relativeAnchor();
    if (!anchor.isValid() && m_registry)
        anchor = m_registry->simulationStart();
    QString text = anchor.isValid()
                       ? tr("Times shown as dates — saved as elapsed time from simulation "
                            "start (%1)")
                             .arg(anchor.toString(openswmmvis::core::swmmDateTimeDisplayFormat()))
                       : tr("Times shown as dates — saved as elapsed time from the "
                            "simulation start");
    if (m_registry) {
        const QDateTime simStart = m_registry->simulationStart();
        if (simStart.isValid() && anchor.isValid() && simStart != anchor)
            text += tr(" — re-anchors to the new start (%1) on next open")
                        .arg(simStart.toString(openswmmvis::core::swmmDateTimeDisplayFormat()));
    }
    m_timeModeBadge->setText(text);
    m_timeModeBadge->show();
}

void TimeseriesEditorDialog::onTimeModeComboChanged_(int index)
{
    if (m_providers.isEmpty() || !m_providers.first())
        return;
    auto *p = m_providers.first().data();

    const int data = m_timeModeCombo->itemData(index).toInt();
    if (data == 2) { // read-only Mixed item — snap back
        refreshTimeModeRow_();
        return;
    }
    const auto newMode = (data == 1) ? TimeseriesProvider::TimeMode::Relative
                                     : TimeseriesProvider::TimeMode::Absolute;
    if (newMode == p->timeMode()) {
        refreshTimeModeRow_();
        return;
    }

    QDateTime anchor;
    if (newMode == TimeseriesProvider::TimeMode::Relative) {
        anchor = m_registry ? m_registry->simulationStart() : QDateTime();
        if (!anchor.isValid()) {
            notifyUser(this, NoticeSeverity::Warning,
                       tr("Cannot switch to relative times: the project has no "
                          "simulation START_DATE."),
                       m_status, 5000);
            refreshTimeModeRow_();
            return;
        }
        if (p->pointCount() > 0 && p->pointAt(0).time < anchor) {
            notifyUser(this, NoticeSeverity::Warning,
                       tr("Cannot switch to relative times: the first point "
                          "(%1) precedes the simulation start (%2), so its "
                          "elapsed time would be negative.")
                           .arg(p->pointAt(0).time.toString(
                                    openswmmvis::core::swmmDateTimeDisplayFormat()),
                                anchor.toString(openswmmvis::core::swmmDateTimeDisplayFormat())),
                       m_status, 6000);
            refreshTimeModeRow_();
            return;
        }
    }

    // Column-wise siblings (SharedGrid) keep one common time vector, so the
    // mode flip applies to every bound provider, mirroring add/paste.
    if (m_undoStack) {
        m_undoStack->beginMacro(tr("Change timeseries time mode"));
        for (const auto &pp : m_providers) {
            if (!pp)
                continue;
            m_undoStack->push(
                new openswmmvis::timeseries::SetTimeModeCommand(pp.data(), newMode, anchor));
        }
        m_undoStack->endMacro();
    } else {
        for (const auto &pp : m_providers)
            if (pp)
                pp->setTimeMode(newMode, anchor);
    }
    refreshTimeModeRow_();
}

void TimeseriesEditorDialog::onSourceModeRadioToggled_()
{
    if (m_providers.isEmpty() || !m_providers.first())
        return;
    auto *p = m_providers.first().data();

    TimeseriesProvider::SourceMode newMode = p->sourceMode();
    if (m_radioInline->isChecked())
        newMode = TimeseriesProvider::SourceMode::Inline;
    else if (m_radioExternal->isChecked())
        newMode = TimeseriesProvider::SourceMode::ExternalFile;
    else if (m_radioGeopackage->isChecked())
        newMode = TimeseriesProvider::SourceMode::GeopackageObserved;

    if (newMode == p->sourceMode()) {
        refreshSourceModeCardForProvider_();
        return;
    }
    if (m_undoStack)
        m_undoStack->push(new openswmmvis::timeseries::ChangeSourceModeCommand(p, newMode));
    else
        p->setSourceMode(newMode);
    refreshSourceModeCardForProvider_();
}

int TimeseriesEditorDialog::linkExternalFile(const QString &path, const QString &columnSelector)
{
    if (m_providers.isEmpty() || !m_providers.first())
        return 0;
    auto *p = m_providers.first().data();
    QStringList headers;
    QString error;
    bool fabricated = false;
    const int n =
        loadExternalFileIntoProvider_(p, path, columnSelector, &headers, &error, &fabricated);
    populateColumnCombo_(headers, columnSelector, fabricated);
    refreshSourceModeCardForProvider_();
    if (!error.isEmpty())
        notifyUser(this, NoticeSeverity::Error, error, m_status, 6000);
    return n;
}

void TimeseriesEditorDialog::populateColumnCombo_(const QStringList &headers,
                                                  const QString &columnSelector,
                                                  bool fabricatedHeaders)
{
    if (!m_extColumnCombo)
        return;
    m_extHeadersFabricated = fabricatedHeaders;
    // Each item carries the REAL header name as userData — never the display
    // text (B3 — combo display and provider state must agree). Display-only
    // names (headerless placeholder, "col_N", .dat "value") carry an empty
    // string instead, so selecting one cannot leak an unresolvable name into
    // the provider's columnSelector.
    QSignalBlocker b(m_extColumnCombo);
    m_extColumnCombo->clear();
    if (headers.isEmpty()) {
        m_extColumnCombo->addItem(tr("(no header — single column)"), QString());
        return;
    }

    // Display-only "col_N" / .dat "value" names carry an EMPTY selector, so
    // picking one can never persist a name the engine cannot resolve; only
    // the first (index 0) is loadable, enforced in onColumnSelectorChanged_
    // (review B-4).
    for (const QString &h : std::as_const(headers))
        m_extColumnCombo->addItem(h, fabricatedHeaders ? QString() : h);

    if (columnSelector.isEmpty())
        return;

    // Case-insensitive match — engine parity (find_column). A headerless file
    // resolves NO name, so a stored one is unresolvable there by definition.
    int found = -1;
    if (!fabricatedHeaders) {
        for (int i = 0; i < headers.size(); ++i) {
            if (headers.at(i).compare(columnSelector, Qt::CaseInsensitive) == 0) {
                found = i;
                break;
            }
        }
    }
    if (found < 0) {
        // The stored column cannot be resolved in this file (headers changed
        // under a saved model, or the file has no header row). Show it as its
        // own item instead of silently leaving item 0 selected — the engine
        // refuses to open such a reference, so the user has to see it
        // (review B-3): combo display and provider state stay equal.
        m_extColumnCombo->addItem(fabricatedHeaders
                                      ? tr("%1 (file has no header row)").arg(columnSelector)
                                      : tr("%1 (not in file)").arg(columnSelector),
                                  columnSelector);
        found = m_extColumnCombo->count() - 1;
    }
    m_extColumnCombo->setCurrentIndex(found);
}

void TimeseriesEditorDialog::onBrowseExternalFile_()
{
    if (m_providers.isEmpty() || !m_providers.first())
        return;
    auto *p = m_providers.first().data();

    const QString path = openswmmvis::ui::FileOpenDialog::getOpenFileName(
        QStringLiteral("timeseries"), this, tr("Choose timeseries file"),
        p->filePath().isEmpty() ? QString() : QFileInfo(p->filePath()).absolutePath(),
        tr("Timeseries (*.csv *.tsv *.tsf *.dat *.txt);;All files (*)"));
    if (path.isEmpty())
        return;

    QStringList headers;
    QString error;
    bool fabricated = false;
    const int n =
        loadExternalFileIntoProvider_(p, path, /*column=*/QString(), &headers, &error, &fabricated);

    // Populate the column-selector combo from the header row, then align the
    // provider's columnSelector with the item the combo now SHOWS (item 0).
    // Loading with an empty selector reads the first data column, so this is
    // a metadata-only sync — no reload needed (B3: Browse used to leave the
    // combo on item 0 while columnSelector stayed "").
    //
    // Only REAL header names are synced: fabricated ones (.dat's "value"
    // placeholder, a headerless file's "col_N") don't exist in the file, so
    // persisting them in a "path:col" token would fail the engine's
    // column-by-name lookup — "" (first data column) is the correct stored
    // selector for those files. readColumn reports fabrication directly, so
    // this no longer pattern-matches the fabricated name (a real file may
    // legitimately have a column called "col_1").
    populateColumnCombo_(headers, /*columnSelector=*/QString(), fabricated);
    if (!fabricated && !headers.isEmpty())
        p->setFileSource(path, headers.first(), QFileInfo(path).lastModified());
    refreshSourceModeCardForProvider_();
    if (!error.isEmpty())
        notifyUser(this, NoticeSeverity::Error, error, m_status, 6000);
    else if (n <= 0)
        notifyUser(this, NoticeSeverity::Warning,
                   tr("File parse returned 0 points — check format."), m_status, 4000);
    else if (m_status)
        m_status->showMessage(
            tr("Loaded %1 point(s) from %2").arg(n).arg(QFileInfo(path).fileName()), 4000);
}

void TimeseriesEditorDialog::onColumnSelectorChanged_(int index)
{
    if (index < 0 || m_providers.isEmpty() || !m_providers.first())
        return;
    auto *p = m_providers.first().data();
    if (p->filePath().isEmpty())
        return;

    // A headerless file gives the engine nothing to match a column name
    // against — only its first data column is addressable (via an empty
    // selector). Refuse the pick instead of writing a token the engine
    // cannot resolve (review B-4 / risk R1).
    if (m_extHeadersFabricated && index > 0) {
        notifyUser(this, NoticeSeverity::Warning,
                   tr("%1 has no header row, so only its first column can be "
                      "selected — a \"col_N\" name cannot be saved or read back. "
                      "Add a header row to bind another column.")
                       .arg(QFileInfo(p->filePath()).fileName()),
                   m_status, 8000);
        // Refuse the pick: put the combo back on the item that matches what
        // the provider actually holds, so display and state stay equal.
        QSignalBlocker b(m_extColumnCombo);
        const int keep = m_extColumnCombo->findData(p->columnSelector());
        m_extColumnCombo->setCurrentIndex(keep >= 0 ? keep : 0);
        return;
    }

    // userData carries the real header name (empty for the headerless
    // placeholder) — never the display text (B3).
    const QString col = m_extColumnCombo->itemData(index).toString();
    QString error;
    loadExternalFileIntoProvider_(p, p->filePath(), col, /*headersOut=*/nullptr, &error);
    refreshSourceModeCardForProvider_();
    if (!error.isEmpty())
        notifyUser(this, NoticeSeverity::Error, error, m_status, 6000);
}

void TimeseriesEditorDialog::onReloadExternalFile_()
{
    if (m_providers.isEmpty() || !m_providers.first())
        return;
    auto *p = m_providers.first().data();
    if (p->filePath().isEmpty())
        return;
    const QString col = m_extColumnCombo ? m_extColumnCombo->currentData().toString() : QString();
    QString error;
    const int n = loadExternalFileIntoProvider_(p, p->filePath(), col,
                                                /*headersOut=*/nullptr, &error);
    refreshSourceModeCardForProvider_();
    if (m_status)
        m_status->showMessage(error.isEmpty() ? tr("Reloaded %1 point(s)").arg(n) : error,
                              error.isEmpty() ? 3000 : 6000);
}

void TimeseriesEditorDialog::onDetachToInline_()
{
    if (m_providers.isEmpty() || !m_providers.first())
        return;
    auto *p = m_providers.first().data();
    // Strip file metadata + flip to Inline. Points stay in the provider
    // (they were loaded into the read-through cache by loadExternalFile…).
    if (m_undoStack)
        m_undoStack->beginMacro(tr("Detach to Inline"));
    p->setFileSource(QString(), QString(), QDateTime());
    if (m_undoStack)
        m_undoStack->push(new openswmmvis::timeseries::ChangeSourceModeCommand(
            p, TimeseriesProvider::SourceMode::Inline));
    else
        p->setSourceMode(TimeseriesProvider::SourceMode::Inline);
    if (m_undoStack)
        m_undoStack->endMacro();
    refreshSourceModeCardForProvider_();
    if (m_status)
        m_status->showMessage(tr("Detached from file — points are now inline."), 4000);
}

int TimeseriesEditorDialog::loadExternalFileIntoProvider_(TimeseriesProvider *p,
                                                          const QString &path,
                                                          const QString &columnSelector,
                                                          QStringList *columnHeadersOut,
                                                          QString *errorOut, bool *fabricatedOut)
{
    if (errorOut)
        errorOut->clear();
    if (fabricatedOut)
        *fabricatedOut = false;
    // Re-entrancy counter — a value >1 means a signal slot fired the load
    // again while we were still inside it (a feedback loop is a plausible
    // stall cause, e.g. populating the column combo refires onColumnSelectorChanged_).
    static thread_local int s_depth = 0;
    struct DepthGuard {
        DepthGuard() { ++s_depth; }
        ~DepthGuard() { --s_depth; }
    } depth;
    QElapsedTimer tTotal;
    tTotal.start();
    qCDebug(lcTsLoadDialog) << "loadExternalFileIntoProvider_ ENTER depth=" << s_depth
                            << "path=" << path << "column=" << columnSelector;

    if (!p || path.isEmpty()) {
        qCDebug(lcTsLoadDialog) << "  early return: null provider or empty path";
        return 0;
    }

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qCWarning(lcTsLoadDialog) << "  QFile::open FAILED" << f.errorString();
        if (errorOut)
            *errorOut = tr("Cannot open %1 — %2").arg(QFileInfo(path).fileName(), f.errorString());
        return 0;
    }
    qCDebug(lcTsLoadDialog) << "  file size =" << f.size() << "bytes";
    QTextStream in(&f);
    in.setEncoding(QStringConverter::Utf8);

    // SWMM .dat files use a different lexical syntax (whitespace-or-comma
    // separated, no header, with cached-date semantics across 2-token vs
    // 3-token rows). Branch to the engine-faithful parser; CSV / TSV / TXT
    // continue through the header-aware path below.
    if (QFileInfo(path).suffix().compare(QStringLiteral("dat"), Qt::CaseInsensitive) == 0) {
        // .dat has no header — fabricate one placeholder column name so the
        // grid / chart / column selector all have something to bind to. It is
        // a placeholder, not a real column: never persist it in a token.
        const QStringList headers{QStringLiteral("value")};
        if (columnHeadersOut)
            *columnHeadersOut = headers;
        if (fabricatedOut)
            *fabricatedOut = true;

        openswmmvis::io::SwmmDatState state;
        // Anchor for "elapsed-only" .dat files (no date tokens) — the engine
        // uses the simulation start date, but the GUI has no equivalent
        // here. 2000-01-01 keeps the points in a reasonable, non-1899 range
        // so the chart's date axis renders intelligibly.
        state.lastDateJulian = openswmmvis::core::qDateTimeToSwmmDateTime(
            QDateTime(QDate(2000, 1, 1), QTime(0, 0), Qt::UTC));

        QVector<TimeseriesPoint> pts;
        QElapsedTimer tParse;
        tParse.start();
        qint64 linesRead = 0, linesAccepted = 0, lastLogLines = 0;
        qint64 lastLogElapsed = 0;
        while (!in.atEnd()) {
            const QString line = in.readLine();
            ++linesRead;
            double tJ = 0.0, v = 0.0;
            if (openswmmvis::io::parseSwmmDatLine(line, state, tJ, v)) {
                pts.push_back({openswmmvis::core::swmmDateTimeToQDateTime(tJ), v});
                ++linesAccepted;
            }
            // Heartbeat every ~1s so we can see *where* a hang occurs.
            const qint64 nowMs = tParse.elapsed();
            if (nowMs - lastLogElapsed >= 1000) {
                qCDebug(lcTsLoadDialog)
                    << "  parse heartbeat: linesRead=" << linesRead << "accepted=" << linesAccepted
                    << "lines/sec (last window)=" << (linesRead - lastLogLines);
                lastLogLines = linesRead;
                lastLogElapsed = nowMs;
            }
        }
        qCDebug(lcTsLoadDialog) << "  .dat parse DONE linesRead=" << linesRead
                                << "accepted=" << linesAccepted << "in" << tParse.elapsed() << "ms";

        QElapsedTimer tSet;
        tSet.start();
        p->setFileSource(path, /*columnSelector=*/QString(), QFileInfo(path).lastModified());
        qCDebug(lcTsLoadDialog) << "  calling setAllPoints with" << pts.size() << "points";
        p->setAllPoints(pts);
        qCDebug(lcTsLoadDialog) << "  setAllPoints + setFileSource took" << tSet.elapsed() << "ms";

        QElapsedTimer tMode;
        tMode.start();
        p->setSourceMode(TimeseriesProvider::SourceMode::ExternalFile);
        qCDebug(lcTsLoadDialog) << "  setSourceMode took" << tMode.elapsed() << "ms";
        qCDebug(lcTsLoadDialog) << "loadExternalFileIntoProvider_ EXIT (.dat) total"
                                << tTotal.elapsed() << "ms";
        return pts.size();
    }

    // CSV / TSV / PCSWMM .tsf — the shared column-file util (spec §4 task 1).
    // Header enumeration (incl. the header-vs-data probe + "col_N"
    // fabrication that used to live inline here), TSF "IDs:" 3-row header
    // handling, AM/PM datetimes and the column-selector resolution all
    // mirror the engine's MultiColumnSeriesFile rules.
    QStringList headers;
    QVector<openswmmvis::ui::ExternalSeriesPoint> raw;
    QString parseError;
    QElapsedTimer tParse;
    tParse.start();
    bool fabricated = false;
    const int n =
        openswmmvis::ui::readColumn(path, columnSelector, raw, &headers, &parseError, &fabricated);
    if (columnHeadersOut)
        *columnHeadersOut = headers;
    if (fabricatedOut)
        *fabricatedOut = fabricated;
    if (n < 0) {
        qCWarning(lcTsLoadDialog) << "  readColumn FAILED:" << parseError;
        if (errorOut)
            *errorOut = parseError;
        // The load failed — typically a column this file does not contain,
        // which is a hard error in the engine too (review B-3). When the
        // provider is already bound to THIS file, drop its points: leaving the
        // previously loaded column on screen under the requested selector is
        // exactly the silent substitution this fix removes. A failed Browse to
        // a *different* file is left alone, so it cannot discard the series
        // the user still has.
        if (p->sourceMode() == TimeseriesProvider::SourceMode::ExternalFile &&
            p->filePath() == path) {
            p->setFileSource(path, columnSelector, QFileInfo(path).lastModified());
            p->setAllPoints({});
        }
        return 0;
    }
    qCDebug(lcTsLoadDialog) << "  readColumn:" << n << "point(s)," << headers.size()
                            << "column(s) in" << tParse.elapsed() << "ms";

    QVector<TimeseriesPoint> pts;
    pts.reserve(raw.size());
    for (const auto &sp : std::as_const(raw))
        pts.push_back({openswmmvis::core::swmmDateTimeToQDateTime(sp.timeJulian), sp.value});

    // Record file metadata + push points into the provider (via setAllPoints
    // so the monotone-time invariant is validated). Source mode flips to
    // ExternalFile so the grid + chart go read-only.
    p->setFileSource(path, columnSelector, QFileInfo(path).lastModified());
    p->setAllPoints(pts);
    p->setSourceMode(TimeseriesProvider::SourceMode::ExternalFile);
    return pts.size();
}

// ─────────────────────────────────────────────────────────────────────────────
// Transform panel — numeric Rotate / Scale (Phase 6.7.3.5 follow-up)
// ─────────────────────────────────────────────────────────────────────────────

void TimeseriesEditorDialog::buildTransformPanel_()
{
    auto *outer = qobject_cast<QVBoxLayout *>(layout());
    if (!outer)
        return;

    m_transformPanel = new QFrame(this);
    m_transformPanel->setFrameShape(QFrame::StyledPanel);
    m_transformPanel->setObjectName(QStringLiteral("transformPanel"));

    auto *row = new QHBoxLayout(m_transformPanel);
    row->setContentsMargins(8, 4, 8, 4);

    // ── Rotate group ────────────────────────────────────────────────────────
    m_rotateGroup = new QFrame(m_transformPanel);
    auto *rotLay = new QHBoxLayout(m_rotateGroup);
    rotLay->setContentsMargins(0, 0, 0, 0);
    rotLay->addWidget(new QLabel(tr("Rotate:"), m_rotateGroup));

    m_rotateUseCentroid = new QCheckBox(tr("centroid pivot"), m_rotateGroup);
    m_rotateUseCentroid->setChecked(true);
    rotLay->addWidget(m_rotateUseCentroid);

    rotLay->addWidget(new QLabel(tr("pivot t:"), m_rotateGroup));
    m_rotatePivotTimeEdit = new QDateTimeEdit(m_rotateGroup);
    m_rotatePivotTimeEdit->setDisplayFormat(openswmmvis::core::swmmDateTimeDisplayFormat());
    m_rotatePivotTimeEdit->setCalendarPopup(true);
    m_rotatePivotTimeEdit->setTimeSpec(Qt::UTC);
    m_rotatePivotTimeEdit->setEnabled(false); // centroid by default
    rotLay->addWidget(m_rotatePivotTimeEdit);

    rotLay->addWidget(new QLabel(tr("v:"), m_rotateGroup));
    m_rotatePivotValueEdit = new QDoubleSpinBox(m_rotateGroup);
    m_rotatePivotValueEdit->setRange(-1e12, 1e12);
    m_rotatePivotValueEdit->setDecimals(6);
    m_rotatePivotValueEdit->setEnabled(false);
    rotLay->addWidget(m_rotatePivotValueEdit);

    rotLay->addWidget(new QLabel(tr("angle°:"), m_rotateGroup));
    m_rotateAngleEdit = new QDoubleSpinBox(m_rotateGroup);
    m_rotateAngleEdit->setRange(-360.0, 360.0);
    m_rotateAngleEdit->setDecimals(2);
    rotLay->addWidget(m_rotateAngleEdit);

    m_rotateApplyBtn = new QPushButton(tr("Apply"), m_rotateGroup);
    rotLay->addWidget(m_rotateApplyBtn);

    row->addWidget(m_rotateGroup);

    // ── Scale group ─────────────────────────────────────────────────────────
    m_scaleGroup = new QFrame(m_transformPanel);
    auto *sclLay = new QHBoxLayout(m_scaleGroup);
    sclLay->setContentsMargins(0, 0, 0, 0);
    sclLay->addWidget(new QLabel(tr("Scale:"), m_scaleGroup));

    m_scaleUseCentroid = new QCheckBox(tr("centroid anchor"), m_scaleGroup);
    m_scaleUseCentroid->setChecked(true);
    sclLay->addWidget(m_scaleUseCentroid);

    sclLay->addWidget(new QLabel(tr("anchor t:"), m_scaleGroup));
    m_scaleAnchorTimeEdit = new QDateTimeEdit(m_scaleGroup);
    m_scaleAnchorTimeEdit->setDisplayFormat(openswmmvis::core::swmmDateTimeDisplayFormat());
    m_scaleAnchorTimeEdit->setCalendarPopup(true);
    m_scaleAnchorTimeEdit->setTimeSpec(Qt::UTC);
    m_scaleAnchorTimeEdit->setEnabled(false);
    sclLay->addWidget(m_scaleAnchorTimeEdit);

    sclLay->addWidget(new QLabel(tr("v:"), m_scaleGroup));
    m_scaleAnchorValueEdit = new QDoubleSpinBox(m_scaleGroup);
    m_scaleAnchorValueEdit->setRange(-1e12, 1e12);
    m_scaleAnchorValueEdit->setDecimals(6);
    m_scaleAnchorValueEdit->setEnabled(false);
    sclLay->addWidget(m_scaleAnchorValueEdit);

    sclLay->addWidget(new QLabel(tr("scaleX:"), m_scaleGroup));
    m_scaleXEdit = new QDoubleSpinBox(m_scaleGroup);
    m_scaleXEdit->setRange(-1e6, 1e6);
    m_scaleXEdit->setDecimals(4);
    m_scaleXEdit->setValue(1.0);
    sclLay->addWidget(m_scaleXEdit);

    sclLay->addWidget(new QLabel(tr("scaleY:"), m_scaleGroup));
    m_scaleYEdit = new QDoubleSpinBox(m_scaleGroup);
    m_scaleYEdit->setRange(-1e6, 1e6);
    m_scaleYEdit->setDecimals(4);
    m_scaleYEdit->setValue(1.0);
    sclLay->addWidget(m_scaleYEdit);

    m_scaleApplyBtn = new QPushButton(tr("Apply"), m_scaleGroup);
    sclLay->addWidget(m_scaleApplyBtn);

    row->addWidget(m_scaleGroup);
    row->addStretch(1);

    // Insert below source-mode card (index 2: toolbar=0, sourceCard=1).
    outer->insertWidget(2, m_transformPanel);
    m_transformPanel->hide();

    // Connect "use centroid" toggles → pivot inputs enabled.
    connect(m_rotateUseCentroid, &QCheckBox::toggled, this, [this](bool on) {
        m_rotatePivotTimeEdit->setEnabled(!on);
        m_rotatePivotValueEdit->setEnabled(!on);
    });
    connect(m_scaleUseCentroid, &QCheckBox::toggled, this, [this](bool on) {
        m_scaleAnchorTimeEdit->setEnabled(!on);
        m_scaleAnchorValueEdit->setEnabled(!on);
    });

    connect(m_rotateApplyBtn, &QPushButton::clicked, this,
            &TimeseriesEditorDialog::onApplyRotateClicked_);
    connect(m_scaleApplyBtn, &QPushButton::clicked, this,
            &TimeseriesEditorDialog::onApplyScaleClicked_);
}

void TimeseriesEditorDialog::onChartEditModeChanged_()
{
    if (!m_transformPanel || !m_chartView)
        return;
    const auto m = m_chartView->editMode();
    using EM = TimeseriesEditChartView::EditMode;
    const bool showRot = (m == EM::RotatePoints);
    const bool showScl = (m == EM::ScalePoints);
    m_rotateGroup->setVisible(showRot);
    m_scaleGroup->setVisible(showScl);
    m_transformPanel->setVisible(showRot || showScl);
}

namespace
{

using openswmmvis::timeseries::BulkTransformCommand;
using openswmmvis::timeseries::TimeseriesPoint;
using openswmmvis::timeseries::TimeseriesProvider;

/*! \brief Snapshot the selected points; empty selection ⇒ all points.
 * @param[in] chartSelection Borrowed indices returned verbatim when nonempty, including
 *   duplicates/out-of-range.
 * @param[in] pointCount Nonnegative provider count used to synthesize all rows for empty selection.
 * @return Owning copied selection or contiguous 0..pointCount-1. Does not snapshot points or
 *   validate explicit rows.
 */
QVector<int> resolveSelectionIndices(const QVector<int> &chartSelection, int pointCount)
{
    if (!chartSelection.isEmpty())
        return chartSelection;
    QVector<int> all;
    all.reserve(pointCount);
    for (int i = 0; i < pointCount; ++i)
        all.push_back(i);
    return all;
}

/*! \brief Compute the centroid of the selected (time-ms, value) pairs.
 * @param[in] p Required borrowed provider when selection nonempty; no null guard.
 * @param[in] sel Borrowed index list; invalid indices skipped in sums but STILL included in
 *   denominator.
 * @return Arithmetic time-ms-since-epoch/value means divided by full selection length, or (0,0) for
 *   empty; duplicates count repeatedly. No unit normalization, finite filtering or provider edits.
 */
QPair<double, double> centroidOf(const TimeseriesProvider *p, const QVector<int> &sel)
{
    if (sel.isEmpty())
        return {0.0, 0.0};
    double tSum = 0.0, vSum = 0.0;
    for (int i : sel) {
        if (i < 0 || i >= p->pointCount())
            continue;
        tSum += static_cast<double>(p->pointAt(i).time.toMSecsSinceEpoch());
        vSum += p->pointAt(i).value;
    }
    return {tSum / sel.size(), vSum / sel.size()};
}

} // namespace

void TimeseriesEditorDialog::onApplyRotateClicked_()
{
    if (m_providers.isEmpty() || !m_providers.first() || !m_chartView)
        return;
    auto *p = m_providers.first().data();
    if (p->sourceMode() != TimeseriesProvider::SourceMode::Inline) {
        if (m_status)
            m_status->showMessage(tr("Rotate disabled: this series comes from an external file or "
                                     "observation dataset."),
                                  4000);
        return;
    }

    const QVector<int> sel =
        resolveSelectionIndices(m_chartView->selectedIndices(), p->pointCount());
    if (sel.isEmpty())
        return;

    // Pivot: centroid (default) or numeric. Times work in ms-since-epoch.
    double pivotT = 0.0, pivotV = 0.0;
    if (m_rotateUseCentroid->isChecked()) {
        const auto c = centroidOf(p, sel);
        pivotT = c.first;
        pivotV = c.second;
    } else {
        pivotT = static_cast<double>(m_rotatePivotTimeEdit->dateTime().toMSecsSinceEpoch());
        pivotV = m_rotatePivotValueEdit->value();
    }
    const double angleRad = m_rotateAngleEdit->value() * (swmmunits::kPiExact / 180.0);
    const double cosT = std::cos(angleRad);
    const double sinT = std::sin(angleRad);

    // Build the full transformed point list (selected points rotated; others unchanged).
    const auto currentPts = p->points();
    QVector<TimeseriesPoint> newPts = currentPts;
    const QSet<int> selSet(sel.begin(), sel.end());
    for (int i : sel) {
        if (i < 0 || i >= newPts.size())
            continue;
        const double t = static_cast<double>(currentPts.at(i).time.toMSecsSinceEpoch());
        const double v = currentPts.at(i).value;
        const double dt = t - pivotT;
        const double dv = v - pivotV;
        const double newT = pivotT + dt * cosT - dv * sinT;
        const double newV = pivotV + dt * sinT + dv * cosT;
        newPts[i].time = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(newT), Qt::UTC);
        newPts[i].value = newV;
    }

    // Sort: rotation can reorder rows; we re-sort by time before pushing to the
    // provider so the monotone gate sees a sorted candidate. If unique-time
    // invariant is violated post-sort the provider rejects atomically.
    std::sort(newPts.begin(), newPts.end(),
              [](const TimeseriesPoint &a, const TimeseriesPoint &b) { return a.time < b.time; });

    if (m_undoStack)
        m_undoStack->push(new BulkTransformCommand(
            p, std::move(newPts), tr("Rotate %1°").arg(m_rotateAngleEdit->value())));
    else
        p->setAllPoints(std::move(newPts));
    Q_UNUSED(selSet);
}

void TimeseriesEditorDialog::onApplyScaleClicked_()
{
    if (m_providers.isEmpty() || !m_providers.first() || !m_chartView)
        return;
    auto *p = m_providers.first().data();
    if (p->sourceMode() != TimeseriesProvider::SourceMode::Inline) {
        if (m_status)
            m_status->showMessage(tr("Scale disabled: this series comes from an external file or "
                                     "observation dataset."),
                                  4000);
        return;
    }

    const QVector<int> sel =
        resolveSelectionIndices(m_chartView->selectedIndices(), p->pointCount());
    if (sel.isEmpty())
        return;

    double anchorT = 0.0, anchorV = 0.0;
    if (m_scaleUseCentroid->isChecked()) {
        const auto c = centroidOf(p, sel);
        anchorT = c.first;
        anchorV = c.second;
    } else {
        anchorT = static_cast<double>(m_scaleAnchorTimeEdit->dateTime().toMSecsSinceEpoch());
        anchorV = m_scaleAnchorValueEdit->value();
    }
    const double sX = m_scaleXEdit->value();
    const double sY = m_scaleYEdit->value();

    const auto currentPts = p->points();
    QVector<TimeseriesPoint> newPts = currentPts;
    for (int i : sel) {
        if (i < 0 || i >= newPts.size())
            continue;
        const double t = static_cast<double>(currentPts.at(i).time.toMSecsSinceEpoch());
        const double v = currentPts.at(i).value;
        const double newT = anchorT + (t - anchorT) * sX;
        const double newV = anchorV + (v - anchorV) * sY;
        newPts[i].time = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(newT), Qt::UTC);
        newPts[i].value = newV;
    }
    std::sort(newPts.begin(), newPts.end(),
              [](const TimeseriesPoint &a, const TimeseriesPoint &b) { return a.time < b.time; });

    if (m_undoStack)
        m_undoStack->push(
            new BulkTransformCommand(p, std::move(newPts), tr("Scale (×%1, ×%2)").arg(sX).arg(sY)));
    else
        p->setAllPoints(std::move(newPts));
}

// ─────────────────────────────────────────────────────────────────────────────
// List pane CRUD (Phase 6.7.3-CRUD) — mirrors HydrographGroupEditor's three-
// pane convention: left list of all series + filter + New/Delete/Rename
// buttons; selection drives which provider the grid + chart are bound to.
// ─────────────────────────────────────────────────────────────────────────────

void TimeseriesEditorDialog::buildListPane_()
{
    if (!m_splitter || !m_registry)
        return;

    m_listPane = new QWidget(m_splitter);
    auto *v = new QVBoxLayout(m_listPane);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);

    // Filter line edit (matches HydrographGroupEditor convention).
    m_listFilterEdit = new QLineEdit(m_listPane);
    m_listFilterEdit->setPlaceholderText(tr("Search series…"));
    m_listFilterEdit->setClearButtonEnabled(true);
    v->addWidget(m_listFilterEdit);

    // List view over a filter proxy that wraps the registry-backed model.
    m_listModel = new TimeseriesListModel(this);
    m_listModel->setRegistry(m_registry);
    m_listModel->setRenameHandler([this](TimeseriesProvider *live, const QString &name) {
        return renameSeries(m_registry.data(), m_projectUndo.data(), live, name);
    });
    // Rows whose series holds an unapplied draft read in italics.
    m_draftMarks = new DraftMarkProxyModel(this);
    m_draftMarks->setSourceModel(m_listModel);
    m_draftMarks->setHasDraft([this](int row) {
        TimeseriesProvider *live = m_listModel->providerAt(row);
        for (const auto &d : std::as_const(m_drafts))
            if (live && d.live == live)
                return !d.copy->content().sameAs(live->content());
        return false;
    });
    connect(m_session, &DataObjectDraftSession::changed, m_draftMarks,
            &DraftMarkProxyModel::refreshMarks);
    m_listProxy = new QSortFilterProxyModel(this);
    m_listProxy->setSourceModel(m_draftMarks);
    m_listProxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_listProxy->setSortCaseSensitivity(Qt::CaseInsensitive);
    m_listProxy->sort(0, Qt::AscendingOrder);

    m_listView = new QListView(m_listPane);
    // Named lookup for tests: a bare findChild<QListView*> can land on a
    // QComboBox's internal popup view (e.g. the time-mode combo) instead.
    m_listView->setObjectName(QStringLiteral("seriesListView"));
    m_listView->setModel(m_listProxy);
    m_listView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_listView->setEditTriggers(QAbstractItemView::SelectedClicked |
                                QAbstractItemView::EditKeyPressed);
    m_listView->setAlternatingRowColors(true);
    v->addWidget(m_listView, /*stretch=*/1);

    // Bottom button row: New / Delete / Rename.
    auto *btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, 0, 0, 0);
    btnRow->setSpacing(2);

    auto makeBtn = [this](const QString &iconAlias, const QString &text, const QString &tip) {
        auto *b = new QToolButton(m_listPane);
        b->setIcon(openswmmvis::ui::IconFactory::icon(iconAlias));
        b->setText(text);
        b->setToolTip(tip);
        b->setAccessibleName(tip);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setAutoRaise(true);
        return b;
    };
    m_listNewBtn = makeBtn(QStringLiteral("Add"), tr("New"), tr("Create a new time series"));
    m_listDeleteBtn =
        makeBtn(QStringLiteral("Delete"), tr("Delete"), tr("Delete the selected time series"));
    m_listRenameBtn =
        makeBtn(QStringLiteral("Rename"), tr("Rename"), tr("Rename the selected time series"));
    btnRow->addWidget(m_listNewBtn);
    btnRow->addWidget(m_listDeleteBtn);
    btnRow->addWidget(m_listRenameBtn);
    btnRow->addStretch(1);
    v->addLayout(btnRow);

    // Insert as the leftmost pane in the splitter.
    m_splitter->insertWidget(0, m_listPane);

    // Step D — Explicit initial sizes (override sizeHints so the chart
    // pane doesn't collapse to a sliver) + stretch factors that grow the
    // chart preferentially on dialog resize. setSizes is honored as the
    // initial layout; stretch factors govern subsequent resize behavior.
    // QSettings restoreState in Step E.2 overrides these on reopen.
    m_listPane->setMinimumWidth(180);
    if (m_chartView)
        m_chartView->setMinimumWidth(360);
    m_splitter->setSizes({200, 300, 800});
    m_splitter->setStretchFactor(0, 0); // list — narrow, fixed-ish
    m_splitter->setStretchFactor(1, 1); // grid
    m_splitter->setStretchFactor(2, 3); // chart — soaks up extra width

    // Wire signals.
    connect(m_listView->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex &, const QModelIndex &) { onListSelectionChanged_(); });
    connect(m_listFilterEdit, &QLineEdit::textChanged, this,
            &TimeseriesEditorDialog::onListFilterChanged_);
    connect(m_listNewBtn, &QToolButton::clicked, this,
            &TimeseriesEditorDialog::onNewSeriesClicked_);
    connect(m_listDeleteBtn, &QToolButton::clicked, this,
            &TimeseriesEditorDialog::onDeleteSeriesClicked_);
    connect(m_listRenameBtn, &QToolButton::clicked, this,
            &TimeseriesEditorDialog::onRenameSeriesClicked_);

    // Initial Delete/Rename enabled state — no selection yet.
    m_listDeleteBtn->setEnabled(false);
    m_listRenameBtn->setEnabled(false);
}

void TimeseriesEditorDialog::rebindActiveProvider_(TimeseriesProvider *p)
{
    if (!m_contextValid)
        p = nullptr;
    // The outgoing draft keeps its points: an unapplied draft is the user's
    // work, and an unedited one shares its points with the model's series.

    // The toolbar carries every mutation (Edit / Rotate / Scale / Add Row /
    // Delete Row / Paste / Undo / Redo), so its enabled state belongs to
    // "is a series bound?" and has to be re-evaluated on every rebind.
    // createNew() and pickTimeseries()-with-no-initial-name open with the whole
    // toolbar disabled; only the Create-submit path (bindNewProvider_) used to
    // switch it back on. Picking an existing series out of the list landed
    // here instead, which bound the provider, filled the grid and drew the
    // chart but left every editing action grayed out — refreshSourceModeCard's
    // per-action setEnabled cannot undo that, because a disabled QToolBar
    // disables its buttons regardless of the QAction's own state.
    if (m_toolbar)
        m_toolbar->setEnabled(p != nullptr);

    if (!p) {
        m_providers.clear();
        if (m_tableModel)
            m_tableModel->setProviders({});
        if (m_chartView)
            m_chartView->setProvider(nullptr);
        updateStatusBar_();
        refreshSourceModeCardForProvider_();
        return;
    }
    p = draftFor_(p); // the views edit the draft
    m_providers.clear();
    m_providers.push_back(QPointer<TimeseriesProvider>(p));

    // Step F — lazy-load the incoming provider's cache if it's ExternalFile
    // and not currently resident. Inline / Gpkg always report loaded so
    // they no-op here.
    //
    // B3 fix (spec §1.4): the column combo must be repopulated on EVERY
    // series switch — this call used to pass columnHeadersOut = nullptr, so
    // the combo kept the previous series' items (or stayed empty/disabled)
    // and the enable gate in refreshSourceModeCardForProvider_ then read a
    // stale count. When the cache is already resident the headers are
    // re-enumerated cheaply (header row only) instead of re-reading points.
    if (p->sourceMode() == TimeseriesProvider::SourceMode::ExternalFile &&
        !p->filePath().isEmpty()) {
        QStringList headers;
        QString loadError;
        bool fabricated = false;
        if (!p->isPointCacheLoaded()) {
            loadExternalFileIntoProvider_(p, p->filePath(), p->columnSelector(), &headers,
                                          &loadError, &fabricated);
        } else if (QFileInfo(p->filePath())
                       .suffix()
                       .compare(QStringLiteral("dat"), Qt::CaseInsensitive) == 0) {
            headers << QStringLiteral("value"); // .dat placeholder column
            fabricated = true;
        } else {
            headers = openswmmvis::ui::readHeaders(p->filePath(), nullptr, &fabricated);
        }
        populateColumnCombo_(headers, p->columnSelector(), fabricated);
        // A stored column that no longer exists in the file is the review's
        // B-3 case: the engine refuses to open it, so say so here rather than
        // charting some other column.
        if (!loadError.isEmpty() && m_status)
            m_status->showMessage(loadError, 8000);
    } else if (m_extColumnCombo) {
        // Risk R5: switching to an Inline / path-less series used to leave the
        // previous series' column items in the (disabled) combo.
        QSignalBlocker b(m_extColumnCombo);
        m_extColumnCombo->clear();
        m_extHeadersFabricated = false;
    }

    if (m_tableModel)
        m_tableModel->setProviders({p});
    if (m_chartView)
        m_chartView->setProvider(p);
    wireProviderSignals_();
    updateStatusBar_();
    refreshSourceModeCardForProvider_();
    setWindowTitle(tr("Time Series Editor — %1").arg(p->name()));

    // Step B — fit chart axes to the newly bound series on every switch.
    // Skip when the series has no points (degenerate axis range otherwise).
    if (m_chartView && p->pointCount() > 0)
        m_chartView->zoomToExtent();
}

void TimeseriesEditorDialog::onListSelectionChanged_()
{
    if (!m_contextValid)
        return;
    if (!m_listView || !m_listModel || !m_listProxy)
        return;
    const QModelIndex prx = m_listView->currentIndex();
    const bool hasSelection = prx.isValid();
    if (m_listDeleteBtn)
        m_listDeleteBtn->setEnabled(hasSelection);
    if (m_listRenameBtn)
        m_listRenameBtn->setEnabled(hasSelection);
    if (!hasSelection) {
        rebindActiveProvider_(nullptr);
        return;
    }
    const QModelIndex src = m_listProxy->mapToSource(prx);
    auto *p = m_listModel->providerAt(src.row());
    rebindActiveProvider_(p);
}

void TimeseriesEditorDialog::onListFilterChanged_(const QString &text)
{
    if (m_listProxy)
        m_listProxy->setFilterFixedString(text);
}

void TimeseriesEditorDialog::onNewSeriesClicked_()
{
    if (!m_registry)
        return;
    // Create with a default-unique name and start inline-rename on the new
    // row. The list view already routes setData through the registry.
    QString name = QStringLiteral("TS1");
    for (int i = 2; i < 9999 && m_registry->hasName(name); ++i)
        name = QStringLiteral("TS%1").arg(i);
    // New inline series default to the SWMM time-only form (elapsed times
    // from the simulation start) — the legacy GUI's blank-date default.
    // Requires a known simulation start; otherwise the series stays
    // Absolute and the user can flip it once START_DATE is set.
    const auto setup = [start = m_registry->simulationStart()](TimeseriesProvider *p) {
        if (start.isValid())
            p->setTimeMode(TimeseriesProvider::TimeMode::Relative, start);
        return true;
    };
    if (!DataObjectDraftSession::commit({createObjectEdit(m_registry.data(), name, setup)},
                                        m_projectUndo, tr("Create time series %1").arg(name)))
        return;
    auto *p = m_registry->findByName(name);
    if (!p)
        return;
    m_session->noteApplied(tr("Created %1").arg(name));
    const int row = m_listModel ? m_listModel->rowOf(p) : -1;
    if (row >= 0 && m_listView) {
        const QModelIndex src = m_listModel->index(row, 0);
        const QModelIndex prx = viewIndexOf(m_listView, src);
        m_listView->setCurrentIndex(prx);
        m_listView->edit(prx);
    }
}

void TimeseriesEditorDialog::onDeleteSeriesClicked_()
{
    if (!m_registry || !m_listView)
        return;
    const QModelIndex prx = m_listView->currentIndex();
    if (!prx.isValid())
        return;
    const QModelIndex src = m_listProxy->mapToSource(prx);
    QPointer<TimeseriesProvider> p = m_listModel->providerAt(src.row());
    if (!p)
        return;

    // Plan D8 — say what the engine detaches, and that Undo will not re-attach it.
    QString text = tr("Delete time series “%1”?").arg(p->name());
    void *engine = m_registry->engineHandle();
    const QString uses = dataObjectUses(engine, swmm_table_analyze_impact,
                                        TimeseriesRegistry::engineTableIndex(engine, p->name()));
    if (!uses.isEmpty())
        text += QLatin1String("\n\n") + uses + QLatin1Char(' ') +
                tr("Those uses are removed or cleared with it; Undo brings back the series and "
                   "its data, but not those uses.");
    const auto choice = QMessageBox::question(this, tr("Delete time series"), text,
                                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (choice != QMessageBox::Yes || !m_contextValid || !m_registry || !p)
        return;

    const QString name = p->name();
    // Also fires providerAboutToBeRemoved → list updates, draft dropped.
    const auto restore = [registry = m_registry, name, engine = m_registry->engineHandle(),
                          kept = p->content()](TimeseriesProvider *revived) {
        return writeSeries(registry, revived, name, engine, kept);
    };
    if (!DataObjectDraftSession::commit({deleteObjectEdit(m_registry.data(), name, restore)},
                                        m_projectUndo, tr("Delete time series %1").arg(name)))
        return;
    m_session->noteApplied(tr("Deleted %1").arg(name));
    // Selection auto-clears; rebind to whatever's now-current (or null).
    onListSelectionChanged_();
}

void TimeseriesEditorDialog::onRenameSeriesClicked_()
{
    if (!m_listView)
        return;
    const QModelIndex prx = m_listView->currentIndex();
    if (prx.isValid())
        m_listView->edit(prx);
}

} // namespace openswmmvis::ui
