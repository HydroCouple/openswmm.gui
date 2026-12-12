// GPL-3.0-or-later

/**
 * @file      test_particletracefile.cpp
 * @brief     Particle tracer sidecar file and job on a synthetic 2D results file.
 *
 * The fixture mimics the engine's Default2DOutputPlugin layout for the datasets
 * the tracer reads (mesh, time, depth, edge flux, Manning's n). Everything is
 * written under PARTICLE_TRACE_GUI_TEST_OUTPUT so a reviewer can open it.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "io/mesh2dh5reader.h"
#include "output/particletracefile.h"
#include "output/particletracejob.h"
#include "output/particletracereport.h"
#include "particletrace_fixture.h"
#include <hdf5.h>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <cmath>

using namespace openswmmvis::particles;

namespace
{
QString outputDir()
{
    const QString dir = QStringLiteral(PARTICLE_TRACE_GUI_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

/** @brief Fixture written under outputDir(); see particletrace_fixture.h. */
particletrace_fixture::Fixture writeResults(const QString &name, int nx, int ny, QPointF u,
                                            int frames, double stepSeconds,
                                            bool withEdgeFlux = true)
{
    return particletrace_fixture::writeResults(outputDir(), name, nx, ny, u, frames, stepSeconds,
                                               withEdgeFlux);
}

bool buildMesh(const QString &resultsPath, TracerMesh &mesh, QString *error)
{
    openswmmvis::io::Mesh2DH5Reader reader;
    if (!reader.open(resultsPath)) {
        *error = reader.lastError();
        return false;
    }
    std::vector<double> vx, vy, vz;
    std::vector<std::array<int, 4>> cells;
    std::vector<std::array<int, 3>> triangles;
    if (!reader.readMeshGeometry(vx, vy, vz) || !reader.readCells(cells) ||
        !reader.readTriangles(triangles)) {
        *error = reader.lastError();
        return false;
    }
    return TracerMesh::build(vx, vy, cells, triangles, reader.triangleFaceMap(), mesh, error);
}
} // namespace

class ParticleTraceFileTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        // Start from a clean folder so default-path numbering is predictable.
        QDir dir(outputDir());
        for (const auto &entry : dir.entryList({"*.h5"}, QDir::Files))
            dir.remove(entry);
    }

    /** Frames written through the writer come back bit-identical through the reader. */
    void writerAndReaderRoundTrip()
    {
        const auto fixture = writeResults("roundtrip_results.h5", 6, 3, {.5, 0}, 2, 60);
        TracerMesh mesh;
        QString error;
        QVERIFY2(buildMesh(fixture.path, mesh, &error), qPrintable(error));
        QCOMPARE(mesh.cellCount, 18);
        QCOMPARE(mesh.triangleCount(), 36);
        QVERIFY(mesh.manningN.empty());

        TracerSettings settings;
        settings.decayRate = .002;
        settings.dispersion.source = DispersionSource::Elder;
        settings.dispersion.fischerWidth = 12.5;
        settings.seed = 42;
        ReleaseSchedule schedule;
        schedule.mode = ReleaseMode::Constant;
        schedule.rate = .25;
        schedule.duration = 120;
        ReleaseSource source;
        source.kind = ReleaseSource::Kind::Segment;
        source.points[0] = {1, .5};
        source.points[1] = {1, 2.5};
        source.sourceId = 3;
        ArrivalTarget target{"outlet", {5, 11, 17}};
        TraceFileHeader header;
        header.resultsPath = fixture.path;
        header.resultsSize = QFileInfo(fixture.path).size();
        header.resultsFrames = 2;
        header.cellCount = mesh.cellCount;
        header.crs = "EPSG:32632";
        header.timeOriginDays = fixture.days[0];
        header.extent = QRectF(0, 0, 6, 3);
        header.settings = toJson(settings);
        header.schedule = toJson(schedule);
        header.sources.append(toJson(source));
        header.targets.append(toJson(target));

        const QString path = QDir(outputDir()).filePath("roundtrip_trace.h5");
        ParticleTraceWriter writer;
        QVERIFY2(writer.create(path, header, &error), qPrintable(error));
        std::vector<TracerParticle> particles(4);
        for (int i = 0; i < 4; ++i) {
            auto &p = particles[size_t(i)];
            p.id = quint32(i);
            p.source = 3;
            p.state = i == 3   ? ParticleState::Pending
                      : i == 2 ? ParticleState::Stranded
                               : ParticleState::Active;
            p.position = {1.25 + i * .1, .75 + i * .2};
            p.triangle = mesh.locate(p.position);
            p.age = 10. * i;
            p.mass = .1 * (i + 1);
            p.speed = .5f * i;
            p.depth = 1.f;
        }
        TracerOutputFrame frame;
        frame.particles = &particles;
        frame.resultFrame = 0;
        frame.time = 0;
        frame.concentration.assign(size_t(mesh.cellCount), 0.f);
        frame.concentration[0] = 1.5f;
        frame.balance[Released] = .6;
        frame.balance[ActiveMass] = .3;
        frame.balance[StrandedMass] = .3;
        QVERIFY2(writer.appendFrame(frame, mesh, fixture.days[0], &error), qPrintable(error));
        particles[3].state = ParticleState::Active;
        particles[0].state = ParticleState::ExitedBoundary;
        frame.resultFrame = 1;
        frame.time = 60;
        frame.concentration[0] = 0;
        frame.concentration[7] = 2.5f;
        QVERIFY2(writer.appendFrame(frame, mesh, fixture.days[1], &error), qPrintable(error));
        TracerRunResult result;
        result.balance = frame.balance;
        result.boundaryExits[{11, 2}] = .1;
        result.boundaryExits[{35, 0}] = .05;
        result.couplingExits[4] = .2;
        result.firstArrival = {{10.f, NAN, 20.f, NAN}};
        result.arrivalMass = {{.1f, NAN, .25f, NAN}};
        result.unplaced = 2;
        result.heldWarnings = 5;
        result.released[3] = {3, .6};
        result.released[5] = {1, .25};
        QVERIFY2(writer.finish(result, {target}, &error), qPrintable(error));

        ParticleTraceReader reader;
        QVERIFY2(reader.open(path, &error), qPrintable(error));
        QCOMPARE(reader.frameCount(), 2);
        QCOMPARE(reader.resultFrames(), (std::vector<int>{0, 1}));
        QCOMPARE(reader.timesDays(), fixture.days);
        const auto &h = reader.header();
        QCOMPARE(h.resultsPath, fixture.path);
        QCOMPARE(h.crs, QString("EPSG:32632"));
        QCOMPARE(h.cellCount, 18);
        QCOMPARE(h.extent, QRectF(0, 0, 6, 3));
        const auto settingsBack = settingsFromJson(h.settings);
        QCOMPARE(settingsBack.decayRate, .002);
        QCOMPARE(int(settingsBack.dispersion.source), int(DispersionSource::Elder));
        QCOMPARE(settingsBack.dispersion.fischerWidth, 12.5);
        QCOMPARE(settingsBack.seed, quint64(42));
        const auto scheduleBack = scheduleFromJson(h.schedule);
        QCOMPARE(int(scheduleBack.mode), int(ReleaseMode::Constant));
        QCOMPARE(scheduleBack.rate, .25);
        const auto sourceBack = sourceFromJson(h.sources[0].toObject());
        QCOMPARE(int(sourceBack.kind), int(ReleaseSource::Kind::Segment));
        QCOMPARE(sourceBack.points[1], QPointF(1, 2.5));
        QCOMPARE(sourceBack.sourceId, 3);
        QCOMPARE(reader.targetNames(), QStringList{"outlet"});
        QCOMPARE(targetFromJson(h.targets[0].toObject()).cells, (std::vector<int>{5, 11, 17}));

        ParticleFrameData data;
        QVERIFY2(reader.readFrame(0, data, &error), qPrintable(error));
        QCOMPARE(data.size(), 3); // the pending particle is not stored
        QCOMPARE(data.resultFrame, 0);
        QCOMPARE(data.timeDays, fixture.days[0]);
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(data.id[size_t(i)], quint32(i));
            QCOMPARE(data.source[size_t(i)], quint16(3));
            QCOMPARE(data.state[size_t(i)],
                     quint8(particles[size_t(i)].state == ParticleState::Stranded
                                ? ParticleState::Stranded
                                : ParticleState::Active));
            QCOMPARE(data.cell[size_t(i)],
                     mesh.triangleCell[size_t(particles[size_t(i)].triangle)]);
            QCOMPARE(data.x[size_t(i)], 1.25 + i * .1);
            QCOMPARE(data.y[size_t(i)], .75 + i * .2);
            QCOMPARE(data.age[size_t(i)], float(10. * i));
            QCOMPARE(data.mass[size_t(i)], float(.1 * (i + 1)));
            QCOMPARE(data.speed[size_t(i)], .5f * i);
            QCOMPARE(data.depth[size_t(i)], 1.f);
        }
        QVERIFY2(reader.readFrame(1, data, &error), qPrintable(error));
        QCOMPARE(data.size(), 3); // 0 exited, 3 became active
        QCOMPARE(data.id, (std::vector<quint32>{1, 2, 3}));
        std::vector<float> concentration;
        QVERIFY(reader.readConcentration(1, concentration, &error));
        QCOMPARE(int(concentration.size()), 18);
        QCOMPARE(concentration[7], 2.5f);
        QCOMPARE(concentration[0], 0.f);
        std::vector<double> balance;
        QStringList terms;
        QVERIFY(reader.readBalance(balance, terms, &error));
        QCOMPARE(terms.size(), BalanceTermCount);
        QCOMPARE(terms[Released], QString("released"));
        QCOMPARE(int(balance.size()), 2 * BalanceTermCount);
        QCOMPARE(balance[size_t(BalanceTermCount + Released)], .6);
        std::vector<int> triangle, edge, cell;
        std::vector<double> mass;
        QVERIFY(reader.readBoundaryExits(triangle, edge, mass, &error));
        QCOMPARE(triangle, (std::vector<int>{11, 35}));
        QCOMPARE(edge, (std::vector<int>{2, 0}));
        QCOMPARE(mass, (std::vector<double>{.1, .05}));
        QVERIFY(reader.readCouplingExits(cell, mass, &error));
        QCOMPARE(cell, (std::vector<int>{4}));
        QCOMPARE(mass, (std::vector<double>{.2}));
        std::vector<float> arrivals;
        QVERIFY(reader.readArrivals(0, arrivals, &error));
        QCOMPARE(int(arrivals.size()), 4);
        QCOMPARE(arrivals[0], 10.f);
        QVERIFY(std::isnan(arrivals[1]));
        QVERIFY(!reader.readArrivals(1, arrivals));
        std::vector<float> arrivalMass;
        QVERIFY(reader.readArrivalMass(0, arrivalMass, &error));
        QCOMPARE(int(arrivalMass.size()), 4);
        QCOMPARE(arrivalMass[2], .25f);
        QVERIFY(std::isnan(arrivalMass[1]));
        QVERIFY(!reader.readArrivalMass(1, arrivalMass));
        QCOMPARE(h.unplaced, 2);
        QCOMPARE(h.heldWarnings, 5);
        QCOMPARE(reader.ranges().at("age"), std::make_pair(0.f, 30.f));
        QCOMPARE(reader.ranges().at("mass"), std::make_pair(.1f, .4f));
        // Over every cell of every frame, the dry and the empty ones included.
        QCOMPARE(reader.ranges().at("concentration"), std::make_pair(0.f, 2.5f));
        // What each release source placed over the run, by source id.
        QCOMPARE(h.released,
                 (QJsonArray{QJsonObject{{"source_id", 3}, {"particles", 3}, {"mass", .6}},
                             QJsonObject{{"source_id", 5}, {"particles", 1}, {"mass", .25}}}));

        // The report: the stored balance at every frame, what each source placed, the arrivals
        // timed from each particle's release.
        ParticleTraceReport report;
        QVERIFY2(buildParticleTraceReport(reader, report, &error), qPrintable(error));
        QCOMPARE(report.timesDays, fixture.days);
        QCOMPARE(int(report.balance.size()), 2);
        for (int f = 0; f < 2; ++f) {
            for (int term = 0; term < BalanceTermCount; ++term)
                QCOMPARE(report.balance[size_t(f)][size_t(term)],
                         balance[size_t(f * BalanceTermCount + term)]);
            QVERIFY(std::abs(report.closure(f)) < 1e-12);
        }
        QCOMPARE(int(report.sources.size()), 2);
        QCOMPARE(report.sources[0].sourceId, 3);
        QCOMPARE(int(report.sources[0].kind), int(ReleaseSource::Kind::Segment));
        QCOMPARE(report.sources[0].particles, 3);
        QCOMPARE(report.sources[0].mass, .6);
        QCOMPARE(report.sources[1].sourceId, 5);
        QCOMPARE(report.sources[1].particles, 1);
        QCOMPARE(report.releasedParticles, 4);
        QCOMPARE(int(report.arrivals.size()), 1);
        const auto &arrival = report.arrivals.front();
        QCOMPARE(arrival.name, QString("outlet"));
        QCOMPARE(arrival.cells, 3);
        QCOMPARE(arrival.particles, 2);
        QCOMPARE(arrival.share, .5);
        QVERIFY(std::abs(arrival.mass - .35) < 1e-6);
        const double first = (10 - scheduleBack.releaseTime(0)) / 3600.;
        const double last = (20 - scheduleBack.releaseTime(2)) / 3600.;
        QVERIFY(std::abs(arrival.firstHours - first) < 1e-9);
        QVERIFY(std::abs(arrival.lastHours - last) < 1e-9);
        QVERIFY(std::abs(arrival.medianHours - (first + last) / 2) < 1e-9);
        QVERIFY(std::abs(arrival.meanHours - (first + last) / 2) < 1e-9);
        QCOMPARE(report.unplaced, 2);
        QCOMPARE(report.heldWarnings, 5);

        // A trace written before the totals, the arrival mass and the warnings were stored opens
        // without them; its report says so.
        reader.close();
        const hid_t file = H5Fopen(QFile::encodeName(path).constData(), H5F_ACC_RDWR, H5P_DEFAULT);
        QVERIFY(file >= 0);
        QVERIFY(H5Adelete(file, "released_json") >= 0);
        QVERIFY(H5Adelete(file, "unplaced") >= 0);
        QVERIFY(H5Adelete(file, "held_warnings") >= 0);
        QVERIFY(H5Ldelete(file, "arrival_mass", H5P_DEFAULT) >= 0);
        H5Fclose(file);
        ParticleTraceReader older;
        QVERIFY2(older.open(path, &error), qPrintable(error));
        QVERIFY(older.header().released.isEmpty());
        QCOMPARE(older.header().unplaced, -1);
        QCOMPARE(older.frameCount(), 2);
        ParticleTraceReport olderReport;
        QVERIFY2(buildParticleTraceReport(older, olderReport, &error), qPrintable(error));
        QCOMPARE(int(olderReport.sources.size()), 1);
        QCOMPARE(olderReport.sources[0].particles, -1);
        QCOMPARE(olderReport.releasedParticles, scheduleBack.particleCount);
        QCOMPARE(olderReport.arrivals.front().particles, 2);
        QCOMPARE(olderReport.arrivals.front().mass, -1.);
        QCOMPARE(olderReport.unplaced, -1);
        QCOMPARE(olderReport.heldWarnings, -1);
    }

    /** The job reads a results file, tracks, and writes a trace beside it. */
    void jobWritesATraceBesideTheResults()
    {
        const auto fixture = writeResults("channel_results.h5", 200, 4, {.5, 0}, 5, 60);
        ParticleTraceRequest request;
        request.resultsPath = fixture.path;
        request.schedule.mass = 2;
        request.schedule.particleCount = 200;
        request.settings.dispersion.longitudinal = .01;
        request.settings.dispersion.transverse = .002;
        ReleaseSource point;
        point.points[0] = {3.5, 2.};
        request.sources = {point};
        request.targets = {{"x = 20", {20, 220, 420, 620}}};
        std::atomic_bool cancel{false};
        QStringList stages;
        double lastFraction = -1;
        const auto reply =
            runParticleTrace(request, cancel, [&](double fraction, const QString &stage) {
                if (!stages.contains(stage))
                    stages << stage;
                QVERIFY(fraction >= lastFraction);
                lastFraction = fraction;
            });
        QVERIFY2(reply.error.isEmpty(), qPrintable(reply.error));
        QVERIFY(!reply.cancelled);
        QCOMPARE(reply.outputPath, QDir(outputDir()).filePath("channel_results.ptrace-1.h5"));
        QVERIFY(QFileInfo::exists(reply.outputPath));
        QCOMPARE(lastFraction, 1.);
        QVERIFY(stages.contains("Tracking particles"));
        QCOMPARE(reply.header.resultsFrames, 5);
        QCOMPARE(reply.header.cellCount, 800);
        QCOMPARE(reply.header.extent, QRectF(0, 0, 200, 4));
        QVERIFY(std::abs(reply.result.balance[Released] - 2) < 1e-12);
        QVERIFY(std::abs(reply.result.balance[ActiveMass] - 2) < 1e-12);
        QCOMPARE(int(reply.result.released.size()), 1); // the one source placed it all
        QCOMPARE(reply.result.released.at(0).first, 200);
        QVERIFY(std::abs(reply.result.released.at(0).second - 2) < 1e-12);

        ParticleTraceReader reader;
        QString error;
        QVERIFY2(reader.open(reply.outputPath, &error), qPrintable(error));
        QCOMPARE(reader.frameCount(), 5);
        QCOMPARE(reader.timesDays(), fixture.days);
        QCOMPARE(reader.header().resultsPath, QFileInfo(fixture.path).absoluteFilePath());
        QCOMPARE(reader.header().resultsSize, QFileInfo(fixture.path).size());
        QCOMPARE(reader.header().released.size(), 1);
        QCOMPARE(reader.header().released[0].toObject().value("particles").toInt(), 200);
        ParticleFrameData data;
        QVERIFY(reader.readFrame(0, data));
        QCOMPARE(data.size(), 0); // released after the first output
        QVERIFY(reader.readFrame(4, data));
        QCOMPARE(data.size(), 200);
        double meanX = 0;
        for (double x : data.x)
            meanX += x / 200;
        // 240 s at 0.5 m/s from x = 3.5; the mean of 200 dispersing particles is within 3 SE
        // (sigma_L = sqrt(2 * 0.01 * 240) = 2.2 m, SE = 0.16 m).
        QVERIFY2(std::abs(meanX - 123.5) < .5, qPrintable(QString::number(meanX)));
        for (float age : data.age)
            QCOMPARE(age, 240.f);
        QCOMPARE(reader.ranges().at("age").second, 240.f);
        std::vector<float> arrivals;
        QVERIFY(reader.readArrivals(0, arrivals));
        int arrived = 0;
        for (float t : arrivals)
            arrived += std::isfinite(t);
        QCOMPARE(arrived, 200); // x = 20 is reached near t = 33 s, inside the first frame interval
        std::vector<double> balance;
        QStringList terms;
        QVERIFY(reader.readBalance(balance, terms));
        for (int f = 0; f < 5; ++f) {
            double others = 0;
            for (int term = 1; term < BalanceTermCount; ++term)
                others += balance[size_t(f * BalanceTermCount + term)];
            QVERIFY(std::abs(balance[size_t(f * BalanceTermCount + Released)] - others) < 1e-9);
        }
        // Elder dispersion finds Manning's n in the file.
        request.settings.dispersion.source = DispersionSource::Elder;
        const auto elder = runParticleTrace(request, cancel);
        QVERIFY2(elder.error.isEmpty(), qPrintable(elder.error));
        QCOMPARE(elder.outputPath, QDir(outputDir()).filePath("channel_results.ptrace-2.h5"));
        QCOMPARE(defaultParticleTracePath(fixture.path),
                 QDir(outputDir()).filePath("channel_results.ptrace-3.h5"));
    }

    /** No edge fluxes, no trace; eddy viscosity requested but absent, no trace. */
    void jobRefusesUnsuitableResults()
    {
        const auto fixture = writeResults("noflux_results.h5", 4, 2, {.5, 0}, 3, 60, false);
        ParticleTraceRequest request;
        request.resultsPath = fixture.path;
        ReleaseSource point;
        point.points[0] = {1.5, 1.};
        request.sources = {point};
        std::atomic_bool cancel{false};
        auto reply = runParticleTrace(request, cancel);
        QVERIFY(reply.error.contains("Mesh2_edge_flux"));
        QVERIFY(!QFileInfo::exists(reply.outputPath));

        const auto withFlux = writeResults("noeddy_results.h5", 4, 2, {.5, 0}, 3, 60);
        request.resultsPath = withFlux.path;
        request.settings.dispersion.source = DispersionSource::EddyViscosity;
        reply = runParticleTrace(request, cancel);
        QVERIFY(reply.error.contains("eddy viscosity"));
        QVERIFY(!QFileInfo::exists(reply.outputPath));
    }

    /** Cancellation leaves no partial file. */
    void cancelledJobLeavesNoFile()
    {
        const auto fixture = writeResults("cancel_results.h5", 10, 2, {.5, 0}, 4, 60);
        ParticleTraceRequest request;
        request.resultsPath = fixture.path;
        ReleaseSource point;
        point.points[0] = {1.5, 1.};
        request.sources = {point};
        std::atomic_bool cancel{true};
        const auto reply = runParticleTrace(request, cancel);
        QVERIFY(reply.cancelled);
        QVERIFY(reply.error.isEmpty());
        QVERIFY(!QFileInfo::exists(reply.outputPath));
    }
};

QTEST_GUILESS_MAIN(ParticleTraceFileTest)
#include "test_particletracefile.moc"
