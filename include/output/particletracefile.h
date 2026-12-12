// GPL-3.0-or-later

/**
 * @file      particletracefile.h
 * @brief     The particle tracer's sidecar HDF5 file: writer used by the run
 *            and reader used by the layer and the report.
 *
 * Layout (version 1), written next to the 2D results file as
 * `<results stem>.ptrace-<n>.h5`:
 *   - root attributes: format_version, settings_json, schedule_json,
 *     sources_json, targets_json, results_path, results_size,
 *     results_modified, results_frames, cell_count, crs,
 *     metres_per_model_unit, time_origin_days, range_<field> [min,max]
 *     (age, mass, speed, depth, concentration), released_json (per source:
 *     the particles and mass it placed)
 *   - /time [nOut] f64 days since 1899-12-30; /result_frame [nOut] i32;
 *     /frame_offset [nOut+1] i64 (frame f is particle rows
 *     [offset[f], offset[f+1]))
 *   - /particles/{id u32, source u16, state u8, cell i32, x f64, y f64,
 *     age f32, mass f32, speed f32, depth f32}: active and stranded
 *     particles of every output frame, flat, chunked and compressed
 *   - /concentration [nOut, nCell] f32 mass per m3 of water
 *   - /balance [nOut, 7] f64 with a `terms` attribute
 *   - /exits/boundary/{triangle i32, edge i32, mass f64},
 *     /exits/coupling/{cell i32, mass f64}
 *   - /arrivals [nTargets, nParticles] f32 first-arrival seconds (NaN = never)
 *   - /arrival_mass [nTargets, nParticles] f32 the particle's mass on arriving (NaN = never;
 *     absent from traces written before it)
 *   - root attributes unplaced, held_warnings: the run's warning counts
 *
 * Every call holds io::hdf5Mutex(), the lock the results reader uses.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include "output/particletracerun.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <map>
#include <memory>
#include <vector>

namespace openswmmvis::particles
{

struct TraceFileHeader {
    int formatVersion = 1;
    QString resultsPath;        ///< the 2D results file this trace was computed from
    qint64 resultsSize = -1;    ///< bytes, to detect a changed results file
    qint64 resultsModified = 0; ///< ms since the epoch
    int resultsFrames = 0;
    int cellCount = 0;
    QString crs;
    double metresPerModelUnit = 1;
    double timeOriginDays = 0; ///< results frame 0, days since 1899-12-30
    QRectF extent;             ///< mesh bounds in the stored coordinates; null when unknown
    QJsonObject settings, schedule;
    QJsonArray sources, targets;
    /** Per release source id: {source_id, particles, mass} placed over the run; written when
     *  the run finishes, empty for traces made before it was stored. */
    QJsonArray released;
    int unplaced = -1;     ///< particles that started outside the mesh; -1 = not stored
    int heldWarnings = -1; ///< particle steps held at the step or reflection cap; -1 = not stored
};

/** @brief One stored output frame, as parallel arrays. */
struct ParticleFrameData {
    double timeDays = 0;
    int resultFrame = -1;
    std::vector<quint32> id;
    std::vector<quint16> source;
    std::vector<quint8> state;
    std::vector<int> cell;
    std::vector<double> x, y;
    std::vector<float> age, mass, speed, depth;
    int size() const { return int(id.size()); }
};

class ParticleTraceWriter
{
public:
    ParticleTraceWriter();
    /** @brief A writer that was never finished abandons its file. */
    ~ParticleTraceWriter();
    ParticleTraceWriter(const ParticleTraceWriter &) = delete;
    ParticleTraceWriter &operator=(const ParticleTraceWriter &) = delete;

    bool create(const QString &path, const TraceFileHeader &header, QString *error);
    /** @brief Store the active and stranded particles, concentration and balance of @p frame. */
    bool appendFrame(const TracerOutputFrame &frame, const TracerMesh &mesh, double timeDays,
                     QString *error);
    /** @brief Store exits, arrivals and attribute ranges, then close. */
    bool finish(const TracerRunResult &result, const std::vector<ArrivalTarget> &targets,
                QString *error);
    /** @brief Close and delete the file (cancel or failure). */
    void abandon();
    const QString &path() const;

private:
    struct Private;
    std::unique_ptr<Private> d;
};

class ParticleTraceReader
{
public:
    ParticleTraceReader();
    ~ParticleTraceReader();
    ParticleTraceReader(const ParticleTraceReader &) = delete;
    ParticleTraceReader &operator=(const ParticleTraceReader &) = delete;

    bool open(const QString &path, QString *error);
    void close();
    bool isOpen() const;
    const QString &path() const;
    const TraceFileHeader &header() const;
    int frameCount() const;
    const std::vector<double> &timesDays() const;
    const std::vector<int> &resultFrames() const;
    /** @brief Whole-run [min, max] per particle field (age, mass, speed, depth) and of the cells'
     *  concentration; a trace written before the concentration range has none for it. */
    const std::map<QString, std::pair<float, float>> &ranges() const;

    bool readFrame(int index, ParticleFrameData &out, QString *error = nullptr) const;
    bool readConcentration(int index, std::vector<float> &out, QString *error = nullptr) const;
    /** @param rows frameCount() x terms.size(), row-major. */
    bool readBalance(std::vector<double> &rows, QStringList &terms, QString *error = nullptr) const;
    bool readBoundaryExits(std::vector<int> &triangle, std::vector<int> &edge,
                           std::vector<double> &mass, QString *error = nullptr) const;
    bool readCouplingExits(std::vector<int> &cell, std::vector<double> &mass,
                           QString *error = nullptr) const;
    QStringList targetNames() const;
    bool readArrivals(int target, std::vector<float> &firstArrival, QString *error = nullptr) const;
    /** @brief The mass each particle held when it first reached @p target (NaN = never); false
     *  for a trace written before it was stored. */
    bool readArrivalMass(int target, std::vector<float> &mass, QString *error = nullptr) const;

private:
    struct Private;
    std::unique_ptr<Private> d;
};

} // namespace openswmmvis::particles
