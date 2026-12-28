/**
 * @file extensionresultsreader.cpp
 * @brief Native results cursors behind the optional SDK IResultsReader capability.
 * @details A 1D cursor reads through the file-backed form of the time-series panel's own source
 * (plot::SwmmOutRunLayer), so a series equals the panel's. A 2D cursor reads through its own
 * HDF5Mesh2DSource, the source class the map reads, so a frame equals the map's frame.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/extensionresultsreader.h"
#include "core/swmmdatetime.h"
#include "layers/swmm2dresultslayer.h"
#include "plot/resultdescriptor.h"
#include "plot/swmmoutrunlayer.h"
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

using namespace OpenSWMM::Sdk;

namespace openswmmvis
{
namespace
{
using Kind = plot::ObjectRef::Kind;

/** @brief Set an optional reason. @return Always false. */
bool fail(QString *error, const QString &text)
{
    if (error)
        *error = text;
    return false;
}
/** @brief Number of periods [first, first + count) inside [0, periods), or -1 for a bad first.
 * @param[in] count Negative means to the end. */
qint64 clipped(qint64 periods, qint64 first, qint64 count)
{
    if (first < 0 || first >= periods)
        return -1;
    return count < 0 ? periods - first : std::min(count, periods - first);
}
/** @brief Reason for a period outside the file. */
QString badPeriod(qint64 period, qint64 periods)
{
    return QStringLiteral("Period %1 is outside the file's %2 periods.").arg(period).arg(periods);
}

/** @brief Cursor over a 1D binary output. */
class OutputCursor final : public IResultsCursor
{
public:
    /** @brief Read file through the panel's source code. @param[in] file Open output. */
    explicit OutputCursor(std::shared_ptr<plot::SwmmOutFile> file) : mFile(file), mSource(file) {}

