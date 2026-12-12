// GPL-3.0-or-later

/**
 * @file      particletracefile.cpp
 * @brief     The particle tracer's sidecar HDF5 file: writer and reader.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "output/particletracefile.h"
#include "io/hdf5lock.h"
#include <hdf5.h>
#include <QFile>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>

namespace openswmmvis::particles
{
namespace
{
using openswmmvis::io::Hdf5Lock;
using openswmmvis::io::hdf5Mutex;

constexpr hsize_t kParticleChunk = 16384;
constexpr hsize_t kFrameChunk = 64;
const char *const kParticleFields[] = {"id", "source", "state", "cell",  "x",
                                       "y",  "age",    "mass",  "speed", "depth"};
constexpr int kParticleFieldCount = 10;
const char *const kRangeFields[] = {"age", "mass", "speed", "depth", "concentration"};

hid_t fieldType(int field)
{
    switch (field) {
    case 0:
        return H5T_NATIVE_UINT32;
    case 1:
        return H5T_NATIVE_UINT16;
    case 2:
        return H5T_NATIVE_UINT8;
    case 3:
        return H5T_NATIVE_INT32;
    case 4:
    case 5:
        return H5T_NATIVE_DOUBLE;
    default:
        return H5T_NATIVE_FLOAT;
    }
}

bool fail(QString *error, const QString &why)
{
    if (error)
        *error = why;
    return false;
}

/** @brief Create a chunked, shuffled, deflated dataset extendable along its first axis. */
hid_t createExtendable(hid_t file, const char *name, hid_t type, hsize_t cols, hsize_t chunkRows)
{
    const int rank = cols ? 2 : 1;
    hsize_t dims[2] = {0, cols}, maxdims[2] = {H5S_UNLIMITED, cols}, chunk[2] = {chunkRows, cols};
    hid_t space = H5Screate_simple(rank, dims, maxdims);
    hid_t plist = H5Pcreate(H5P_DATASET_CREATE);
    H5Pset_chunk(plist, rank, chunk);
    H5Pset_shuffle(plist);
    H5Pset_deflate(plist, 4);
    hid_t ds = H5Dcreate2(file, name, type, space, H5P_DEFAULT, plist, H5P_DEFAULT);
    H5Pclose(plist);
    H5Sclose(space);
    return ds;
}

/** @brief Append @p rows rows (each the dataset's full second extent) at the end. */
bool appendRows(hid_t ds, hid_t memType, hsize_t rows, const void *data)
{
    if (!rows)
        return true;
    hid_t space = H5Dget_space(ds);
    const int rank = H5Sget_simple_extent_ndims(space);
    hsize_t dims[2] = {0, 0};
    H5Sget_simple_extent_dims(space, dims, nullptr);
    H5Sclose(space);
    hsize_t start[2] = {dims[0], 0}, count[2] = {rows, rank == 2 ? dims[1] : 1};
    dims[0] += rows;
    if (H5Dset_extent(ds, dims) < 0)
        return false;
    hid_t fileSpace = H5Dget_space(ds);
    H5Sselect_hyperslab(fileSpace, H5S_SELECT_SET, start, nullptr, count, nullptr);
    hid_t mem = H5Screate_simple(rank, count, nullptr);
    const herr_t status = H5Dwrite(ds, memType, mem, fileSpace, H5P_DEFAULT, data);
    H5Sclose(mem);
    H5Sclose(fileSpace);
    return status >= 0;
}

