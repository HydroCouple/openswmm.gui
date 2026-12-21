// GPL-3.0-or-later

/**
 * @file      particletracefile.h
 * @brief     The particle tracer's sidecar HDF5 file as the layer and the
 *            report read it, and the conversions between the GUI's run
 *            description and the engine's particle tracking C API.
 *
 * The file (format version 1, `<results stem>.ptrace-<n>.h5` beside the 2D
 * results) is written by the engine's particle tracking post-processor
 * (openswmm_particle_tracking.h); ParticleTraceReader wraps its reader
 * (`swmm_ptrace_*`) and presents the header as the JSON the project file and
 * the report already use.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include "output/particletracerun.h"
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_particle_tracking.h>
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

// The GUI's run description in the engine's terms and back. A polygon source carries its
// ring separately, as interleaved x,y.
SWMM_ParticleSettings toEngine(const TracerSettings &settings);
TracerSettings settingsFromEngine(const SWMM_ParticleSettings &settings);
SWMM_ParticleSchedule toEngine(const ReleaseSchedule &schedule);
ReleaseSchedule scheduleFromEngine(const SWMM_ParticleSchedule &schedule);
SWMM_ParticleSource toEngine(const ReleaseSource &source, std::vector<double> &ringXY);
ReleaseSource sourceFromEngine(const SWMM_ParticleSource &source,
                               const std::vector<double> &ringXY);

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
     *  concentration. */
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