    QStringList categories() const override
    {
        return {QStringLiteral("node"), QStringLiteral("link"), QStringLiteral("subcatchment"),
                QStringLiteral("system")};
    }
    QStringList objects(const QString &category) const override
    {
        const auto kind = kindOf(category);
        return kind == Kind::System ? QStringList{QString()} : mFile->names(kind);
    }
    QList<ResultVariableState> variables(const QString &category) const override
    {
        QList<ResultVariableState> result;
        const auto kind = kindOf(category);
        if (kind == Kind::Unknown)
            return result;
        const int flowUnits = swmm_output_get_flow_units(mFile->handle());
        for (const auto &descriptor : mSource.allDescriptorsForKind(kind))
            result.append({{},
                           plot::sdkVariableKey(descriptor),
                           plot::sdkVariableUnits(descriptor, flowUnits)});
        return result;
    }
    QString variableLabel(const QString &category, const QString &variableKey) const override
    {
        // IPlotService::variables() labels the same descriptor this way.
        plot::ResultDescriptor descriptor;
        return resolve(category, variableKey, &descriptor, nullptr) ? descriptor.label()
                                                                    : QString();
    }
    qint64 periodCount() const override { return mSource.periodCount(); }
    QDateTime periodTime(qint64 index) const override
    {
        double time = 0.0;
        if (index < 0 || index >= periodCount() ||
            swmm_output_get_period_time(mFile->handle(), int(index), &time) != 0)
            return {};
        return core::swmmReportDateTimeToQDateTime(time);
    }
    bool series(const QString &category, const QString &name, const QString &variableKey,
                qint64 first, qint64 count, QVector<double> *out, QString *error) override
    {
        if (!out)
            return fail(error, QStringLiteral("No output vector was given."));
        out->clear();
        plot::ResultDescriptor descriptor;
        if (!resolve(category, variableKey, &descriptor, error))
            return false;
        const auto kind = kindOf(category);
        if (kind != Kind::System && mFile->index(kind, name) < 0)
            return fail(error,
                        QStringLiteral("No %1 named '%2' in this file.").arg(category, name));
        const qint64 n = clipped(periodCount(), first, count);
        if (n < 0)
            return fail(error, badPeriod(first, periodCount()));
        // A series by unit hydrograph, land use or the like that this object does not have, as in frame().
        if (plot::reportseries::onSomeObjects(
                plot::reportseries::parseKey(descriptor.variableKey)) &&
            !mSource.resultDescriptorsFor(plot::ObjectRef(kind, name)).contains(descriptor)) {
            *out = QVector<double>(n, std::numeric_limits<double>::quiet_NaN());
            return true;
        }
        plot::SeriesData data;
        data.firstPeriod = int(first);
        mSource.getSeriesAt(kind == Kind::System ? plot::ObjectRef::forSystem()
                                                 : plot::ObjectRef(kind, name),
                            descriptor, data);
        if (!data.ok)
            return fail(error, data.errorMessage);
        if (qint64(data.values.size()) < n)
            return fail(error, QStringLiteral("The file holds fewer periods than it declares."));
        *out = QVector<double>(data.values.begin(), data.values.begin() + n);
        return true;
    }
    bool frame(const QString &category, const QString &variableKey, qint64 period,
               QVector<double> *out, QString *error) override
    {
        if (!out)
            return fail(error, QStringLiteral("No output vector was given."));
        out->clear();
        plot::ResultDescriptor descriptor;
        if (!resolve(category, variableKey, &descriptor, error))
            return false;
        if (period < 0 || period >= periodCount())
            return fail(error, badPeriod(period, periodCount()));
        const auto kind = kindOf(category);
        const auto names = objects(category);
        const int code = descriptor.isSpecies() ? plot::SwmmOutRunLayer::speciesVariableCodeFor(
                                                      descriptor.species, mFile->species(), kind)
                         : descriptor.isMeshVariable()
                             ? -1
                             : plot::SwmmOutRunLayer::variableCodeFor(descriptor.attr, kind);
        if (code < 0 || kind == Kind::System) {
            // A series by unit hydrograph, land use or the like: only some objects have it.
            if (plot::reportseries::onSomeObjects(
                    plot::reportseries::parseKey(descriptor.variableKey))) {
                *out = QVector<double>(names.size(), std::numeric_limits<double>::quiet_NaN());
                for (const auto &part : mSource.partColumns(kind)) {
                    if (part.descriptor.variableKey != descriptor.variableKey)
                        continue;
                    plot::SeriesData data;
                    data.firstPeriod = int(period);
                    mSource.readColumn(part.column, data);
                    if (!data.ok || data.values.empty())
                        return fail(error, data.errorMessage);
                    (*out)[mFile->index(kind, part.ref.name)] = data.values.front();
                }
                return true;
            }
            // Loads are computed from two series; the system has one object.
            for (const auto &name : names) {
                QVector<double> one;
                if (!series(category, name, variableKey, period, 1, &one, error)) {
                    out->clear();
                    return false;
                }
                out->append(one.value(0));
            }
            return true;
        }
        std::vector<float> values(std::size_t(names.size()));
        const int rc =
            kind == Kind::Node
                ? swmm_output_get_node_result(mFile->handle(), int(period), code, values.data())
            : kind == Kind::Link
                ? swmm_output_get_link_result(mFile->handle(), int(period), code, values.data())
                : swmm_output_get_subcatch_result(mFile->handle(), int(period), code,
                                                  values.data());
        if (rc != 0)
            return fail(
                error,
                QStringLiteral("Engine returned error %1 reading period %2.").arg(rc).arg(period));
        *out = QVector<double>(values.begin(), values.end());
        return true;
    }

private:
    /** @brief Object kind of a 1D category, Unknown for any other text. */
    static Kind kindOf(const QString &category)
    {
        return category == QLatin1String("node")           ? Kind::Node
               : category == QLatin1String("link")         ? Kind::Link
               : category == QLatin1String("subcatchment") ? Kind::Subcatch
               : category == QLatin1String("system")       ? Kind::System
                                                           : Kind::Unknown;
    }
    /** @brief Find the panel descriptor of a key. @return False with a reason when unknown. */
    bool resolve(const QString &category, const QString &key, plot::ResultDescriptor *descriptor,
                 QString *error) const
    {
        const auto kind = kindOf(category);
        if (kind == Kind::Unknown)
            return fail(error,
                        QStringLiteral("A binary output has no category '%1'.").arg(category));
        for (const auto &candidate : mSource.allDescriptorsForKind(kind))
            if (plot::sdkVariableKey(candidate) == key) {
                *descriptor = candidate;
                return true;
            }
        return fail(error, QStringLiteral("No %1 variable '%2' in this file.").arg(category, key));
    }

    std::shared_ptr<plot::SwmmOutFile> mFile; ///< Owned handle and name maps.
    plot::SwmmOutRunLayer mSource;            ///< The panel's series code over mFile.
};

/** @brief Cursor over a 2D surface output. */
class SurfaceCursor final : public IResultsCursor
{
public:
    /** @brief Take an open source. @param[in] source Owned, open HDF5 source. */
    explicit SurfaceCursor(std::unique_ptr<HDF5Mesh2DSource> source)
        : mSource(std::move(source)), mVariables(mSource->faceVariables())
    {
    }