/** @brief Write a whole fixed dataset. */
bool writeDataset(hid_t loc, const char *name, hid_t type, const std::vector<hsize_t> &dims,
                  const void *data)
{
    hid_t space = H5Screate_simple(int(dims.size()), dims.data(), nullptr);
    hid_t ds = H5Dcreate2(loc, name, type, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    herr_t status = ds < 0 ? -1 : 0;
    const hsize_t total =
        std::accumulate(dims.begin(), dims.end(), hsize_t(1), std::multiplies<>());
    if (status >= 0 && total > 0)
        status = H5Dwrite(ds, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, data);
    if (ds >= 0)
        H5Dclose(ds);
    H5Sclose(space);
    return status >= 0;
}

bool writeStringAttr(hid_t obj, const char *name, const QString &value)
{
    const QByteArray text = value.toUtf8();
    hid_t type = H5Tcopy(H5T_C_S1);
    H5Tset_size(type, size_t(text.size()) + 1);
    H5Tset_strpad(type, H5T_STR_NULLTERM);
    hid_t space = H5Screate(H5S_SCALAR);
    hid_t attr = H5Acreate2(obj, name, type, space, H5P_DEFAULT, H5P_DEFAULT);
    const herr_t status = attr < 0 ? -1 : H5Awrite(attr, type, text.constData());
    if (attr >= 0)
        H5Aclose(attr);
    H5Sclose(space);
    H5Tclose(type);
    return status >= 0;
}
bool writeDoubleAttr(hid_t obj, const char *name, const std::vector<double> &values)
{
    const hsize_t n = values.size();
    hid_t space = n == 1 ? H5Screate(H5S_SCALAR) : H5Screate_simple(1, &n, nullptr);
    hid_t attr = H5Acreate2(obj, name, H5T_NATIVE_DOUBLE, space, H5P_DEFAULT, H5P_DEFAULT);
    const herr_t status = attr < 0 ? -1 : H5Awrite(attr, H5T_NATIVE_DOUBLE, values.data());
    if (attr >= 0)
        H5Aclose(attr);
    H5Sclose(space);
    return status >= 0;
}
bool writeInt64Attr(hid_t obj, const char *name, qint64 value)
{
    hid_t space = H5Screate(H5S_SCALAR);
    hid_t attr = H5Acreate2(obj, name, H5T_NATIVE_INT64, space, H5P_DEFAULT, H5P_DEFAULT);
    const herr_t status = attr < 0 ? -1 : H5Awrite(attr, H5T_NATIVE_INT64, &value);
    if (attr >= 0)
        H5Aclose(attr);
    H5Sclose(space);
    return status >= 0;
}

QString readStringAttr(hid_t obj, const char *name)
{
    if (H5Aexists(obj, name) <= 0)
        return {};
    hid_t attr = H5Aopen(obj, name, H5P_DEFAULT);
    hid_t type = H5Aget_type(attr);
    QString out;
    if (H5Tget_class(type) == H5T_STRING) {
        if (H5Tis_variable_str(type) > 0) {
            char *text = nullptr;
            hid_t mem = H5Tcopy(H5T_C_S1);
            H5Tset_size(mem, H5T_VARIABLE);
            if (H5Aread(attr, mem, &text) >= 0 && text) {
                out = QString::fromUtf8(text);
                H5free_memory(text);
            }
            H5Tclose(mem);
        } else {
            std::vector<char> text(H5Tget_size(type) + 1, '\0');
            if (H5Aread(attr, type, text.data()) >= 0)
                out = QString::fromUtf8(text.data());
        }
    }
    H5Tclose(type);
    H5Aclose(attr);
    return out;
}
std::vector<double> readDoubleAttr(hid_t obj, const char *name)
{
    if (H5Aexists(obj, name) <= 0)
        return {};
    hid_t attr = H5Aopen(obj, name, H5P_DEFAULT);
    hid_t space = H5Aget_space(attr);
    const hssize_t n = H5Sget_simple_extent_npoints(space);
    std::vector<double> out(size_t(std::max<hssize_t>(n, 0)));
    if (n > 0 && H5Aread(attr, H5T_NATIVE_DOUBLE, out.data()) < 0)
        out.clear();
    H5Sclose(space);
    H5Aclose(attr);
    return out;
}
qint64 readInt64Attr(hid_t obj, const char *name, qint64 fallback)
{
    if (H5Aexists(obj, name) <= 0)
        return fallback;
    hid_t attr = H5Aopen(obj, name, H5P_DEFAULT);
    qint64 value = fallback;
    if (H5Aread(attr, H5T_NATIVE_INT64, &value) < 0)
        value = fallback;
    H5Aclose(attr);
    return value;
}

/** @brief Dataset extents, or empty when absent. */
std::vector<hsize_t> datasetDims(hid_t file, const char *name)
{
    if (H5Lexists(file, name, H5P_DEFAULT) <= 0)
        return {};
    hid_t ds = H5Dopen2(file, name, H5P_DEFAULT);
    if (ds < 0)
        return {};
    hid_t space = H5Dget_space(ds);
    std::vector<hsize_t> dims(size_t(std::max(H5Sget_simple_extent_ndims(space), 0)));
    H5Sget_simple_extent_dims(space, dims.data(), nullptr);
    H5Sclose(space);
    H5Dclose(ds);
    return dims;
}

/** @brief Read rows [start, start + count) of a 1-D or 2-D dataset into @p data. */
bool readRows(hid_t file, const char *name, hid_t memType, hsize_t start, hsize_t count, void *data)
{
    if (!count)
        return true;
    hid_t ds = H5Dopen2(file, name, H5P_DEFAULT);
    if (ds < 0)
        return false;
    hid_t fileSpace = H5Dget_space(ds);
    const int rank = H5Sget_simple_extent_ndims(fileSpace);
    hsize_t dims[2] = {0, 0};
    H5Sget_simple_extent_dims(fileSpace, dims, nullptr);
    bool ok = rank >= 1 && rank <= 2 && start + count <= dims[0];
    if (ok) {
        hsize_t offset[2] = {start, 0}, extent[2] = {count, rank == 2 ? dims[1] : 1};
        H5Sselect_hyperslab(fileSpace, H5S_SELECT_SET, offset, nullptr, extent, nullptr);
        hid_t mem = H5Screate_simple(rank, extent, nullptr);
        ok = H5Dread(ds, memType, mem, fileSpace, H5P_DEFAULT, data) >= 0;
        H5Sclose(mem);
    }
    H5Sclose(fileSpace);
    H5Dclose(ds);
    return ok;
}

template <typename T> bool readAll(hid_t file, const char *name, hid_t memType, std::vector<T> &out)
{
    const auto dims = datasetDims(file, name);
    if (dims.empty())
        return false;
    hsize_t total = 1;
    for (hsize_t d : dims)
        total *= d;
    out.resize(size_t(total));
    return readRows(file, name, memType, 0, dims[0], out.data());
}
} // namespace

