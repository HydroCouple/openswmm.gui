/**
 * @file      timeseriesregistry.cpp
 * @brief     TimeseriesProvider instances.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "timeseries/timeseriesregistry.h"

#include "timeseries/timeseriesprovider.h"

#include "core/swmmdatetime.h"
// Pure header (no widget deps) — drive-letter-aware "path:col" token
// split/compose shared with the external-column-file util (spec §4 task 3).
#include "ui/util/externalcolumnfilecore.h"

#include <openswmm/engine/openswmm_tables.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_edit.h> // swmm_table_delete

#include <QFileInfo>
#include <QJsonArray>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QTimer>

#include <string>

namespace openswmmvis::timeseries
{

namespace
{
constexpr int kTableTypeTimeseries = 0; // openswmm::TableType::TIMESERIES

/*! Engine index of the TIMESERIES named \p name, or -1. A same-named curve
 *  is a different object (legacy keeps separate tables), so it never
 *  matches; swmm_table_index would fall back to one.
 * @param[in] eng Borrowed engine read synchronously.
 * @param[in] name Identifier matched case-insensitively.
 * @return First matching type-zero TIMESERIES table index, or -1; same-named curves never match.
 */
int seriesTableIndex(SWMM_Engine eng, const QString &name)
{
    const int n = swmm_table_count(eng);
    for (int i = 0; i < n; ++i) {
        int type = -1;
        if (swmm_table_get_type(eng, i, &type) != SWMM_OK || type != kTableTypeTimeseries)
            continue;
        const char *id = swmm_table_id(eng, i);
        if (id && name.compare(QString::fromUtf8(id), Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}
} // namespace

TimeseriesRegistry::TimeseriesRegistry(QObject *parent) : QObject(parent) {}

TimeseriesRegistry::~TimeseriesRegistry() = default;

TimeseriesProvider *TimeseriesRegistry::findByName(const QString &name) const
{
    return m_byLowerName.value(name.toLower(), nullptr);
}

TimeseriesProvider *TimeseriesRegistry::create(const QString &name)
{
    if (name.isEmpty() || hasName(name))
        return nullptr;

    auto *p = new TimeseriesProvider(name, this);
    m_providers.push_back(p);
    m_byLowerName.insert(name.toLower(), p);

    // Keep the name index in sync if someone renames the provider directly
    // (e.g. via RenameTimeseriesCommand). The registry's `rename()` path
    // updates the index up-front; this connection covers direct setName.
    connect(p, &TimeseriesProvider::nameChanged, this,
            [this, p](const QString &prev, const QString &now) {
                m_byLowerName.remove(prev.toLower());
                m_byLowerName.insert(now.toLower(), p);
                emit providerRenamed(p, prev, now);
            });

    // Reach the engine at creation so gages, outfalls and inflows can select
    // the series while its editor is still open (pickers list, and setters
    // resolve, engine names). Points follow through saveToEngine. Skipped
    // when the engine already has it (loadFromEngine).
    if (m_engineHandle) {
        auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
        if (seriesTableIndex(eng, name) < 0)
            swmm_timeseries_add(eng, name.toUtf8().constData());
    }

    // Coalesce edits from a paste, drag, or undo macro into one native table replacement.
    connect(p, &TimeseriesProvider::storageChanged, this, [this, p] {
        if (!m_engineHandle || m_importing || findByName(p->name()) != p)
            return;
        m_pendingEdits.insert(p);
        if (!m_flushScheduled) {
            m_flushScheduled = true;
            QTimer::singleShot(0, this, [this] {
                m_flushScheduled = false;
                flushPendingEdits();
            });
        }
    });

    emit providerAdded(p);
    return p;
}

void TimeseriesRegistry::remove(TimeseriesProvider *p)
{
    if (!p || !m_providers.contains(p))
        return;
    emit providerAboutToBeRemoved(p);

    // Delete the ENGINE table too (perf-plan Phase A3, and a bug fix: this
    // registry's saveToEngine only ever adds/updates, so a "deleted" series
    // survived in the engine and reappeared in the written INP — see the
    // dropEngineTable workaround in timeseriesseriescommands.cpp, which this
    // makes redundant).
    if (m_engineHandle) {
        auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
        const int idx = seriesTableIndex(eng, p->name());
        if (idx >= 0)
            swmm_table_delete(eng, idx, nullptr);
    }

    m_byLowerName.remove(p->name().toLower());
    m_providers.removeOne(p);
    m_failedPointImports.remove(p);
    m_pendingEdits.remove(p);
    p->deleteLater();
}

int TimeseriesRegistry::engineTableIndex(void *engineHandle, const QString &name)
{
    return engineHandle ? seriesTableIndex(static_cast<SWMM_Engine>(engineHandle), name) : -1;
}

QString TimeseriesRegistry::unitLabel(const QString &name) const
{
    const int idx = engineTableIndex(m_engineHandle, name);
    int quantity = SWMM_SERIES_UNUSED;
    if (!m_quantityLabel || idx < 0 ||
        swmm_timeseries_get_quantity(static_cast<SWMM_Engine>(m_engineHandle), idx, &quantity) !=
            SWMM_OK)
        return {};
    return m_quantityLabel(quantity);
}

bool TimeseriesRegistry::rename(TimeseriesProvider *p, const QString &newName)
{
    if (!p || newName.isEmpty())
        return false;
    const bool caseOnly = p->name().compare(newName, Qt::CaseInsensitive) == 0;
    if (!caseOnly && hasName(newName))
        return false; // Collision with a different provider.

    // Engine first: the series exists there from creation, and renaming only
    // the provider would leave the old table behind (and the next flush would
    // add a second). swmm_table_rename also rewrites gage / inflow / outfall
    // name references.
    if (m_engineHandle) {
        auto *eng = static_cast<SWMM_Engine>(m_engineHandle);
        const int idx = seriesTableIndex(eng, p->name());
        if (idx >= 0 && swmm_table_rename(eng, idx, newName.toUtf8().constData()) != SWMM_OK)
            return false;
    }
    p->setName(newName); // nameChanged signal updates m_byLowerName.
    return true;
}

int TimeseriesRegistry::loadFromEngine(void *engineHandle)
{
    if (!engineHandle)
        return 0;
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    m_engineHandle = engineHandle; // remember for the no-arg saveToEngine() path

    const QScopedValueRollback loading(m_importing, true);
    const int tableCount = swmm_table_count(eng);
    int added = 0;
    for (int i = 0; i < tableCount; ++i) {
        int type = -1;
        if (swmm_table_get_type(eng, i, &type) != SWMM_OK)
            continue;
        if (type != kTableTypeTimeseries)
            continue;

        const char *cid = swmm_table_id(eng, i);
        if (!cid || !*cid)
            continue;
        const QString id = QString::fromUtf8(cid);
        if (hasName(id))
            continue; // skip duplicates

        TimeseriesProvider *p = create(id);
        if (!p)
            continue;

        // B4 — a FILE-backed engine series carries its verbatim
        // "path[:column]" token in the TIMESERIES_DATA file-path slot.
        // Mark the provider file-backed with the column selector parsed out
        // (the engine resolver splits the same way); the resolved absolute
        // is preferred so Reload in the editor hits the right file. The
        // points loaded below are the engine's resolved cache for that
        // column — kept so the grid/chart render without a re-read.
        {
            char absBuf[1024] = {};
            char origBuf[1024] = {};
            if (swmm_file_path_get(eng, SWMM_FILE_TIMESERIES_DATA, cid, absBuf, int(sizeof(absBuf)),
                                   origBuf, int(sizeof(origBuf))) == SWMM_OK &&
                origBuf[0] != '\0') {
                std::string pathPart, colPart;
                openswmmvis::ui::extcol::splitPathColumn(absBuf[0] != '\0' ? std::string(absBuf)
                                                                           : std::string(origBuf),
                                                         pathPart, colPart);
                const QString filePath = QString::fromStdString(pathPart);
                const QFileInfo fi(filePath);
                p->setFileSource(filePath, QString::fromStdString(colPart),
                                 fi.exists() ? fi.lastModified() : QDateTime());
                p->setSourceMode(TimeseriesProvider::SourceMode::ExternalFile);
            }
        }

        int nPts = 0;
        if (swmm_table_get_point_count(eng, i, &nPts) != SWMM_OK || nPts <= 0) {
            ++added;
            continue;
        }

        QVector<TimeseriesPoint> pts;
        pts.reserve(nPts);
        for (int j = 0; j < nPts; ++j) {
            double x = 0.0, y = 0.0;
            if (swmm_table_get_point(eng, i, j, &x, &y) != SWMM_OK)
                continue;
            pts.push_back({openswmmvis::core::swmmDateTimeToQDateTime(x), y});
        }
        // setAllPoints validates strict-monotone; if engine somehow returns
        // a non-monotone series the rejection surfaces via mutationRejected
        // and we keep the empty provider rather than drop it (so the user
        // can see the problem in the UI).
        if (!p->setAllPoints(std::move(pts)))
            m_failedPointImports.insert(p);

        // Time mode: leading rows authored as elapsed-time-from-start (the
        // time-only [TIMESERIES] form). The engine reports how many, plus
        // the start_date offset baked into their x-values, so the provider
        // can badge the format and saveToEngine can round-trip it.
        // FILE-backed series report 0 — the guard leaves them Absolute.
        {
            int nRel = 0;
            double anchorOA = 0.0;
            if (swmm_timeseries_get_relative_info(eng, i, &nRel, &anchorOA) == SWMM_OK &&
                nRel > 0) {
                p->setRelativeInfo(nRel, openswmmvis::core::swmmDateTimeToQDateTime(anchorOA));
            }
        }
        ++added;
    }
    return added;
}

QJsonArray TimeseriesRegistry::observationBindings() const
{
    QJsonArray out;
    for (const TimeseriesProvider *p : m_providers) {
        if (p->sourceMode() != TimeseriesProvider::SourceMode::GeopackageObserved ||
            p->observationBinding().isEmpty())
            continue;
        QJsonObject entry = p->observationBinding();
        entry[QStringLiteral("binding")] = true;
        entry[QStringLiteral("modelSeries")] = p->name();
        out.append(entry);
    }
    return out;
}

QStringList TimeseriesRegistry::restoreObservationBindings(const QJsonArray &entries)
{
    QStringList missing;
    for (const QJsonValue &value : entries) {
        QJsonObject binding = value.toObject();
        if (!binding.value(QStringLiteral("binding")).toBool())
            continue;
        const QString name = binding.value(QStringLiteral("modelSeries")).toString();
        TimeseriesProvider *p = findByName(name);
        if (!p) {
            missing << name;
            continue;
        }
        binding.remove(QStringLiteral("binding"));
        binding.remove(QStringLiteral("modelSeries"));
        // Restoring what the project file says is not an edit: no flush, no dirty mark.
        const QSignalBlocker quiet(p);
        p->setSourceMode(TimeseriesProvider::SourceMode::GeopackageObserved);
        p->setObservationBinding(binding);
    }
    return missing;
}

void TimeseriesRegistry::detachEngine()
{
    m_engineHandle = nullptr;
    m_pendingEdits.clear();
}

bool TimeseriesRegistry::flushPendingEdit(TimeseriesProvider *p)
{
    if (!m_pendingEdits.contains(p))
        return true;
    // An external source still awaiting a path has no INP payload.
    if (p->sourceMode() == TimeseriesProvider::SourceMode::ExternalFile && p->filePath().isEmpty()) {
        m_pendingEdits.remove(p);
        return true;
    }
    if (saveProviderToEngine(p)) {
        emit editsPublished(p);
        return true;
    }
    emit p->mutationRejected(tr("Could not save time series %1 to the model.").arg(p->name()));
    return false;
}

bool TimeseriesRegistry::flushPendingEdits(QString *error)
{
    emit aboutToFlushEdits();
    QStringList failed;
    const auto pending = m_pendingEdits;
    for (auto *p : pending)
        if (!flushPendingEdit(p))
            failed << p->name();
    if (error && !failed.isEmpty())
        *error = tr("The engine rejected the edits to time series %1").arg(failed.join(", "));
    return failed.isEmpty();
}

int TimeseriesRegistry::saveToEngine()
{
    return saveToEngine(m_engineHandle);
}

int TimeseriesRegistry::saveToEngine(void *engineHandle)
{
    if (!engineHandle)
        return 0;
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    m_engineHandle = engineHandle; // remember for future no-arg flushes
    int written = 0;

    for (TimeseriesProvider *p : std::as_const(m_providers))
        if (p && writeProvider(eng, p))
            ++written;
    return written;
}

bool TimeseriesRegistry::saveProviderToEngine(TimeseriesProvider *p, void *engineHandle)
{
    if (!engineHandle)
        engineHandle = m_engineHandle;
    if (!engineHandle || !p || !m_providers.contains(p))
        return false;
    m_engineHandle = engineHandle;
    return writeProvider(static_cast<SWMM_Engine>(engineHandle), p);
}

bool TimeseriesRegistry::writeProvider(void *engineHandle, TimeseriesProvider *p)
{
    // A failed import leaves an empty editor provider, not an intentionally
    // empty series. Do not let an unrelated editor flush erase engine rows.
    // A deliberate valid replacement may repair it; later clearing is normal.
    if (m_failedPointImports.contains(p) && p->pointCount() == 0) {
        emit p->mutationRejected(
            tr("Time series %1 could not be loaded because its "
               "timestamps are out of sequence. Its original engine data has been "
               "preserved; correct the source or enter a valid replacement before saving it.")
                .arg(p->name()));
        return false;
    }
    auto *eng = static_cast<SWMM_Engine>(engineHandle);
    // B4 — ExternalFile providers with a linked path persist as engine
    // FILE timeseries ("path:col" token) below; a pathless one is skipped.
    // An observation copy (GeopackageObserved) is written as ordinary rows:
    // its binding lives in the .oswp, so the model file stays self-contained.
    const bool fileBacked =
        p->sourceMode() == TimeseriesProvider::SourceMode::ExternalFile && !p->filePath().isEmpty();
    if (p->sourceMode() == TimeseriesProvider::SourceMode::ExternalFile && !fileBacked)
        return false;

    const QByteArray idUtf8 = p->name().toUtf8();
    int idx = seriesTableIndex(eng, p->name());
    if (idx < 0) {
        // Create a new timeseries in the engine. Requires BUILDING state.
        if (swmm_timeseries_add(eng, idUtf8.constData()) != SWMM_OK)
            return false;
        idx = seriesTableIndex(eng, p->name());
        if (idx < 0)
            return false;
    }

    std::string token;
    int relativeCount = 0;
    double anchor = 0.;
    if (fileBacked) {
        char absBuf[1024] = {};
        char origBuf[1024] = {};
        const bool haveSlot = swmm_file_path_get(eng, SWMM_FILE_TIMESERIES_DATA, idUtf8.constData(),
                                                absBuf, sizeof(absBuf), origBuf, sizeof(origBuf)) == SWMM_OK;
        // Compose "path:col" — the GUI owns the colon convention; the
        // user never types it (spec §4 task 5). InpWriter then emits
        // `name FILE "path:col"` whenever the slot is non-empty.
        const std::string wantPath = p->filePath().toStdString();
        const std::string wantCol = p->columnSelector().toStdString();
        bool same = false;
        if (haveSlot && origBuf[0] != '\0') {
            std::string oPath, oCol, aPath, aCol;
            openswmmvis::ui::extcol::splitPathColumn(origBuf, oPath, oCol);
            openswmmvis::ui::extcol::splitPathColumn(absBuf, aPath, aCol);
            same = (oCol == wantCol && oPath == wantPath) || (aCol == wantCol && aPath == wantPath);
        }
        token = same ? std::string(origBuf) : openswmmvis::ui::extcol::composePathColumn(wantPath, wantCol);
    } else if (p->sourceMode() == TimeseriesProvider::SourceMode::Inline &&
               p->relativeCount() > 0 && p->relativeAnchor().isValid()) {
        relativeCount = p->relativeCount();
        anchor = openswmmvis::core::qDateTimeToSwmmDateTime(p->relativeAnchor());
    }

    QVector<double> xs, ys;
    xs.reserve(p->pointCount());
    ys.reserve(p->pointCount());
    for (const auto &point : p->points()) {
        xs.append(openswmmvis::core::qDateTimeToSwmmDateTime(point.time));
        ys.append(point.value);
    }
    if (swmm_table_replace_points(eng, idx, xs.constData(), ys.constData(), p->pointCount(),
                                  relativeCount, anchor, token.c_str()) != SWMM_OK)
        return false;

    m_pendingEdits.remove(p);
    m_failedPointImports.remove(p);
    return true;
}

} // namespace openswmmvis::timeseries
