// GPL-3.0-or-later

/**
 * @file      particletracejob.cpp
 * @brief     One particle tracer job: results file in, sidecar file out.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "output/particletracejob.h"
#include "io/mesh2dh5reader.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>

namespace openswmmvis::particles
{

static_assert(TracerMesh::kEdgeStride == io::Mesh2DH5Reader::kEdgeStride,
              "the tracer reads edge fluxes in the reader's layout");

namespace
{
constexpr double kSecondsPerDay = 86400.;
QString tr(const char *text)
{
    return QCoreApplication::translate("ParticleTraceJob", text);
}
} // namespace

QString defaultParticleTracePath(const QString &resultsPath)
{
    const QFileInfo info(resultsPath);
    const QDir dir = info.dir();
    for (int n = 1;; ++n) {
        const QString candidate =
            dir.filePath(QStringLiteral("%1.ptrace-%2.h5").arg(info.completeBaseName()).arg(n));
        if (!QFileInfo::exists(candidate))
            return candidate;
    }
}

ParticleTraceReply runParticleTrace(const ParticleTraceRequest &request,
                                    const std::atomic_bool &cancel,
                                    const ParticleTraceProgress &progress)
{
    ParticleTraceReply reply;
    reply.outputPath = request.outputPath.isEmpty() ? defaultParticleTracePath(request.resultsPath)
                                                    : request.outputPath;
    const auto report = [&](double fraction, const char *stage) {
        if (progress)
            progress(fraction, tr(stage));
    };
    report(0, "Reading the mesh");
    io::Mesh2DH5Reader reader;
    if (!reader.open(request.resultsPath)) {
        reply.error = tr("Could not open %1: %2").arg(request.resultsPath, reader.lastError());
        return reply;
    }
    if (!reader.hasFaceField("Mesh2_edge_flux")) {
        reply.error = tr("%1 has no edge fluxes (Mesh2_edge_flux). The tracer needs them to keep "
                         "particles out of walls; re-run the model with the default 2D report "
                         "variables.")
                          .arg(QFileInfo(request.resultsPath).fileName());
        return reply;
    }
    std::vector<double> vx, vy, vz;
    std::vector<std::array<int, 4>> cells;
    std::vector<std::array<int, 3>> triangles;
    if (!reader.readMeshGeometry(vx, vy, vz) || !reader.readCells(cells) ||
        !reader.readTriangles(triangles)) {
        reply.error = tr("Could not read the mesh: %1").arg(reader.lastError());
        return reply;
    }
    TracerMesh mesh;
    if (!TracerMesh::build(vx, vy, cells, triangles, reader.triangleFaceMap(), mesh, &reply.error))
        return reply;
    std::vector<ReleaseSource> sources;
    if (!expandReleaseSources(request.sources, mesh, sources, &reply.error))
        return reply;
    const auto &dispersion = request.settings.dispersion;
    const bool manning = dispersion.source == DispersionSource::Elder ||
                         dispersion.source == DispersionSource::Fischer;
    if (manning && !reader.readFaceEnvelope("Mesh2_face_mannings_n", mesh.manningN)) {
        reply.error =
            tr("The %1 formula needs Manning's n per cell, and the results file has no "
               "Mesh2_face_mannings_n.")
                .arg(dispersion.source == DispersionSource::Elder ? tr("Elder") : tr("Fischer"));
        return reply;
    }
    if (dispersion.source == DispersionSource::EddyViscosity &&
        !reader.hasFaceField("Mesh2_face_eddy_viscosity")) {
        reply.error = tr("The results file has no eddy viscosity (Mesh2_face_eddy_viscosity); the "
                         "run had no turbulence closure.");
        return reply;
    }
    const bool coupling = reader.hasFaceField("Mesh2_face_coupling_flux");
    std::vector<double> days;
    if (!reader.readTimes(days) || days.size() < 2) {
        reply.error = tr("The results file has fewer than two time steps.");
        return reply;
    }
    std::vector<double> seconds(days.size());
    for (size_t i = 0; i < days.size(); ++i)
        seconds[i] = (days[i] - days[0]) * kSecondsPerDay;

    const QFileInfo results(request.resultsPath);
    TraceFileHeader header;
    header.resultsPath = results.absoluteFilePath();
    header.resultsSize = results.size();
    header.resultsModified = results.lastModified().toMSecsSinceEpoch();
    header.resultsFrames = int(days.size());
    header.cellCount = mesh.cellCount;
    io::CoordinateReference crs;
    reader.readCoordinateReference(crs);
    header.crs = crs.crs;
    header.metresPerModelUnit = crs.metresPerModelUnit;
    header.timeOriginDays = days[0];
    if (!mesh.display->vertices.isEmpty()) {
        double x0 = mesh.display->vertices.first().x(), x1 = x0,
               y0 = mesh.display->vertices.first().y(), y1 = y0;
        for (const auto &v : mesh.display->vertices) {
            x0 = std::min(x0, v.x());
            x1 = std::max(x1, v.x());
            y0 = std::min(y0, v.y());
            y1 = std::max(y1, v.y());
        }
        header.extent = QRectF(QPointF(x0, y0), QPointF(x1, y1));
    }
    header.settings = toJson(request.settings);
    header.schedule = toJson(request.schedule);
    for (const auto &s : request.sources)
        header.sources.append(toJson(s));
    for (const auto &t : request.targets)
        header.targets.append(toJson(t));

    ParticleTraceWriter writer;
    if (!writer.create(reply.outputPath, header, &reply.error))
        return reply;
    QString sinkError;
    const auto provider = [&](int index, TracerFrame &frame) {
        if (!reader.readDepthsAt(index, frame.depth) ||
            !reader.readEdgeFluxAt(index, frame.edgeFlux))
            return false;
        if (dispersion.source == DispersionSource::EddyViscosity &&
            !reader.readFaceFieldAt("Mesh2_face_eddy_viscosity", index, frame.eddyViscosity))
            return false;
        if (coupling &&
            !reader.readFaceFieldAt("Mesh2_face_coupling_flux", index, frame.couplingFlux))
            frame.couplingFlux.clear();
        return true;
    };
    const auto sink = [&](const TracerOutputFrame &frame) {
        if (sinkError.isEmpty() &&
            !writer.appendFrame(frame, mesh, days[0] + frame.time / kSecondsPerDay, &sinkError))
            return;
    };
    report(0, "Tracking particles");
    TracerRun run(mesh, seconds, request.settings, request.schedule, sources, request.targets);
    reply.result = run.run(provider, sink, cancel,
                           [&](double fraction) { report(fraction, "Tracking particles"); });
    if (reply.result.cancelled) {
        reply.cancelled = true;
        writer.abandon();
        return reply;
    }
    if (!reply.result.error.isEmpty() || !sinkError.isEmpty()) {
        reply.error = reply.result.error.isEmpty() ? sinkError : reply.result.error;
        if (reply.result.error.contains(QStringLiteral("result frame")))
            reply.error = tr("%1 (%2)").arg(reply.error, reader.lastError());
        writer.abandon();
        return reply;
    }
    if (!writer.finish(reply.result, request.targets, &reply.error))
        return reply;
    reply.header = header;
    report(1, "Done");
    return reply;
}

} // namespace openswmmvis::particles