    QStringList categories() const override { return {QStringLiteral("cell")}; }
    QStringList objects(const QString &category) const override
    {
        QStringList result;
        if (category != QLatin1String("cell"))
            return result;
        const int cells = mSource->triangleCount();
        result.reserve(cells);
        for (int cell = 0; cell < cells; ++cell)
            result.append(QString::number(cell));
        return result;
    }
    QList<ResultVariableState> variables(const QString &category) const override
    {
        QList<ResultVariableState> result;
        if (category != QLatin1String("cell"))
            return result;
        result.append({{}, QStringLiteral("depth"), QStringLiteral("m")});
        for (const auto &variable : mVariables)
            result.append({{}, variable.key(), variable.unitsKnown ? variable.units : QString()});
        return result;
    }
    QString variableLabel(const QString &category, const QString &variableKey) const override
    {
        if (category != QLatin1String("cell"))
            return {};
        // The map's depth legend reads "Depth (m)"; a result row reads "<label> [<units>]", and
        // its style panel offer falls back to the dataset name when the file gives no label.
        if (variableKey == QLatin1String("depth"))
            return QObject::tr("Depth");
        for (const auto &variable : mVariables)
            if (variable.key() == variableKey)
                return variable.label.isEmpty() ? variable.dataset : variable.label;
        return {};
    }
    qint64 periodCount() const override { return mSource->timeCount(); }
    QDateTime periodTime(qint64 index) const override
    {
        return index < 0 || index >= periodCount() ? QDateTime() : mSource->simTimeAt(int(index));
    }
    bool series(const QString &category, const QString &name, const QString &variableKey,
                qint64 first, qint64 count, QVector<double> *out, QString *error) override
    {
        if (!out)
            return fail(error, QStringLiteral("No output vector was given."));
        out->clear();
        bool number = false;
        const int cell = name.toInt(&number);
        if (category != QLatin1String("cell") || !number || cell < 0 ||
            cell >= mSource->triangleCount() || QString::number(cell) != name)
            return fail(error,
                        QStringLiteral("No %1 named '%2' in this file.").arg(category, name));
        const qint64 n = clipped(periodCount(), first, count);
        if (n < 0)
            return fail(error, badPeriod(first, periodCount()));
        QVector<double> values;
        for (qint64 period = first; period < first + n; ++period) {
            if (!frame(category, variableKey, period, &values, error)) {
                out->clear();
                return false;
            }
            out->append(values[cell]);
        }
        return true;
    }
    bool frame(const QString &category, const QString &variableKey, qint64 period,
               QVector<double> *out, QString *error) override
    {
        if (!out)
            return fail(error, QStringLiteral("No output vector was given."));
        out->clear();
        if (category != QLatin1String("cell"))
            return fail(error, QStringLiteral("A 2D output has no category '%1'.").arg(category));
        if (period < 0 || period >= periodCount())
            return fail(error, badPeriod(period, periodCount()));
        const auto cells = std::size_t(mSource->triangleCount());
        std::vector<float> values;
        // The map's depth fill reads this row.
        if (variableKey == QLatin1String("depth")) {
            if (!mSource->readDepthsAt(int(period), values) || values.size() != cells)
                return fail(error, QStringLiteral("Cannot read depth at period %1.").arg(period));
            *out = QVector<double>(values.begin(), values.end());
            return true;
        }
        const auto variable =
            std::find_if(mVariables.cbegin(), mVariables.cend(),
                         [&](const io::Mesh2DResultVariable &v) { return v.key() == variableKey; });
        if (variable == mVariables.cend())
            return fail(error,
                        QStringLiteral("No cell variable '%1' in this file.").arg(variableKey));
        // The map's result rows read this, and color only Valid cells.
        std::vector<io::Mesh2DValueStatus> status;
        if (!mSource->readFaceVariableAt(*variable, int(period), values, status) ||
            values.size() != cells || status.size() != cells)
            return fail(
                error,
                QStringLiteral("Cannot read '%1' at period %2.").arg(variableKey).arg(period));
        out->reserve(qsizetype(cells));
        for (std::size_t c = 0; c < cells; ++c)
            out->append(status[c] == io::Mesh2DValueStatus::Valid
                            ? double(values[c])
                            : std::numeric_limits<double>::quiet_NaN());
        return true;
    }

private:
    std::unique_ptr<HDF5Mesh2DSource> mSource;    ///< Own reader, apart from the map's.
    QVector<io::Mesh2DResultVariable> mVariables; ///< Catalog read once at open.
};
} // namespace

std::unique_ptr<IResultsCursor> openResultsCursor(const QString &path, QString *error)
{
    if (!QFileInfo(path).isFile()) {
        fail(error, QStringLiteral("Results file does not exist: %1").arg(path));
        return {};
    }
    if (QFileInfo(path).suffix().compare(QLatin1String("out"), Qt::CaseInsensitive) == 0) {
        auto file = plot::SwmmOutFile::open(path, error);
        if (!file)
            return {};
        return std::make_unique<OutputCursor>(std::move(file));
    }
    auto source = std::make_unique<HDF5Mesh2DSource>();
    if (!source->open(path) || source->triangleCount() <= 0) {
        fail(error, QStringLiteral("Cannot read a 2D surface output: %1").arg(path));
        return {};
    }
    return std::make_unique<SurfaceCursor>(std::move(source));
}
}
