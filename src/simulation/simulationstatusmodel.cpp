/**
 * @file      simulationstatusmodel.cpp
 * @brief     Data record for one simulation run.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "simulation/simulationstatusmodel.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "swmmvisprojectwindow.h"

#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QFont>
#include <QStyle>

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

SimulationStatusModel::SimulationStatusModel(QObject *parent) : QAbstractItemModel(parent) {}

// ---------------------------------------------------------------------------
// Mutators (called on GUI thread)
// ---------------------------------------------------------------------------

int SimulationStatusModel::addJob(const QString &instanceName, const QString &inpPath,
                                  const QString &engineVersion)
{
    return appendModelJob(nullptr, instanceName, inpPath, engineVersion,
                          SimulationJobStatus::Running);
}

int SimulationStatusModel::appendModelJob(SWMMVisProjectWindow *model, const QString &instanceName,
                                          const QString &inpPath, const QString &engineVersion,
                                          SimulationJobStatus status)
{
    const QPointer<SimulationStatusModel> guard(this);
    const int id = m_nextId++;
    const int row = m_jobs.size();

    beginInsertRows(QModelIndex(), row, row);
    SimulationJobRecord rec;
    rec.id = id;
    rec.instanceName = instanceName;
    rec.inpPath = inpPath;
    rec.engineVersion = engineVersion;
    rec.status = status;
    if (status == SimulationJobStatus::Running)
        rec.startedAt = QDateTime::currentDateTime();
    m_jobs.append(rec);
    if (model)
        m_modelToJobId[model].insert(engineVersion, id);
    endInsertRows();

    return guard && jobIndexById(id) >= 0 ? id : -1;
}

int SimulationStatusModel::addOrReuseJobForModel(SWMMVisProjectWindow *model,
                                                 const QString &instanceName,
                                                 const QString &inpPath,
                                                 const QString &engineVersion)
{
    if (!model) {
        return addJob(instanceName, inpPath, engineVersion);
    }

    // Check if this model already has a row for this specific engine version.
    // Different engine versions get separate rows; same version is reused.
    const int jobId = existingJobForModel(model, engineVersion);
    if (jobId >= 0) {
        const int row = jobIndexById(jobId);
        if (row >= 0) {
            auto &rec = m_jobs[row];
            // Reset the record for a fresh run, which may run another input of this model.
            rec.instanceName = instanceName;
            rec.inpPath = inpPath;
            rec.status = SimulationJobStatus::Running;
            rec.progress = 0.0;
            rec.runoffErrPct = 0.0;
            rec.routingErrPct = 0.0;
            rec.twoDErrPct = qQNaN();
            rec.errorCode = 0;
            rec.errorMessage.clear();
            rec.startedAt = QDateTime::currentDateTime();
            rec.finishedAt = QDateTime();
            rec.currentSimDate = QDateTime();
            rec.avgTimestepSec = 0.0;
            rec.droppedWarnings = 0;

            const QPointer<SimulationStatusModel> guard(this);
            const QModelIndex tl = createIndex(row, 0, kRootId);
            const QModelIndex br = createIndex(row, NumColumns - 1, kRootId);
            emit dataChanged(tl, br, {Qt::DisplayRole, Qt::EditRole, Qt::ForegroundRole});

            if (!guard || existingJobForModel(model, engineVersion) != jobId)
                return -1;
            const int currentRow = jobIndexById(jobId);
            // dataChanged may clear this model or insert rows, invalidating rec.
            auto &current = m_jobs[currentRow];
            if (!current.warnings.isEmpty() || !current.snowLedger.isEmpty()) {
                const QModelIndex jobIdx = createIndex(currentRow, 0, kRootId);
                beginRemoveRows(jobIdx, 0, current.warnings.size() + current.snowLedger.size() - 1);
                current.warnings.clear();
                current.snowLedger.clear();
                endRemoveRows();
            }

            return guard && existingJobForModel(model, engineVersion) == jobId ? jobId : -1;
        }
    }

    // New engine version (or first run) — create a fresh row.
    return appendModelJob(model, instanceName, inpPath, engineVersion,
                          SimulationJobStatus::Running);
}

int SimulationStatusModel::ensureJobForModel(SWMMVisProjectWindow *model,
                                             const QString &instanceName, const QString &inpPath,
                                             const QString &engineVersion)
{
    if (!model)
        return -1;

    const int existing = existingJobForModel(model, engineVersion);
    if (existing >= 0)
        return existing;
    return appendModelJob(model, instanceName, inpPath, engineVersion, SimulationJobStatus::Idle);
}

int SimulationStatusModel::existingJobForModel(SWMMVisProjectWindow *model,
                                               const QString &engineVersion) const
{
    const auto found = m_modelToJobId.constFind(model);
    if (found == m_modelToJobId.cend())
        return -1;
    const int id = found.value().value(engineVersion, -1);
    return jobIndexById(id) >= 0 ? id : -1;
}

QList<int> SimulationStatusModel::jobsForModel(SWMMVisProjectWindow *model) const
{
    QList<int> ids;
    for (const int id : m_modelToJobId.value(model))
        if (jobIndexById(id) >= 0)
            ids << id;
    return ids;
}

void SimulationStatusModel::updateSnowLedger(int jobId, const QStringList &rows)
{
    const int r = jobIndexById(jobId);
    if (r < 0)
        return;
    auto &job = m_jobs[r];
    const auto parent = createIndex(r, 0, kRootId);
    const int first = job.warnings.size();
    if (job.snowLedger.size() == rows.size()) {
        if (rows.isEmpty())
            return;
        job.snowLedger = rows;
        emit dataChanged(index(first, 0, parent), index(first + rows.size() - 1, 0, parent));
        return;
    }
    if (!job.snowLedger.isEmpty()) {
        beginRemoveRows(parent, first, first + job.snowLedger.size() - 1);
        job.snowLedger.clear();
        endRemoveRows();
    }
    if (!rows.isEmpty()) {
        beginInsertRows(parent, first, first + rows.size() - 1);
        job.snowLedger = rows;
        endInsertRows();
    }
}

void SimulationStatusModel::updateProgress(int jobId, double fraction,
                                           const QDateTime &currentSimDate, double runoffErrFrac,
                                           double routingErrFrac, double avgTimestepSec,
                                           double twoDErrFrac)
{
    const int row = jobIndexById(jobId);
    if (row < 0)
        return;

    auto &rec = m_jobs[row];
    rec.progress = fraction;
    rec.runoffErrPct = runoffErrFrac * 100.0;
    rec.routingErrPct = routingErrFrac * 100.0;
    rec.twoDErrPct = twoDErrFrac * 100.0; // NaN passes through
    rec.avgTimestepSec = avgTimestepSec;
    // Store the runner-provided current date verbatim. The worker thread
    // converts the engine OADate to QDateTime via the canonical epoch, so
    // the model shouldn't try to derive it from start + offset (that
    // path can drift at DST boundaries and compound rounding).
    if (currentSimDate.isValid())
        rec.currentSimDate = currentSimDate;

    // Refresh the whole row — progress bar, current-date, continuity
    // columns all update on every tick.
    const QModelIndex tl = createIndex(row, 0, kRootId);
    const QModelIndex br = createIndex(row, NumColumns - 1, kRootId);
    emit dataChanged(tl, br, {Qt::DisplayRole, Qt::EditRole, Qt::UserRole});
}

void SimulationStatusModel::setSimulationDates(int jobId, const QDateTime &startSimDate,
                                               const QDateTime &endSimDate)
{
    const int row = jobIndexById(jobId);
    if (row < 0)
        return;

    auto &rec = m_jobs[row];
    rec.startSimDate = startSimDate;
    rec.endSimDate = endSimDate;
    // Initial current = start until the first progress tick arrives. An
    // Idle row (no run yet) always tracks the start so option edits show.
    if (!rec.currentSimDate.isValid() || rec.status == SimulationJobStatus::Idle)
        rec.currentSimDate = startSimDate;

    const QModelIndex tl = createIndex(row, ColStartDate, kRootId);
    const QModelIndex br = createIndex(row, ColEndDate, kRootId);
    emit dataChanged(tl, br, {Qt::DisplayRole, Qt::EditRole, Qt::UserRole});
}

void SimulationStatusModel::addWarning(int jobId, int code, const QString &message)
{
    const int row = jobIndexById(jobId);
    if (row < 0)
        return;

    auto &rec = m_jobs[row];
    const QModelIndex jobIdx = createIndex(row, 0, kRootId);

    // Bounded per job: a run that warns every step used to grow this list
    // (and the tree's accessibility mirror) without limit. Past the cap drop
    // the oldest batch in ONE removal and keep a first row that says how many
    // went, so the newest warnings are always the ones on screen.
    constexpr int kWarningCap = 5000, kWarningTrim = 500;
    if (rec.warnings.size() >= kWarningCap) {
        const bool hadMarker = rec.droppedWarnings > 0; // marker row sits at 0
        beginRemoveRows(jobIdx, 0, kWarningTrim - 1);
        rec.warnings.remove(0, kWarningTrim);
        endRemoveRows();
        rec.droppedWarnings += hadMarker ? kWarningTrim - 1 : kWarningTrim;
        beginInsertRows(jobIdx, 0, 0);
        rec.warnings.prepend(tr("… %1 earlier warnings dropped").arg(rec.droppedWarnings));
        endInsertRows();
    }

    const int childRow = rec.warnings.size();
    beginInsertRows(jobIdx, childRow, childRow);
    rec.warnings.append(QStringLiteral("[%1] %2").arg(code).arg(message));
    endInsertRows();
}

void SimulationStatusModel::finishJob(int jobId, bool success, int errCode, const QString &errMsg,
                                      double runoffErrFrac, double routingErrFrac,
                                      double twoDErrFrac)
{
    const int row = jobIndexById(jobId);
    if (row < 0)
        return;

    auto &rec = m_jobs[row];
    rec.finishedAt = QDateTime::currentDateTime();
    rec.runoffErrPct = runoffErrFrac * 100.0;
    rec.routingErrPct = routingErrFrac * 100.0;
    rec.twoDErrPct = twoDErrFrac * 100.0; // NaN passes through
    rec.progress = 1.0;
    rec.errorCode = errCode;
    rec.errorMessage = errMsg;

    if (!success && errCode != 0)
        rec.status = SimulationJobStatus::Failed;
    else if (!success)
        rec.status = SimulationJobStatus::Cancelled;
    else
        rec.status = SimulationJobStatus::Success;

    // Snap Sim Current to Sim End on a successful finish — the last
    // step-loop tick may have stopped a sub-routing-step shy of the end
    // (engine step returns elapsed == 0 to signal "done") which would
    // otherwise leave the Current column a few seconds before End.
    // For canceled / failed runs we leave Current where the last tick
    // left it so the user can see exactly when execution stopped.
    if (rec.status == SimulationJobStatus::Success && rec.endSimDate.isValid())
        rec.currentSimDate = rec.endSimDate;

    // Give each diagnostic line a visible child row. A single multiline cell
    // hid later errors (and their object IDs) behind the first line.
    if (rec.status == SimulationJobStatus::Failed && !errMsg.isEmpty()) {
        QStringList lines;
        for (const QString &line : errMsg.split(QLatin1Char('\n'))) {
            const QString text = line.trimmed();
            if (!text.isEmpty())
                lines.append(text.startsWith(QLatin1String("ERROR "))
                                 ? text
                                 : QStringLiteral("ERROR [%1] %2").arg(errCode).arg(text));
        }
        const QModelIndex jobIdx = createIndex(row, 0, kRootId);
        const int childRow = rec.warnings.size();
        if (!lines.isEmpty()) {
            beginInsertRows(jobIdx, childRow, childRow + lines.size() - 1);
            rec.warnings.append(lines);
            endInsertRows();
        }
    }

    const QModelIndex tl = createIndex(row, 0, kRootId);
    const QModelIndex br = createIndex(row, NumColumns - 1, kRootId);
    emit dataChanged(tl, br, {Qt::DisplayRole, Qt::EditRole, Qt::ForegroundRole});
}

const SimulationJobRecord *SimulationStatusModel::jobRecord(int jobId) const
{
    const int row = jobIndexById(jobId);
    if (row < 0)
        return nullptr;
    return &m_jobs[row];
}

int SimulationStatusModel::jobIdForRow(int row) const
{
    if (row < 0 || row >= m_jobs.size())
        return -1;
    return m_jobs[row].id;
}

QList<int> SimulationStatusModel::clearJobsForModel(SWMMVisProjectWindow *model)
{
    QList<int> removedIds;
    if (!model)
        return removedIds;

    auto it = m_modelToJobId.find(model);
    if (it == m_modelToJobId.end())
        return removedIds;

    const QList<int> jobIds = it.value().values();
    m_modelToJobId.erase(it);

    // Resolve to rows, then remove highest-index first so the indices we
    // still need stay valid through the loop.
    QList<int> rows;
    rows.reserve(jobIds.size());
    for (int jobId : jobIds) {
        const int row = jobIndexById(jobId);
        if (row >= 0)
            rows.append(row);
    }
    std::sort(rows.begin(), rows.end(), std::greater<int>());

    for (int row : rows) {
        beginRemoveRows(QModelIndex(), row, row);
        removedIds.append(m_jobs[row].id);
        m_jobs.removeAt(row);
        endRemoveRows();
    }

    return removedIds;
}

// ---------------------------------------------------------------------------
// QAbstractItemModel
// ---------------------------------------------------------------------------

QModelIndex SimulationStatusModel::index(int row, int column, const QModelIndex &parent) const
{
    if (!hasIndex(row, column, parent))
        return {};

    if (!parent.isValid())
        return createIndex(row, column, kRootId); // job row

    if (parent.internalId() == kRootId)
        return createIndex(row, column, quintptr(parent.row())); // warning row

    return {};
}

QModelIndex SimulationStatusModel::parent(const QModelIndex &child) const
{
    if (!child.isValid())
        return {};
    if (child.internalId() == kRootId)
        return {}; // job → root
    // warning → its parent job row
    return createIndex(int(child.internalId()), 0, kRootId);
}

int SimulationStatusModel::rowCount(const QModelIndex &parent) const
{
    if (!parent.isValid())
        return m_jobs.size();
    if (parent.column() == 0 && parent.internalId() == kRootId && parent.row() < m_jobs.size())
        return m_jobs[parent.row()].warnings.size() + m_jobs[parent.row()].snowLedger.size();
    return 0;
}

int SimulationStatusModel::columnCount(const QModelIndex & /*parent*/) const
{
    return NumColumns;
}

