// GPL-3.0-or-later

/**
 * @file      test_particletracefile.cpp
 * @brief     Particle tracer sidecar file, job and report on a synthetic 2D results file,
 *            through the engine's particle tracking API.
 *
 * The fixture mimics the engine's Default2DOutputPlugin layout for the datasets
 * the tracker reads (mesh, time, depth, edge flux, Manning's n). Everything is
 * written under PARTICLE_TRACE_GUI_TEST_OUTPUT so a reviewer can open it.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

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

    /** A job's trace comes back through the reader and the report: header, frames,
     *  concentration, balance, exits, arrivals, totals and ranges. */
    void jobOutputReadsBackThroughTheReaderAndReport()
    {
        // 6 x 3 unit cells, uniform 0.17 m/s east, 4 frames 10 s apart, no dispersion: four
        // particles released at x = 1 sit at x = 2.7 at frame 1 and x = 4.4 at frame 2, enter
        // the east column (x >= 5) at t = 23.5 s and leave through the east boundary at
        // t = 29.4 s, before frame 3. Arrivals are timed to the end of the tracker step they
        // happen in, so a 1 s step cap puts them at 24 s.
        const auto fixture = writeResults("roundtrip_results.h5", 6, 3, {.17, 0}, 4, 10);
        ParticleTraceRequest request;
        request.resultsPath = fixture.path;
        request.outputPath = QDir(outputDir()).filePath("roundtrip_trace.h5");
        request.settings.dispersion.fischerWidth = 12.5;
        request.settings.limits.courant = .2;
        request.settings.maxStep = 1;
        request.settings.seed = 42;
        request.schedule.mass = .6;
        request.schedule.particleCount = 4;
        ReleaseSource source;
        source.kind = ReleaseSource::Kind::Segment;
        source.points[0] = {1, .5};
        source.points[1] = {1, 2.5};
        source.sourceId = 3;
        request.sources = {source};
        request.targets = {{"outlet", {5, 11, 17}}};
        std::atomic_bool cancel{false};
        const auto reply = runParticleTrace(request, cancel);
        QVERIFY2(reply.error.isEmpty(), qPrintable(reply.error));
        QVERIFY(!reply.cancelled);
        QCOMPARE(reply.outputPath, request.outputPath);
        QCOMPARE(reply.result.outputFrames, 4);
        QCOMPARE(reply.result.unplaced, 0);
        QCOMPARE(reply.result.heldWarnings, 0);
        QVERIFY(std::abs(reply.result.balance[Released] - .6) < 1e-9);
        QVERIFY(std::abs(reply.result.balance[ExitedBoundaryMass] - .6) < 1e-9);
        QCOMPARE(reply.result.released.at(3).first, 4);
        QVERIFY(reply.result.couplingExits.empty());
        double exited = 0;
        for (const auto &[edge, mass] : reply.result.boundaryExits)
            exited += mass;
        QVERIFY(std::abs(exited - .6) < 1e-9);

        ParticleTraceReader reader;
        QString error;
        QVERIFY2(reader.open(request.outputPath, &error), qPrintable(error));
        QVERIFY(reader.isOpen());
        QCOMPARE(reader.path(), request.outputPath);
        QCOMPARE(reader.frameCount(), 4);
        QCOMPARE(reader.resultFrames(), (std::vector<int>{0, 1, 2, 3}));
        QCOMPARE(reader.timesDays(), fixture.days);
        const auto &h = reader.header();
        QCOMPARE(h.formatVersion, 1);
        QCOMPARE(h.resultsPath, QFileInfo(fixture.path).absoluteFilePath());
        QCOMPARE(h.resultsSize, QFileInfo(fixture.path).size());
        QCOMPARE(h.resultsFrames, 4);
        QCOMPARE(h.cellCount, 18);
        QVERIFY(h.crs.isEmpty()); // the fixture stores none
        QCOMPARE(h.metresPerModelUnit, 1.);
        QCOMPARE(h.timeOriginDays, fixture.days[0]);
        QCOMPARE(h.extent, QRectF(0, 0, 6, 3));
        QCOMPARE(h.unplaced, 0);
        QCOMPARE(h.heldWarnings, 0);
        QCOMPARE(reply.header.extent, h.extent);
        QCOMPARE(reply.header.released, h.released);
        const auto settingsBack = settingsFromJson(h.settings);
        QCOMPARE(settingsBack.dispersion.fischerWidth, 12.5);
        QCOMPARE(settingsBack.limits.courant, .2);
        QCOMPARE(settingsBack.maxStep, 1.);
        QCOMPARE(settingsBack.seed, quint64(42));
        QCOMPARE(int(settingsBack.dispersion.source), int(DispersionSource::Constant));
        const auto scheduleBack = scheduleFromJson(h.schedule);
        QCOMPARE(int(scheduleBack.mode), int(ReleaseMode::Pulse));
        QCOMPARE(scheduleBack.mass, .6);
        QCOMPARE(scheduleBack.particleCount, 4);
        QCOMPARE(h.sources.size(), 1);
        const auto sourceBack = sourceFromJson(h.sources[0].toObject());
        QCOMPARE(int(sourceBack.kind), int(ReleaseSource::Kind::Segment));
        QCOMPARE(sourceBack.points[0], QPointF(1, .5));
        QCOMPARE(sourceBack.points[1], QPointF(1, 2.5));
        QCOMPARE(sourceBack.sourceId, 3);
        QCOMPARE(reader.targetNames(), QStringList{"outlet"});
        QCOMPARE(targetFromJson(h.targets[0].toObject()).cells, (std::vector<int>{5, 11, 17}));
        QCOMPARE(h.released.size(), 1);
        QCOMPARE(h.released[0].toObject().value("source_id").toInt(), 3);
        QCOMPARE(h.released[0].toObject().value("particles").toInt(), 4);
        QVERIFY(std::abs(h.released[0].toObject().value("mass").toDouble() - .6) < 1e-9);

        ParticleFrameData data;
        QVERIFY2(reader.readFrame(0, data, &error), qPrintable(error));
        QCOMPARE(data.size(), 0); // frame 0 is published before the release
        QCOMPARE(data.resultFrame, 0);
        QVERIFY2(reader.readFrame(1, data, &error), qPrintable(error));
        QCOMPARE(data.size(), 4);
        QCOMPARE(data.resultFrame, 1);
        QCOMPARE(data.timeDays, fixture.days[1]);
        for (int i = 0; i < 4; ++i) {
            QCOMPARE(data.source[size_t(i)], quint16(3));
            QCOMPARE(data.state[size_t(i)], quint8(ParticleState::Active));
            QVERIFY2(std::abs(data.x[size_t(i)] - 2.7) < 1e-6,
                     qPrintable(QString::number(data.x[size_t(i)])));
            QVERIFY(data.y[size_t(i)] > .5 && data.y[size_t(i)] < 2.5);
            QCOMPARE(data.cell[size_t(i)], 2 + 6 * int(data.y[size_t(i)]));
            QCOMPARE(data.age[size_t(i)], 10.f);
            QVERIFY(std::abs(data.mass[size_t(i)] - .15f) < 1e-6f);
            QVERIFY(std::abs(data.speed[size_t(i)] - .17f) < 1e-4f);
            QCOMPARE(data.depth[size_t(i)], 1.f);
        }
        QVERIFY2(reader.readFrame(2, data, &error), qPrintable(error));
        QCOMPARE(data.size(), 4);
        for (double x : data.x)
            QVERIFY2(std::abs(x - 4.4) < 1e-6, qPrintable(QString::number(x)));
        QVERIFY2(reader.readFrame(3, data, &error), qPrintable(error));
        QCOMPARE(data.size(), 0); // all left through the east boundary at t = 29.4 s
        QVERIFY(!reader.readFrame(4, data));

        std::vector<float> concentration;
        QVERIFY(reader.readConcentration(1, concentration, &error));
        QCOMPARE(int(concentration.size()), 18);
        double total = 0;
        for (float c : concentration)
            total += c; // 0.15 per particle in 1 m3 of water each
        QVERIFY2(std::abs(total - .6) < 1e-5, qPrintable(QString::number(total)));
        std::vector<double> balance;
        QStringList terms;
        QVERIFY(reader.readBalance(balance, terms, &error));
        QCOMPARE(terms.size(), BalanceTermCount);
        QCOMPARE(terms[Released], QString("released"));
        QCOMPARE(int(balance.size()), 4 * BalanceTermCount);
        QCOMPARE(balance[Released], 0.);
        QVERIFY(std::abs(balance[BalanceTermCount + Released] - .6) < 1e-9);
        QVERIFY(std::abs(balance[BalanceTermCount + ActiveMass] - .6) < 1e-9);
        QVERIFY(std::abs(balance[3 * BalanceTermCount + ExitedBoundaryMass] - .6) < 1e-9);
        std::vector<int> triangle, edge, cell;
        std::vector<double> mass;
        QVERIFY(reader.readBoundaryExits(triangle, edge, mass, &error));
        QCOMPARE(triangle.size(), mass.size());
        QCOMPARE(edge.size(), mass.size());
        QVERIFY(!mass.empty());
        total = 0;
        for (double m : mass)
            total += m;
        QVERIFY(std::abs(total - .6) < 1e-9);
        QVERIFY(reader.readCouplingExits(cell, mass, &error));
        QVERIFY(cell.empty());
        QVERIFY(mass.empty());
        std::vector<float> arrivals;
        QVERIFY(reader.readArrivals(0, arrivals, &error));
        QCOMPARE(int(arrivals.size()), 4);
        for (float t : arrivals) // (5 - 1) / 0.17 = 23.5 s, at the end of that 1 s step
            QVERIFY2(t > 23.9 && t < 24.1, qPrintable(QString::number(t)));
        QVERIFY(!reader.readArrivals(1, arrivals));
        std::vector<float> arrivalMass;
        QVERIFY(reader.readArrivalMass(0, arrivalMass, &error));
        QCOMPARE(int(arrivalMass.size()), 4);
        for (float m : arrivalMass)
            QVERIFY(std::abs(m - .15f) < 1e-6f);
        QVERIFY(!reader.readArrivalMass(1, arrivalMass));
        QCOMPARE(reader.ranges().at("age"), std::make_pair(10.f, 20.f));
        QVERIFY(std::abs(reader.ranges().at("mass").first - .15f) < 1e-6f);
        QVERIFY(std::abs(reader.ranges().at("mass").second - .15f) < 1e-6f);
        QCOMPARE(reader.ranges().at("depth"), std::make_pair(1.f, 1.f));
        // Over every cell of every frame, the empty ones included.
        QCOMPARE(reader.ranges().at("concentration").first, 0.f);
        QVERIFY(reader.ranges().at("concentration").second > 0.f);

        // The report: the stored balance at every frame, what the source placed, the arrivals
        // timed from each particle's release.
        ParticleTraceReport report;
        QVERIFY2(buildParticleTraceReport(reader, report, &error), qPrintable(error));
        QCOMPARE(report.timesDays, fixture.days);
        QCOMPARE(int(report.balance.size()), 4);
        for (int f = 0; f < 4; ++f)
            QVERIFY(std::abs(report.closure(f)) < 1e-9);
        QCOMPARE(int(report.sources.size()), 1);
        QCOMPARE(report.sources[0].sourceId, 3);
        QCOMPARE(int(report.sources[0].kind), int(ReleaseSource::Kind::Segment));
        QCOMPARE(report.sources[0].particles, 4);
        QVERIFY(std::abs(report.sources[0].mass - .6) < 1e-9);
        QCOMPARE(report.releasedParticles, 4);
        QCOMPARE(int(report.arrivals.size()), 1);
        const auto &arrival = report.arrivals.front();
        QCOMPARE(arrival.name, QString("outlet"));
        QCOMPARE(arrival.cells, 3);
        QCOMPARE(arrival.particles, 4);
        QCOMPARE(arrival.share, 1.);
        QVERIFY(std::abs(arrival.mass - .6) < 1e-6);
        QVERIFY(arrival.firstHours > 23.9 / 3600. && arrival.lastHours < 24.1 / 3600.);
        QCOMPARE(report.unplaced, 0);
        QCOMPARE(report.heldWarnings, 0);

        // A trace written before the totals, the arrival mass and the warnings were stored opens
        // without them; its report says so.
        reader.close();
        QVERIFY(!reader.isOpen());
        const QString path = request.outputPath;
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
        QCOMPARE(older.header().heldWarnings, -1);
        QCOMPARE(older.frameCount(), 4);
        QVERIFY(older.readArrivals(0, arrivals, &error));
        QVERIFY(!older.readArrivalMass(0, arrivalMass));
        ParticleTraceReport olderReport;
        QVERIFY2(buildParticleTraceReport(older, olderReport, &error), qPrintable(error));
        QCOMPARE(int(olderReport.sources.size()), 1);
        QCOMPARE(olderReport.sources[0].particles, -1);
        QCOMPARE(olderReport.releasedParticles, scheduleBack.particleCount);
        QCOMPARE(olderReport.arrivals.front().particles, 4);
        QCOMPARE(olderReport.arrivals.front().mass, -1.);
        QCOMPARE(olderReport.unplaced, -1);
        QCOMPARE(olderReport.heldWarnings, -1);

        // A results file is not a trace.
        ParticleTraceReader wrong;
        QVERIFY(!wrong.open(fixture.path, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!wrong.isOpen());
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
