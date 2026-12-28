/**
 * @file IResultsReader.hpp
 * @brief Read result values from a saved results file on any thread, with an independent reader.
 * @details Optional SDK 1.13 capability, discovered with qobject_cast on ExtensionHost::lifetime().
 * openResults() is callable on any thread, including a runJob() worker. Each cursor owns its own
 * reader of the file, so reading never disturbs the application's playback or plots; HDF5 calls
 * share the application's library lock. Values are the ones the application shows for the same
 * key: the time-series panel for 1D series, the map for 2D frames. Existing vtables are unchanged.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "IViewEvents.hpp"
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>
#include <memory>

/** @brief Frozen Qt identity for reading result values. */
#define OPENSWMM_RESULTS_READER_IID "io.opensimulator.openswmm.IResultsReader/1.0"

namespace OpenSWMM::Sdk
{
/** @brief Caller-owned reader of one results file; use it on one thread at a time.
 * @details A 1D binary output (`.out`) has the categories `node`, `link`, `subcatchment` and
 * `system` (one object with an empty name). Its variable keys are the keys IPlotService::variables()
 * returns for the same category, and a value is the stored output value in the file's units.
 *
 * A 2D surface output (`.h5`) has the category `cell`; its objects are the zero-based cell numbers
 * written as decimal text. Its variable keys are the keys ResultVariableState::variableKey carries
 * for 2D channels: `depth` (the map's water-depth fill) and the result keys the map offers, such as
 * `surface:Mesh2_face_depth`, `groundwater:<dataset>` (with `:species:<name>` or `:layer:<n>`) and
 * `derived:<name>`. A 2D value is the value the map colors for that key, in the SI units the file
 * declares; a cell the map leaves blank (missing, waterless or not applicable) reads as NaN. Static
 * fields and whole-run statistics have one value for every period, and the statistics are not
 * masked by the map's dry depth. */
class IResultsCursor
{
public:
    /** @brief Close this cursor's reader. */
    virtual ~IResultsCursor() = default;
    /** @brief Categories this file holds values for. @return Category names. */
    virtual QStringList categories() const = 0;
    /** @brief Object names of a category, in file order; frames use this order.
     * @param[in] category One of categories(). @return Names; one empty name for `system`. */
    virtual QStringList objects(const QString &category) const = 0;
    /** @brief Variables of a category. @param[in] category One of categories().
     * @return Stable keys with their units; `channelId` is empty. */
    virtual QList<ResultVariableState> variables(const QString &category) const = 0;
    /** @brief Number of reporting periods. @return Count, zero for an empty file. */
    virtual qint64 periodCount() const = 0;
    /** @brief Recorded time of one reporting period.
     * @param[in] index Period in [0, periodCount()). @return Time, invalid out of range. */
    virtual QDateTime periodTime(qint64 index) const = 0;
    /** @brief Values of one object and variable over consecutive periods.
     * @param[in] category One of categories(). @param[in] name Object name, empty for `system`.
     * @param[in] variableKey Key from variables(). @param[in] first First period.
     * @param[in] count Number of periods; clipped at periodCount(), negative means to the end.
     * @param[out] out Values, one per period; NaN when the object does not have that series by unit
     * hydrograph or land use. @param[out] error Optional reason on failure.
     * @return False for an unknown category, object or key, or a read failure. A 2D series reads
     * one whole frame per period. */
    virtual bool series(const QString &category, const QString &name, const QString &variableKey,
                        qint64 first, qint64 count, QVector<double> *out,
                        QString *error = nullptr) = 0;
    /** @brief Values of every object of a category for one variable and period.
     * @param[in] category One of categories(). @param[in] variableKey Key from variables().
     * @param[in] period Period in [0, periodCount()). @param[out] out One value per objects() entry,
     * NaN where a series by unit hydrograph or land use does not exist for the object.
     * @param[out] error Optional reason on failure. @return False on an unknown key or a bad period. */
    virtual bool frame(const QString &category, const QString &variableKey, qint64 period,
                       QVector<double> *out, QString *error = nullptr) = 0;
    /** @brief Readable name of a variable, as the application shows it, without its units.
     * @param[in] category One of categories(). @param[in] variableKey Key from variables().
     * @return For a 1D key, the label IPlotService::variables() gives the same key, which is the
     * time-series panel's name; for `depth`, "Depth", as the map's depth legend names it; for
     * another 2D key, the name the map's result row shows before its units. Empty for an unknown
     * category or key. Labels are display text, possibly translated, and need not be unique within
     * a category; keys are. */
    virtual QString variableLabel(const QString &category, const QString &variableKey) const = 0;
};

/** @brief Frozen optional capability opening results cursors. */
class IResultsReader
{
public:
    /** @brief Destroy an implementation; consumers borrow the host-owned capability. */
    virtual ~IResultsReader() = default;
    /** @brief Open an independent cursor on a saved results file.
     * @param[in] path A 1D binary output (`.out`) or a 2D surface output (`.h5`), for example
     * RunArtifacts::outputPath or RunArtifacts::surfaceOutputPath of a finished run.
     * @param[out] error Optional reason when the file cannot be read.
     * @return Owned cursor, or null on failure. Callable on any thread. */
    virtual std::unique_ptr<IResultsCursor> openResults(const QString &path,
                                                        QString *error = nullptr) const = 0;
};
}
Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IResultsReader, OPENSWMM_RESULTS_READER_IID)