QVariant SimulationStatusModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};

    // ── Warning (child) rows ─────────────────────────────────────────────
    if (index.internalId() != kRootId) {
        const int jobRow = int(index.internalId());
        if (jobRow < 0 || jobRow >= m_jobs.size())
            return {};
        const auto &rec = m_jobs[jobRow];
        if (index.row() >= rec.warnings.size()) {
            const int r = index.row() - rec.warnings.size();
            if (r >= rec.snowLedger.size())
                return {};
            if (index.column() == 0 && (role == Qt::DisplayRole || role == Qt::ToolTipRole))
                return rec.snowLedger[r];
            return {}; // process balances are ordinary data, not warnings
        }
        if (index.row() < 0)
            return {};

        if (role == Qt::DisplayRole && index.column() == 0)
            return rec.warnings.at(index.row());
        if (role == Qt::ToolTipRole && index.column() == 0)
            return rec.warnings.at(index.row());
        if (role == Qt::ForegroundRole) {
            // The failure row (finishJob) uses the error color; warnings the
            // warning color. Theme tokens keep text contrast on light and
            // dark themes (the fixed hex values were below 4.5:1).
            const auto &c = openswmmvis::ui::ThemeManager::instance()->colors();
            if (rec.warnings.at(index.row()).startsWith(QLatin1String("ERROR ")))
                return QBrush(c.error);
            return QBrush(c.warning);
        }
        // Not-color-alone (UI redesign P9): a warning glyph carries the
        // severity for color-blind users and assistive tech.
        if (role == Qt::DecorationRole && index.column() == 0) {
            if (auto *style = QApplication::style())
                return style->standardIcon(
                    rec.warnings.at(index.row()).startsWith(QLatin1String("ERROR "))
                        ? QStyle::SP_MessageBoxCritical
                        : QStyle::SP_MessageBoxWarning);
        }
        return {};
    }

    // ── Job (top-level) rows ─────────────────────────────────────────────
    if (index.row() < 0 || index.row() >= m_jobs.size())
        return {};
    const auto &rec = m_jobs[index.row()];

    // UserRole carries raw values — used by the progress-bar delegate to
    // paint the bar with a numeric percent rather than parsing DisplayRole
    // text. Columns without a raw role return the invalid variant.
    if (role == Qt::UserRole) {
        switch (index.column()) {
        case ColProgress:
            return int(rec.progress * 100.0 + 0.5);
        default:
            break;
        }
    }

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case ColName:
            return rec.instanceName;
        case ColStatus:
            switch (rec.status) {
            case SimulationJobStatus::Idle:
                return tr("Idle");
            case SimulationJobStatus::Running:
                return tr("Running");
            case SimulationJobStatus::Success:
                return tr("Success");
            case SimulationJobStatus::Failed:
                return tr("Failed");
            case SimulationJobStatus::Cancelled:
                return tr("Canceled");
            }
            break;
        case ColProgress:
            // Text fallback under the embedded bar — the delegate paints
            // over this cell but the text is used for accessibility and
            // when the delegate isn't installed (e.g. pure-model tests).
            return QStringLiteral("%1 %").arg(rec.progress * 100.0, 0, 'f', 1);
        case ColStartDate:
            return rec.startSimDate; // rendered by Qt as readable datetime
        case ColCurrentDate:
            return rec.currentSimDate;
        case ColEndDate:
            return rec.endSimDate;
        case ColRunoffErr:
            if (qIsNaN(rec.runoffErrPct))
                return QStringLiteral("—");
            return QStringLiteral("%1 %").arg(rec.runoffErrPct, 0, 'f', 3);
        case ColRoutingErr:
            if (qIsNaN(rec.routingErrPct))
                return QStringLiteral("—");
            return QStringLiteral("%1 %").arg(rec.routingErrPct, 0, 'f', 3);
        case ColTwoDErr:
            if (qIsNaN(rec.twoDErrPct))
                return QStringLiteral("—");
            return QStringLiteral("%1 %").arg(rec.twoDErrPct, 0, 'f', 3);
        case ColDuration: {
            if (!rec.startedAt.isValid())
                return QStringLiteral("—");
            if (!rec.finishedAt.isValid())
                return QStringLiteral("%1 s").arg(
                    rec.startedAt.secsTo(QDateTime::currentDateTime()));
            return QStringLiteral("%1 s").arg(rec.startedAt.secsTo(rec.finishedAt));
        }
        case ColAvgTimestep:
            if (rec.avgTimestepSec <= 0.0)
                return QStringLiteral("—");
            if (rec.avgTimestepSec >= 60.0)
                return QStringLiteral("%1 min").arg(rec.avgTimestepSec / 60.0, 0, 'f', 2);
            return QStringLiteral("%1 s").arg(rec.avgTimestepSec, 0, 'f', 2);
        case ColVersion:
            return rec.engineVersion.isEmpty() ? QStringLiteral("—") : rec.engineVersion;
        case Col2DBackend: {
            if (rec.twoDBackend.isEmpty())
                return QStringLiteral("—");
            static const char *const kClosure[] = {"LOCAL_INERTIAL", "FULL_SWE", "DIFFUSIVE_WAVE"};
            // "cpu (explicit marcher)" → "cpu"; the full label is the tooltip.
            const QString label = rec.twoDBackend.section(QLatin1Char('('), 0, 0).trimmed();
            if (rec.twoDMomentum < 0 || rec.twoDMomentum > 2)
                return label;
            const QString closure = QLatin1String(kClosure[rec.twoDMomentum]);
            if (rec.twoDScheme.isEmpty())
                return QStringLiteral("%1 · %2").arg(label, closure);
            return QStringLiteral("%1 · %2 · %3").arg(label, closure, rec.twoDScheme);
        }
        case ColLtsTiers: {
            if (rec.twoDBackend.isEmpty())
                return QStringLiteral("—");
            if (rec.twoDTierCells.isEmpty())
                return tr("%1 tiers").arg(rec.twoDLtsTiers);
            qint64 sum = 0, best = -1;
            int bestTier = 0;
            for (int k = 0; k < rec.twoDTierCells.size(); ++k) {
                sum += rec.twoDTierCells[k];
                if (rec.twoDTierCells[k] > best) {
                    best = rec.twoDTierCells[k];
                    bestTier = k;
                }
            }
            if (sum <= 0)
                return tr("%1 tiers").arg(rec.twoDTierCells.size());
            return tr("%1 tiers · t%2 %3 %")
                .arg(rec.twoDTierCells.size())
                .arg(bestTier)
                .arg(100.0 * double(best) / double(sum), 0, 'f', 0);
        }
        default:
            break;
        }
    }

    if (role == Qt::ForegroundRole) {
        // Theme tokens, not fixed hex: those were below 4.5:1 on the dark theme
        // (and amber on white), review A-17.
        const auto &c = openswmmvis::ui::ThemeManager::instance()->colors();
        switch (rec.status) {
        case SimulationJobStatus::Idle:
            return {};
        case SimulationJobStatus::Running:
            return QBrush(c.info);
        case SimulationJobStatus::Success:
            return QBrush(c.success);
        case SimulationJobStatus::Failed:
            return QBrush(c.error);
        case SimulationJobStatus::Cancelled:
            return QBrush(c.hintText);
        }
    }

    if (role == Qt::ToolTipRole && index.column() == ColName && !rec.errorMessage.isEmpty())
        return rec.errorMessage;
    if (role == Qt::ToolTipRole && index.column() == Col2DBackend && !rec.twoDBackend.isEmpty())
        return tr("%1\n%2 marcher substeps").arg(rec.twoDBackend).arg(rec.twoDSteps);
    if (role == Qt::ToolTipRole && index.column() == ColLtsTiers && !rec.twoDTierCells.isEmpty()) {
        QStringList parts;
        qint64 sum = 0;
        for (qint64 c : rec.twoDTierCells)
            sum += c;
        for (int k = 0; k < rec.twoDTierCells.size(); ++k)
            parts << tr("tier %1: %2 %")
                         .arg(k)
                         .arg(sum > 0 ? 100.0 * double(rec.twoDTierCells[k]) / double(sum) : 0.0, 0,
                              'f', 1);
        return tr("LTS tier occupancy (rebuild-sampled cells)\n%1")
            .arg(parts.join(QLatin1Char('\n')));
    }

    return {};
}