// ---------------------------------------------------------------------------

struct ParticleTraceWriter::Private {
    QString path;
    hid_t file = -1;
    hid_t fields[kParticleFieldCount] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    hid_t time = -1, resultFrame = -1, frameOffset = -1, concentration = -1, balance = -1;
    qint64 rows = 0;
    bool finished = false;
    std::map<QString, std::pair<float, float>> ranges;

    void closeHandles()
    {
        for (hid_t &f : fields)
            if (f >= 0) {
                H5Dclose(f);
                f = -1;
            }
        for (hid_t *h : {&time, &resultFrame, &frameOffset, &concentration, &balance})
            if (*h >= 0) {
                H5Dclose(*h);
                *h = -1;
            }
        if (file >= 0) {
            H5Fclose(file);
            file = -1;
        }
    }
};

ParticleTraceWriter::ParticleTraceWriter() : d(std::make_unique<Private>()) {}

ParticleTraceWriter::~ParticleTraceWriter()
{
    if (!d->finished)
        abandon();
}

const QString &ParticleTraceWriter::path() const
{
    return d->path;
}

bool ParticleTraceWriter::create(const QString &path, const TraceFileHeader &header, QString *error)
{
    const Hdf5Lock lock(hdf5Mutex());
    H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
    d->path = path;
    d->file = H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    if (d->file < 0)
        return fail(error, QStringLiteral("Could not create %1").arg(path));
    const auto json = [](const QJsonObject &o) {
        return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
    };
    const auto jsonArray = [](const QJsonArray &a) {
        return QString::fromUtf8(QJsonDocument(a).toJson(QJsonDocument::Compact));
    };
    bool ok = writeInt64Attr(d->file, "format_version", header.formatVersion) &&
              writeStringAttr(d->file, "settings_json", json(header.settings)) &&
              writeStringAttr(d->file, "schedule_json", json(header.schedule)) &&
              writeStringAttr(d->file, "sources_json", jsonArray(header.sources)) &&
              writeStringAttr(d->file, "targets_json", jsonArray(header.targets)) &&
              writeStringAttr(d->file, "results_path", header.resultsPath) &&
              writeInt64Attr(d->file, "results_size", header.resultsSize) &&
              writeInt64Attr(d->file, "results_modified", header.resultsModified) &&
              writeInt64Attr(d->file, "results_frames", header.resultsFrames) &&
              writeInt64Attr(d->file, "cell_count", header.cellCount) &&
              writeStringAttr(d->file, "crs", header.crs) &&
              writeDoubleAttr(d->file, "metres_per_model_unit", {header.metresPerModelUnit}) &&
              writeDoubleAttr(d->file, "time_origin_days", {header.timeOriginDays});
    if (ok && header.extent.isValid())
        ok = writeDoubleAttr(d->file, "extent",
                             {header.extent.left(), header.extent.top(), header.extent.right(),
                              header.extent.bottom()});
    if (ok) {
        hid_t group = H5Gcreate2(d->file, "particles", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
        ok = group >= 0;
        for (int f = 0; ok && f < kParticleFieldCount; ++f)
            ok = (d->fields[f] = createExtendable(group, kParticleFields[f], fieldType(f), 0,
                                                  kParticleChunk)) >= 0;
        if (group >= 0)
            H5Gclose(group);
    }
    if (ok) {
        d->time = createExtendable(d->file, "time", H5T_NATIVE_DOUBLE, 0, kFrameChunk);
        d->resultFrame =
            createExtendable(d->file, "result_frame", H5T_NATIVE_INT32, 0, kFrameChunk);
        d->frameOffset =
            createExtendable(d->file, "frame_offset", H5T_NATIVE_INT64, 0, kFrameChunk);
        d->concentration = createExtendable(d->file, "concentration", H5T_NATIVE_FLOAT,
                                            hsize_t(std::max(header.cellCount, 1)), 1);
        d->balance =
            createExtendable(d->file, "balance", H5T_NATIVE_DOUBLE, BalanceTermCount, kFrameChunk);
        ok = d->time >= 0 && d->resultFrame >= 0 && d->frameOffset >= 0 && d->concentration >= 0 &&
             d->balance >= 0 &&
             writeStringAttr(d->time, "units", QStringLiteral("days since 1899-12-30 00:00:00"));
        QStringList terms;
        for (const char *name : kBalanceTermNames)
            terms << name;
        ok = ok && writeStringAttr(d->balance, "terms", terms.join(','));
        const qint64 zero = 0;
        ok = ok && appendRows(d->frameOffset, H5T_NATIVE_INT64, 1, &zero);
    }
    for (const char *name : kRangeFields)
        d->ranges[name] = {std::numeric_limits<float>::infinity(),
                           -std::numeric_limits<float>::infinity()};
    if (!ok) {
        abandon();
        return fail(error, QStringLiteral("Could not lay out %1").arg(path));
    }
    return true;
}

bool ParticleTraceWriter::appendFrame(const TracerOutputFrame &frame, const TracerMesh &mesh,
                                      double timeDays, QString *error)
{
    const Hdf5Lock lock(hdf5Mutex());
    if (d->file < 0)
        return fail(error, QStringLiteral("The trace file is not open"));
    ParticleFrameData rows;
    for (const auto &p : *frame.particles) {
        if (p.state != ParticleState::Active && p.state != ParticleState::Stranded)
            continue;
        rows.id.push_back(p.id);
        rows.source.push_back(p.source);
        rows.state.push_back(quint8(p.state));
        rows.cell.push_back(mesh.triangleCell[size_t(p.triangle)]);
        rows.x.push_back(p.position.x());
        rows.y.push_back(p.position.y());
        rows.age.push_back(float(p.age));
        rows.mass.push_back(float(p.mass));
        rows.speed.push_back(p.speed);
        rows.depth.push_back(p.depth);
    }
    const auto widen = [&](const char *name, const std::vector<float> &values) {
        auto &range = d->ranges[name];
        for (float v : values)
            if (std::isfinite(v)) {
                range.first = std::min(range.first, v);
                range.second = std::max(range.second, v);
            }
    };
    widen("age", rows.age);
    widen("mass", rows.mass);
    widen("speed", rows.speed);
    widen("depth", rows.depth);
    const hsize_t n = hsize_t(rows.size());
    const void *data[kParticleFieldCount] = {
        rows.id.data(),    rows.source.data(), rows.state.data(), rows.cell.data(),
        rows.x.data(),     rows.y.data(),      rows.age.data(),   rows.mass.data(),
        rows.speed.data(), rows.depth.data()};
    bool ok = true;
    for (int f = 0; ok && f < kParticleFieldCount; ++f)
        ok = appendRows(d->fields[f], fieldType(f), n, data[f]);
    d->rows += qint64(n);
    const int resultFrame = frame.resultFrame;
    std::vector<float> concentration = frame.concentration;
    if (concentration.empty())
        concentration.assign(size_t(std::max(mesh.cellCount, 1)), 0.f);
    widen("concentration", concentration);
    ok = ok && appendRows(d->time, H5T_NATIVE_DOUBLE, 1, &timeDays) &&
         appendRows(d->resultFrame, H5T_NATIVE_INT32, 1, &resultFrame) &&
         appendRows(d->frameOffset, H5T_NATIVE_INT64, 1, &d->rows) &&
         appendRows(d->concentration, H5T_NATIVE_FLOAT, 1, concentration.data()) &&
         appendRows(d->balance, H5T_NATIVE_DOUBLE, 1, frame.balance.data());
    if (!ok)
        return fail(
            error,
            QStringLiteral("Could not write frame %1 to %2").arg(frame.resultFrame).arg(d->path));
    return true;
}

bool ParticleTraceWriter::finish(const TracerRunResult &result,
                                 const std::vector<ArrivalTarget> &targets, QString *error)
{
    const Hdf5Lock lock(hdf5Mutex());
    if (d->file < 0)
        return fail(error, QStringLiteral("The trace file is not open"));
    bool ok = true;
    hid_t exits = H5Gcreate2(d->file, "exits", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    hid_t boundary = H5Gcreate2(exits, "boundary", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    hid_t coupling = H5Gcreate2(exits, "coupling", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    ok = exits >= 0 && boundary >= 0 && coupling >= 0;
    {
        std::vector<int> triangle, edge;
        std::vector<double> mass;
        for (const auto &[key, m] : result.boundaryExits) {
            triangle.push_back(key.first);
            edge.push_back(key.second);
            mass.push_back(m);
        }
        const hsize_t n = triangle.size();
        ok = ok && writeDataset(boundary, "triangle", H5T_NATIVE_INT32, {n}, triangle.data()) &&
             writeDataset(boundary, "edge", H5T_NATIVE_INT32, {n}, edge.data()) &&
             writeDataset(boundary, "mass", H5T_NATIVE_DOUBLE, {n}, mass.data());
    }
    {
        std::vector<int> cell;
        std::vector<double> mass;
        for (const auto &[c, m] : result.couplingExits) {
            cell.push_back(c);
            mass.push_back(m);
        }
        const hsize_t n = cell.size();
        ok = ok && writeDataset(coupling, "cell", H5T_NATIVE_INT32, {n}, cell.data()) &&
             writeDataset(coupling, "mass", H5T_NATIVE_DOUBLE, {n}, mass.data());
    }
    if (coupling >= 0)
        H5Gclose(coupling);
    if (boundary >= 0)
        H5Gclose(boundary);
    if (exits >= 0)
        H5Gclose(exits);
    {
        QJsonArray released;
        for (const auto &[source, totals] : result.released)
            released.append(QJsonObject{
                {"source_id", source}, {"particles", totals.first}, {"mass", totals.second}});
        ok = ok && writeStringAttr(
                       d->file, "released_json",
                       QString::fromUtf8(QJsonDocument(released).toJson(QJsonDocument::Compact)));
    }
    const auto writeTable = [&](const char *name, const std::vector<std::vector<float>> &rows) {
        std::vector<float> flat;
        for (const auto &row : rows)
            flat.insert(flat.end(), row.begin(), row.end());
        return writeDataset(d->file, name, H5T_NATIVE_FLOAT,
                            {hsize_t(rows.size()), hsize_t(rows.front().size())}, flat.data());
    };
    if (ok && !targets.empty() && !result.firstArrival.empty())
        ok = writeTable("arrivals", result.firstArrival) &&
             (result.arrivalMass.size() != result.firstArrival.size() ||
              writeTable("arrival_mass", result.arrivalMass));
    for (const char *name : kRangeFields) {
        auto range = d->ranges[name];
        if (!(range.first <= range.second))
            range = {0.f, 0.f};
        ok = ok && writeDoubleAttr(d->file, (QStringLiteral("range_") + name).toUtf8().constData(),
                                   {double(range.first), double(range.second)});
    }
    ok = ok && writeInt64Attr(d->file, "unplaced", result.unplaced) &&
         writeInt64Attr(d->file, "held_warnings", result.heldWarnings);
    if (!ok) {
        abandon();
        return fail(error, QStringLiteral("Could not finish %1").arg(d->path));
    }
    d->closeHandles();
    d->finished = true;
    return true;
}

void ParticleTraceWriter::abandon()
{
    const Hdf5Lock lock(hdf5Mutex());
    d->closeHandles();
    if (!d->path.isEmpty())
        QFile::remove(d->path);
    d->finished = true;
}

// ---------------------------------------------------------------------------

struct ParticleTraceReader::Private {
    QString path;
    hid_t file = -1;
    TraceFileHeader header;
    std::vector<double> times;
    std::vector<int> resultFrames;
    std::vector<qint64> offsets;
    std::map<QString, std::pair<float, float>> ranges;
};

ParticleTraceReader::ParticleTraceReader() : d(std::make_unique<Private>()) {}
ParticleTraceReader::~ParticleTraceReader()
{
    close();
}

bool ParticleTraceReader::open(const QString &path, QString *error)
{
    const Hdf5Lock lock(hdf5Mutex());
    H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
    close();
    d->path = path;
    d->file = H5Fopen(path.toUtf8().constData(), H5F_ACC_RDONLY, H5P_DEFAULT);
    if (d->file < 0)
        return fail(error, QStringLiteral("Could not open %1").arg(path));
    auto &h = d->header;
    h.formatVersion = int(readInt64Attr(d->file, "format_version", 0));
    if (h.formatVersion != 1) {
        close();
        return fail(error, QStringLiteral("%1 is not a particle trace file").arg(path));
    }
    const auto object = [&](const char *name) {
        return QJsonDocument::fromJson(readStringAttr(d->file, name).toUtf8()).object();
    };
    const auto array = [&](const char *name) {
        return QJsonDocument::fromJson(readStringAttr(d->file, name).toUtf8()).array();
    };
    h.settings = object("settings_json");
    h.schedule = object("schedule_json");
    h.sources = array("sources_json");
    h.targets = array("targets_json");
    h.released = array("released_json");
    h.resultsPath = readStringAttr(d->file, "results_path");
    h.resultsSize = readInt64Attr(d->file, "results_size", -1);
    h.resultsModified = readInt64Attr(d->file, "results_modified", 0);
    h.resultsFrames = int(readInt64Attr(d->file, "results_frames", 0));
    h.cellCount = int(readInt64Attr(d->file, "cell_count", 0));
    h.unplaced = int(readInt64Attr(d->file, "unplaced", -1));
    h.heldWarnings = int(readInt64Attr(d->file, "held_warnings", -1));
    h.crs = readStringAttr(d->file, "crs");
    const auto scale = readDoubleAttr(d->file, "metres_per_model_unit");
    h.metresPerModelUnit = scale.empty() ? 1. : scale.front();
    const auto origin = readDoubleAttr(d->file, "time_origin_days");
    h.timeOriginDays = origin.empty() ? 0. : origin.front();
    const auto extent = readDoubleAttr(d->file, "extent");
    if (extent.size() == 4)
        h.extent = QRectF(QPointF(extent[0], extent[1]), QPointF(extent[2], extent[3]));
    for (const char *name : kRangeFields) {
        const auto range =
            readDoubleAttr(d->file, (QStringLiteral("range_") + name).toUtf8().constData());
        if (range.size() == 2)
            d->ranges[name] = {float(range[0]), float(range[1])};
    }
    if (!readAll(d->file, "time", H5T_NATIVE_DOUBLE, d->times) ||
        !readAll(d->file, "result_frame", H5T_NATIVE_INT32, d->resultFrames) ||
        !readAll(d->file, "frame_offset", H5T_NATIVE_INT64, d->offsets) ||
        d->offsets.size() != d->times.size() + 1 || d->resultFrames.size() != d->times.size()) {
        close();
        return fail(error, QStringLiteral("%1 has an inconsistent frame index").arg(path));
    }
    return true;
}

void ParticleTraceReader::close()
{
    const Hdf5Lock lock(hdf5Mutex());
    if (d->file >= 0)
        H5Fclose(d->file);
    d->file = -1;
    d->times.clear();
    d->resultFrames.clear();
    d->offsets.clear();
    d->ranges.clear();
    d->header = {};
}

bool ParticleTraceReader::isOpen() const
{
    return d->file >= 0;
}
const QString &ParticleTraceReader::path() const
{
    return d->path;
}
const TraceFileHeader &ParticleTraceReader::header() const
{
    return d->header;
}
int ParticleTraceReader::frameCount() const
{
    return int(d->times.size());
}
const std::vector<double> &ParticleTraceReader::timesDays() const
{
    return d->times;
}
const std::vector<int> &ParticleTraceReader::resultFrames() const
{
    return d->resultFrames;
}
const std::map<QString, std::pair<float, float>> &ParticleTraceReader::ranges() const
{
    return d->ranges;
}

bool ParticleTraceReader::readFrame(int index, ParticleFrameData &out, QString *error) const
{
    const Hdf5Lock lock(hdf5Mutex());
    out = {};
    if (d->file < 0 || index < 0 || index >= frameCount())
        return fail(error, QStringLiteral("Frame %1 is not in the trace file").arg(index));
    out.timeDays = d->times[size_t(index)];
    out.resultFrame = d->resultFrames[size_t(index)];
    const hsize_t start = hsize_t(d->offsets[size_t(index)]),
                  count = hsize_t(d->offsets[size_t(index) + 1] - d->offsets[size_t(index)]);
    out.id.resize(count);
    out.source.resize(count);
    out.state.resize(count);
    out.cell.resize(count);
    out.x.resize(count);
    out.y.resize(count);
    out.age.resize(count);
    out.mass.resize(count);
    out.speed.resize(count);
    out.depth.resize(count);
    void *data[kParticleFieldCount] = {
        out.id.data(), out.source.data(), out.state.data(), out.cell.data(),  out.x.data(),
        out.y.data(),  out.age.data(),    out.mass.data(),  out.speed.data(), out.depth.data()};
    for (int f = 0; f < kParticleFieldCount; ++f)
        if (!readRows(d->file,
                      (QStringLiteral("particles/") + kParticleFields[f]).toUtf8().constData(),
                      fieldType(f), start, count, data[f]))
            return fail(
                error,
                QStringLiteral("Could not read %1 of frame %2").arg(kParticleFields[f]).arg(index));
    return true;
}

bool ParticleTraceReader::readConcentration(int index, std::vector<float> &out,
                                            QString *error) const
{
    const Hdf5Lock lock(hdf5Mutex());
    out.clear();
    if (d->file < 0 || index < 0 || index >= frameCount())
        return fail(error, QStringLiteral("Frame %1 is not in the trace file").arg(index));
    const auto dims = datasetDims(d->file, "concentration");
    if (dims.size() != 2)
        return fail(error, QStringLiteral("No concentration in the trace file"));
    out.resize(size_t(dims[1]));
    if (!readRows(d->file, "concentration", H5T_NATIVE_FLOAT, hsize_t(index), 1, out.data()))
        return fail(error, QStringLiteral("Could not read concentration of frame %1").arg(index));
    return true;
}

bool ParticleTraceReader::readBalance(std::vector<double> &rows, QStringList &terms,
                                      QString *error) const
{
    const Hdf5Lock lock(hdf5Mutex());
    rows.clear();
    terms.clear();
    if (d->file < 0 || !readAll(d->file, "balance", H5T_NATIVE_DOUBLE, rows))
        return fail(error, QStringLiteral("No balance in the trace file"));
    hid_t ds = H5Dopen2(d->file, "balance", H5P_DEFAULT);
    terms = readStringAttr(ds, "terms").split(',', Qt::SkipEmptyParts);
    H5Dclose(ds);
    return !terms.isEmpty();
}

bool ParticleTraceReader::readBoundaryExits(std::vector<int> &triangle, std::vector<int> &edge,
                                            std::vector<double> &mass, QString *error) const
{
    const Hdf5Lock lock(hdf5Mutex());
    triangle.clear();
    edge.clear();
    mass.clear();
    if (d->file < 0 || datasetDims(d->file, "exits/boundary/mass").empty())
        return fail(error, QStringLiteral("No boundary exits in the trace file"));
    if (datasetDims(d->file, "exits/boundary/mass").front() == 0)
        return true;
    return readAll(d->file, "exits/boundary/triangle", H5T_NATIVE_INT32, triangle) &&
           readAll(d->file, "exits/boundary/edge", H5T_NATIVE_INT32, edge) &&
           readAll(d->file, "exits/boundary/mass", H5T_NATIVE_DOUBLE, mass);
}

bool ParticleTraceReader::readCouplingExits(std::vector<int> &cell, std::vector<double> &mass,
                                            QString *error) const
{
    const Hdf5Lock lock(hdf5Mutex());
    cell.clear();
    mass.clear();
    if (d->file < 0 || datasetDims(d->file, "exits/coupling/mass").empty())
        return fail(error, QStringLiteral("No coupling exits in the trace file"));
    if (datasetDims(d->file, "exits/coupling/mass").front() == 0)
        return true;
    return readAll(d->file, "exits/coupling/cell", H5T_NATIVE_INT32, cell) &&
           readAll(d->file, "exits/coupling/mass", H5T_NATIVE_DOUBLE, mass);
}

QStringList ParticleTraceReader::targetNames() const
{
    QStringList names;
    for (const auto &t : d->header.targets)
        names << t.toObject().value("name").toString();
    return names;
}

bool ParticleTraceReader::readArrivals(int target, std::vector<float> &firstArrival,
                                       QString *error) const
{
    const Hdf5Lock lock(hdf5Mutex());
    firstArrival.clear();
    const auto dims = d->file < 0 ? std::vector<hsize_t>{} : datasetDims(d->file, "arrivals");
    if (dims.size() != 2 || target < 0 || hsize_t(target) >= dims[0])
        return fail(error,
                    QStringLiteral("Target %1 has no arrivals in the trace file").arg(target));
    firstArrival.resize(size_t(dims[1]));
    return readRows(d->file, "arrivals", H5T_NATIVE_FLOAT, hsize_t(target), 1, firstArrival.data());
}

bool ParticleTraceReader::readArrivalMass(int target, std::vector<float> &mass,
                                          QString *error) const
{
    const Hdf5Lock lock(hdf5Mutex());
    mass.clear();
    const auto dims = d->file < 0 ? std::vector<hsize_t>{} : datasetDims(d->file, "arrival_mass");
    if (dims.size() != 2 || target < 0 || hsize_t(target) >= dims[0])
        return fail(error,
                    QStringLiteral("Target %1 has no arrival mass in the trace file").arg(target));
    mass.resize(size_t(dims[1]));
    return readRows(d->file, "arrival_mass", H5T_NATIVE_FLOAT, hsize_t(target), 1, mass.data());
}

} // namespace openswmmvis::particles