QVariant SimulationStatusModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};

    switch (section) {
    case ColName:
        return tr("Name");
    case ColStatus:
        return tr("Status");
    case ColProgress:
        return tr("Progress");
    case ColStartDate:
        return tr("Sim Start");
    case ColCurrentDate:
        return tr("Sim Current");
    case ColEndDate:
        return tr("Sim End");
    case ColRunoffErr:
        return tr("Runoff Err (%)");
    case ColRoutingErr:
        return tr("Routing Err (%)");
    case ColTwoDErr:
        return tr("2D Err (%)");
    case ColDuration:
        return tr("Duration");
    case ColAvgTimestep:
        return tr("Avg Timestep");
    case ColVersion:
        return tr("Engine Version");
    case Col2DBackend:
        return tr("2D Solver");
    case ColLtsTiers:
        return tr("LTS Tiers");
    default:
        return {};
    }
}

void SimulationStatusModel::updateTwoDSolverStats(int jobId, const QString &backend, int momentum,
                                                  int ltsTiers, qint64 steps,
                                                  const QVector<qint64> &tierCells,
                                                  const QString &scheme)
{
    const int row = jobIndexById(jobId);
    if (row < 0)
        return;
    auto &rec = m_jobs[row];
    rec.twoDBackend = backend;
    rec.twoDMomentum = momentum;
    rec.twoDLtsTiers = ltsTiers;
    rec.twoDSteps = steps;
    rec.twoDTierCells = tierCells;
    rec.twoDScheme = scheme;
    const QModelIndex tl = createIndex(row, Col2DBackend, kRootId);
    const QModelIndex br = createIndex(row, ColLtsTiers, kRootId);
    emit dataChanged(tl, br, {Qt::DisplayRole, Qt::ToolTipRole});
}

// ---------------------------------------------------------------------------
// Private helpers
// ---------------------------------------------------------------------------

int SimulationStatusModel::jobIndexById(int jobId) const
{
    for (int i = 0; i < m_jobs.size(); ++i)
        if (m_jobs[i].id == jobId)
            return i;
    return -1;
}
