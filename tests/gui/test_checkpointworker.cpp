/* SPDX-License-Identifier: GPL-3.0-or-later */

/**
 * @file      test_checkpointworker.cpp
 * @brief     Tests for checkpointworker.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest>
#include <QSignalSpy>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QFutureWatcher>
#include <QProcess>
#include <QProcessEnvironment>
#include <filesystem>
#include <cmath>
#include <openswmm/engine/openswmm_checkpoint.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_surface_ownership.h>
#include "simulation/checkpointworker.h"
#include "simulation/runpathlease.h"

namespace
{
/** @brief Create/name the retained checkpoint-worker evidence directory.
 * @return Owned output_checkpointworker path beneath SWMMVIS_GUI_TEST_DATA or dot.
 * mkpath failure is unchecked, existing artifacts remain and cwd is unchanged. */
QString root()
{
    const auto path = QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
                          .filePath("output_checkpointworker");
    QDir().mkpath(path);
    return path;
}
/** @brief Convert a Qt filename to the platform-native filesystem path representation.
 * @param[in] p Filename borrowed for this conversion.
 * @return Owned wide-string path on Windows, UTF-8-byte path elsewhere.
 * Does not normalize, create or check a file; conversion/allocation errors propagate. */
std::filesystem::path nativePath(const QString &p)
{
#ifdef Q_OS_WIN
    return std::filesystem::path(p.toStdWString());
#else
    return std::filesystem::path(p.toUtf8().constData());
#endif
}
/** @brief Read retained fixture bytes for preservation/digest assertions.
 * @param[in] path Filename borrowed for synchronous read.
 * @return Owned data or empty on open refusal; no separate empty/partial-read status.
 * Input is unchanged and QFile lifetime ends on return. */
QByteArray bytes(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}
/** @brief Create one new retained worker-fixture file.
 * @param[in] name Controlled relative name below root; existing targets are refused.
 * @param[in] text Bytes borrowed for synchronous write.
 * @return Owned destination path after open, or empty when NewOnly open fails.
 * Write status is unchecked, so a nonempty path does not prove complete content.
 * No nested parents beyond root are created and no engine is opened. */
QString put(const QString &name, const QByteArray &text)
{
    const auto path = QDir(root()).filePath(name);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return {};
    f.write(text);
    return path;
}
const char *deck =
    "[OPTIONS]\nFLOW_UNITS CMS\nFLOW_ROUTING DYNWAVE\nSTART_DATE 10/12/2026\nEND_DATE 10/12/2026\nEND_TIME 01:00:00\nROUTING_STEP .01\nVARIABLE_STEP 0\nREPORT_STEP 00:00:01\nIGNORE_QUALITY YES\nIGNORE_2D YES\nIGNORE_SNOWMELT YES\nIGNORE_GROUNDWATER YES\n[STORAGE]\nS 0 2 1 FUNCTIONAL 0 0 10 0 0\n[OUTFALLS]\nO -1 FREE NO\n[CONDUITS]\nC S O 10 .013 .1 0 0 0\n[XSECTIONS]\nC CIRCULAR .3 0 0 0\n";
struct Fixture {
    QString model, cp, staging;
    /** @brief Create the 1D checkpoint fixture and step it three accepted engine calls.
     * @param[in] name Controlled unique basename for model/checkpoint/report/staging artifacts.
     * Writes the fixed CMS deck, starts a native session without file profile, saves
     * a checkpoint, then closes/destroys its engine. qFatal terminates on lifecycle
     * refusal and can skip cleanup; staging mkdir and file-write outcomes are not
     * independently checked. Existing model names are refused by put; files remain. */
    Fixture(const QString &name)
    {
        model = put(name + ".inp", deck);
        cp = QDir(root()).filePath(name + ".chk");
        staging = QDir(root()).filePath(name + "-staging");
        QDir().mkpath(staging);
        auto e = swmm_engine_create();
        const auto rpt = QDir(root()).filePath(name + ".rpt");
        if (!e || swmm_engine_open(e, model.toUtf8().constData(), rpt.toUtf8().constData(), nullptr,
                                   nullptr))
            qFatal("fixture open failed");
        const SWMM_CheckpointSessionOptions opts{sizeof opts, 1, 0, nullptr, 0, nullptr};
        if (swmm_checkpoint_start_session(e, &opts))
            qFatal("fixture start failed: %s", swmm_checkpoint_last_error_msg());
        double elapsed = 0;
        for (int n = 0; n < 3; ++n)
            if (swmm_engine_step(e, &elapsed))
                qFatal("fixture step failed");
        if (swmm_checkpoint_save(e, cp.toUtf8().constData()))
            qFatal("fixture Save failed");
        swmm_engine_close(e);
        swmm_engine_destroy(e);
    }
    /** @brief Build an owned inspection request for the 1D saved checkpoint.
     * @return Request with revision-7, copied model/checkpoint/staging paths and SHA-256
     * of current model bytes. Caller keeps artifacts alive until worker completion;
     * no engine is opened and profile/operation keep their defaults. */
    CheckpointRequest request() const
    {
        CheckpointRequest r;
        r.projectRevision = "revision-7";
        r.modelPath = model;
        r.checkpointPath = cp;
        r.modelSha256 = QCryptographicHash::hash(bytes(model), QCryptographicHash::Sha256);
        r.stagingRoot = staging;
        return r;
    }
};
/** @brief Dispatch one worker request and collect its first delivered completion value.
 * @param[in,out] worker Idle controller, retained by caller throughout the wait.
 * @param[in] request Request copied by start; referenced inputs/artifacts must remain valid.
 * @return Owned CheckpointResult extracted from the last observed finished signal.
 * Uses QSignalSpy event processing and a 30 s wait; qFatal terminates on dispatch
 * refusal or timeout. Does not require result.success, destroy the controller or
 * remove staging/output artifacts itself. */
CheckpointResult finish(CheckpointWorker &worker, const CheckpointRequest &request)
{
    QSignalSpy spy(&worker, &CheckpointWorker::finished);
    if (!worker.start(request))
        qFatal("dispatch failed");
    if (spy.isEmpty() && !spy.wait(30000))
        qFatal("checkpoint worker did not drain");
    return qvariant_cast<CheckpointResult>(spy.last().at(0));
}
#ifdef OPENSWMM_HAS_2D
struct SurfaceFixture {
    QString model, cp, staging, token, authoredOutput;
    /** @brief Create the reviewed 2D source-history/file-output checkpoint fixture.
     * Writes a protected authored-output sentinel and real CMS ownership/GW/surface
     * deck, redirects runtime HDF5 output, validates the ownership preview, steps
     * fourteen calls and saves a native profile-four checkpoint. qFatal terminates
     * on native refusal and may skip cleanup; artifacts use unique fixed NewOnly
     * names and remain for review. Runtime engine is ended/closed/destroyed on success. */
    SurfaceFixture()
    {
        authoredOutput = put("original-final.h5", "protected authored result");
        QByteArray d =
            "[OPTIONS]\nFLOW_UNITS CMS\nFLOW_ROUTING DYNWAVE\nSTART_DATE 10/12/2026\nEND_DATE 10/12/2026\nEND_TIME 00:00:08\nROUTING_STEP .31\nVARIABLE_STEP 0\nWET_STEP 00:00:01\nDRY_STEP 00:00:01\nREPORT_STEP 00:00:02\nIGNORE_QUALITY YES\nIGNORE_SNOWMELT YES\nIGNORE_GROUNDWATER YES\n[STORAGE]\nSINK 0 100 0 FUNCTIONAL 0 0 10 0 0\n[RAINGAGES]\nR INTENSITY 0:00:01 1 TIMESERIES Rain\n[TIMESERIES]\nRain 10/12/2026 00:00:00 8\nRain 10/12/2026 00:00:04 0\n[SUBCATCHMENTS]\nA R SINK .0002 45 1 .5 0\n[SUBAREAS]\nA .015 .12 .03 .05 35 PERVIOUS 55\n[INFILTRATION]\nA 75 5 .3 0\n[EVAPORATION]\nCONSTANT 0\n[POLYGONS]\nA 1 0\nA 3 0\nA 3 1\nA 1 1\n[2D_OPTIONS]\nGROUNDWATER AUTO\nREPORT_2D_STEP 00:00:03\nMAX_TIMESTEP .12\nCOUPLING_SYNC .7\nOUTPUT_FILE ";
        d +=
            '"' + authoredOutput.toUtf8() +
            "\"\n[2D_VERTICES]\n0 0 0\n2 0 0\n2 2 0\n0 2 0\n[2D_QUADS]\n0 1 2 3 .03\n[2D_TRIANGLE_NODE_MAP]\n0 SINK 0 1\n[2D_AQUIFER_OPTIONS]\nMODE MESH\nNODE_ENROLMENT ROWS\nLINK_SEEPAGE NONE\nGW_ET BOUNDARY_ET\nCLOSURE CLOSED_FORM\n[2D_AQUIFER]\n* 3.6 2 .45 .05 2 HG0 1\n[2D_SURFACE_OWNERSHIP]\nA SUBCATCH UNIFORM\n";
        model = put("surface.inp", d);
        cp = QDir(root()).filePath("surface.chk");
        staging = QDir(root()).filePath("surface-staging");
        QDir().mkpath(staging);
        auto e = swmm_engine_create();
        const QDir dir(root());
        if (swmm_engine_open(e, model.toUtf8().constData(),
                             dir.filePath("surface.rpt").toUtf8().constData(),
                             dir.filePath("surface.out").toUtf8().constData(), nullptr))
            qFatal("surface fixture open: %s", swmm_get_last_error_msg(e));
        if (swmm_file_path_set(e, SWMM_FILE_OUTPUT_2D, nullptr,
                               dir.filePath("surface.h5").toUtf8().constData()))
            qFatal("surface path failed");
        int objects = 0, shares = 0, cells = 0, valid = 0;
        char t[128] = {}, diagnostic[4096] = {};
        if (swmm_surface_owner_preview(e, nullptr, -1, nullptr, 0, &objects, nullptr, 0, &shares,
                                       nullptr, 0, &cells, &valid, t, sizeof t, diagnostic,
                                       sizeof diagnostic, nullptr, nullptr) ||
            !valid)
            qFatal("surface preview: %s", diagnostic);
        token = QString::fromUtf8(t);
        const auto source = dir.filePath("surface.history").toUtf8();
        const SWMM_CheckpointSessionOptions opts{sizeof opts, 1, 4, source.constData(), 1, t};
        if (swmm_checkpoint_start_session(e, &opts))
            qFatal("surface session: %s", swmm_checkpoint_last_error_msg());
        double elapsed = 0;
        for (int n = 0; n < 14; ++n)
            if (swmm_engine_step(e, &elapsed))
                qFatal("surface step");
        if (swmm_checkpoint_save(e, cp.toUtf8().constData()))
            qFatal("surface Save: %s", swmm_checkpoint_last_error_msg());
        swmm_engine_end(e);
        swmm_engine_close(e);
        swmm_engine_destroy(e);
    }
    /** @brief Build the owned reviewed surface/file-profile inspection request.
     * @return Request carrying surface-1 revision, SHA-256, checkpoint/model/staging
     * paths, output profile four, source-history/detailed flags and ownership token.
     * Artifacts must remain alive until worker completion; no native operation occurs. */
    CheckpointRequest request() const
    {
        CheckpointRequest r;
        r.projectRevision = "surface-1";
        r.modelPath = model;
        r.checkpointPath = cp;
        r.modelSha256 = QCryptographicHash::hash(bytes(model), QCryptographicHash::Sha256);
        r.stagingRoot = staging;
        r.outputProfile = 4;
        r.sourceHistory = true;
        r.detailedSources = true;
        r.ownershipToken = token;
        return r;
    }
};
#endif
/** @brief Test whether a directory listing contains no non-dot entries.
 * @param[in] path Directory name borrowed for QDir enumeration.
 * @return True for an empty returned listing, which may also reflect missing or
 * unreadable paths; no independent existence/error check or filesystem mutation. */
bool emptyFolder(const QString &path)
{
    return QDir(path).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty();
}
}
class TestCheckpointWorker : public QObject
{
    Q_OBJECT
private slots:
    /** @brief Empty the retained artifact folder; its NewOnly fixtures refuse a previous run's files. */
    void initTestCase() { QVERIFY(QDir(root()).removeRecursively()); }
    /** @brief Require checkpoint inspection to publish owned values on the GUI thread and leave native inputs untouched.
     * Checks revision/metadata/accepted clock, idle state, unchanged checkpoint, empty
     * staging and refusal of queueSave outside a run; uses a real native fixture. */
    void inspectOwnsEngineAndReturnsQueuedValues()
    {
        Fixture f("inspect");
        CheckpointWorker worker;
        bool guiThread = false;
        connect(&worker, &CheckpointWorker::finished, this,
                [&](const auto &) { guiThread = QThread::currentThread() == thread(); });
        const auto saved = bytes(f.cp);
        auto result = finish(worker, f.request());
        QVERIFY2(result.success, qPrintable(result.error));
        QVERIFY(guiThread);
        QVERIFY(!worker.isBusy());
        QVERIFY(!result.stale);
        QCOMPARE(result.projectRevision, QString("revision-7"));
        QCOMPARE(result.metadata.value("schema_version").toInt(), 1);
        QVERIFY(result.acceptedSeconds > 0);
        QCOMPARE(bytes(f.cp), saved);
        QVERIFY(emptyFolder(f.staging));
        auto metadata = result.metadata;
        QCOMPARE(metadata.value("binary").toObject().value("enabled").toBool(), false);
        QVERIFY(!worker.queueSave(QDir(root()).filePath("not-running.chk")));
    }
    /** @brief Require checkpoint inspection to refuse a changed model digest, legacy engine, corrupt file and incompatible profile.
     * Checks staging cleanup and empty metadata for the corruption/profile cases;
     * this is worker refusal testing rather than runtime recovery. */
    void refusesChangedSnapshotAndCorruptionAndLegacy()
    {
        Fixture f("refusals");
        CheckpointWorker worker;
        auto request = f.request();
        request.modelSha256 = QByteArray(32, '0');
        auto result = finish(worker, request);
        QVERIFY(!result.success);
        QVERIFY(result.error.contains("changed"));
        QVERIFY(emptyFolder(f.staging));
        request = f.request();
        request.engineVersion = "5.2.4";
        result = finish(worker, request);
        QVERIFY(!result.success);
        QVERIFY(emptyFolder(f.staging));
        request = f.request();
        request.checkpointPath = put("corrupt.chk", "unrelated");
        result = finish(worker, request);
        QVERIFY(!result.success);
        QVERIFY(result.metadata.isEmpty());
        QVERIFY(emptyFolder(f.staging));
        request = f.request();
        request.outputProfile = 1;
        result = finish(worker, request);
        QVERIFY(!result.success);
        QVERIFY(result.metadata.isEmpty());
        QVERIFY(emptyFolder(f.staging));
    }
    /** @brief Require duplicate-start refusal, generation invalidation and cancellation to fence inspection results.
     * Waits up to 30 s for each completion, checks stale or unsuccessful results with
     * empty metadata and verifies staging resources drained. */
    void cancelAndGenerationFenceDiscardInspectionAndDrain()
    {
        Fixture f("cancel");
        CheckpointWorker worker;
        QSignalSpy spy(&worker, &CheckpointWorker::finished);
        QVERIFY(worker.start(f.request()));
        QVERIFY(!worker.start(f.request()));
        worker.invalidate();
        if (spy.isEmpty())
            QVERIFY(spy.wait(30000));
        auto r = qvariant_cast<CheckpointResult>(spy.last().at(0));
        QVERIFY(r.stale);
        QVERIFY(r.metadata.isEmpty());
        QVERIFY(emptyFolder(f.staging));
        CheckpointWorker cancelled;
        QSignalSpy other(&cancelled, &CheckpointWorker::finished);
        QVERIFY(cancelled.start(f.request()));
        cancelled.cancel();
        if (other.isEmpty())
            QVERIFY(other.wait(30000));
        r = qvariant_cast<CheckpointResult>(other.last().at(0));
        QVERIFY(!r.success);
        QVERIFY(r.metadata.isEmpty());
        QVERIFY(emptyFolder(f.staging));
    }
    /** @brief Require plugin/process-component input rows to be refused by native-only checkpoint inspection.
     * Builds both section variants, hashes each request and checks lifecycle error,
     * plugin-opening diagnostic and empty staging after completion. */
    void rejectsExternalRowsBeforeNativeOpen()
    {
        Fixture f("external");
        CheckpointWorker worker;
        for (const auto &section : QStringList{"PLUGINS", "PROCESS_COMPONENTS"}) {
            auto request = f.request();
            request.modelPath =
                put("external-" + section + ".inp",
                    QByteArray(deck) + "[" + section.toUtf8() + "]\nUnavailable RemoteProvider\n");
            request.modelSha256 =
                QCryptographicHash::hash(bytes(request.modelPath), QCryptographicHash::Sha256);
            const auto result = finish(worker, request);
            QVERIFY(!result.success);
            QCOMPARE(result.errorCode, int(SWMM_ERR_LIFECYCLE));
            QVERIFY(result.error.contains("cannot open plugin"));
            QVERIFY(emptyFolder(f.staging));
        }
    }
    /** @brief Require destroying a busy controller to drain its inspection task and staging resources.
     * The source checkpoint must survive; the test relies on destructor completion
     * rather than waiting on the finished signal explicitly. */
    void controllerDestructionWaitsForOwnedResources()
    {
        Fixture f("close");
        {
            CheckpointWorker worker;
            QVERIFY(worker.start(f.request()));
        }
        QVERIFY(emptyFolder(f.staging));
        QVERIFY(QFileInfo::exists(f.cp));
    }
    /** @brief Require cancellation after native completion to discard a compatibility result still queued to the GUI.
     * Parks GUI event delivery while polling the future for up to 30 s, then cancels,
     * waits for delivery and checks canceled/unsuccessful/empty-metadata cleanup. */
    void cancellationAfterNativeCompletionStillDiscardsQueuedInspection()
    {
        Fixture f("late-cancel");
        CheckpointWorker worker;
        QSignalSpy spy(&worker, &CheckpointWorker::finished);
        QVERIFY(worker.start(f.request()));
        auto *base = worker.findChild<QFutureWatcherBase *>();
        QVERIFY(base);
        auto *watcher = static_cast<QFutureWatcher<CheckpointResult> *>(base);
        // Keep GUI delivery parked while the native task finishes and releases
        // its engine. Cancel must fence the still-queued compatibility result.
        QElapsedTimer timer;
        timer.start();
        while (!watcher->future().isFinished() && timer.elapsed() < 30000)
            QThread::msleep(1);
        QVERIFY(watcher->future().isFinished());
        QVERIFY(spy.isEmpty());
        worker.cancel();
        QVERIFY(spy.wait(30000));
        const auto result = qvariant_cast<CheckpointResult>(spy.last().at(0));
        QVERIFY(result.cancelled);
        QVERIFY(!result.success);
        QVERIFY(result.metadata.isEmpty());
        QVERIFY(emptyFolder(f.staging));
    }
    /** @brief Require overwrite/input protection to recognize checkpoint hardlinks and directory symlinks.
     * Refuses inspection through an active alias, resume into staging and resume
     * through a symlink to a protected parent, retaining original checkpoint bytes.
     * Creates real aliases with throwing filesystem calls and retains artifacts. */
    void protectsActiveHardlinksAndDirectoryAliases()
    {
        Fixture f("paths");
        CheckpointWorker worker;
        auto request = f.request();
        const auto alias = QDir(root()).filePath("active-alias.chk");
        std::filesystem::create_hard_link(nativePath(f.cp), nativePath(alias));
        request.activePaths = {alias};
        auto result = finish(worker, request);
        QVERIFY(!result.success);
        QVERIFY(emptyFolder(f.staging));
        request = f.request();
        request.operation = CheckpointRequest::Operation::Resume;
        request.destination = f.staging;
        result = finish(worker, request);
        QVERIFY(!result.success);
        QVERIFY(emptyFolder(f.staging));
        const auto folder = QDir(root()).filePath("protected-parent"),
                   link = QDir(root()).filePath("protected-link");
        QDir().mkpath(folder);
        std::filesystem::create_directory_symlink(nativePath(folder), nativePath(link));
        request.destination = QDir(link).filePath("run");
        request.protectedInputs = {folder};
        result = finish(worker, request);
        QVERIFY(!result.success);
        QVERIFY(!QFileInfo::exists(request.destination));
        QCOMPARE(bytes(alias), bytes(f.cp));
    }
    /** @brief Require resumed runs to publish a queued checkpoint before cancellation and preserve partial output.
     * Waits up to 30 s for save/completion, checks accepted seconds, successful save
     * receipt/report existence, then independently reinspects the saved checkpoint
     * and verifies staging cleanup. */
    void resumeQueuesExclusiveSaveAtAcceptedBoundaryAndKeepsPartialOutputs()
    {
        Fixture f("resume");
        CheckpointWorker worker;
        auto request = f.request();
        request.operation = CheckpointRequest::Operation::Resume;
        request.destination = QDir(root()).filePath("resumed-run");
        const auto saved = QDir(request.destination).filePath("accepted.chk");
        QSignalSpy spy(&worker, &CheckpointWorker::finished);
        QVERIFY(worker.start(request));
        QVERIFY(worker.queueSave(saved));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(saved), 30000);
        worker.cancel();
        if (spy.isEmpty())
            QVERIFY(spy.wait(30000));
        const auto result = qvariant_cast<CheckpointResult>(spy.last().at(0));
        QVERIFY(result.cancelled);
        QVERIFY(!result.success);
        QVERIFY(result.acceptedSeconds >= .03);
        QCOMPARE(result.saves.size(), 1);
        QVERIFY2(result.saves[0].success, qPrintable(result.saves[0].error));
        QVERIFY(QFileInfo::exists(QDir(request.destination).filePath("run.rpt")));
        CheckpointWorker inspector;
        request = f.request();
        request.checkpointPath = saved;
        const auto inspected = finish(inspector, request);
        QVERIFY2(inspected.success, qPrintable(inspected.error));
        QVERIFY(inspected.acceptedSeconds >= .03);
        QVERIFY(emptyFolder(f.staging));
    }
    /** @brief Require a second resume worker to refuse a live first worker's destination.
     * Waits for the first accepted checkpoint, checks conflict/new-directory refusal,
     * cancels the first and verifies its already published checkpoint survives. */
    void concurrentWorkersCannotUseTheSameRunFolder()
    {
        Fixture f("concurrent");
        CheckpointWorker first, second;
        auto request = f.request();
        request.operation = CheckpointRequest::Operation::Resume;
        request.destination = QDir(root()).filePath("concurrent-run");
        QSignalSpy spy(&first, &CheckpointWorker::finished);
        QVERIFY(first.start(request));
        const auto cp = QDir(request.destination).filePath("ready.chk");
        QVERIFY(first.queueSave(cp));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(cp), 30000);
        auto result = finish(second, request);
        QVERIFY(!result.success);
        QVERIFY(result.error.contains("conflict") || result.error.contains("new"));
        first.cancel();
        if (spy.isEmpty())
            QVERIFY(spy.wait(30000));
        QVERIFY(QFileInfo::exists(cp));
    }
#ifdef OPENSWMM_HAS_2D
    /** @brief Require the real 2D file-profile recipe to support inspection, bundle export, resume and initial execution without overwriting authored results.
     * Skips if the file-profile capability is unavailable. Checks detailed source
     * companions, a successfully published export that becomes stale after invalidation,
     * relocatable inspection, accepted queued saves, timeline signals and finite save
     * clock. Uses up to 30 s waits and retained outputs with private runtime paths;
     * source authored-output sentinel bytes and empty staging must survive each phase. */
    void surfaceInspectionExportAndResumeUseReviewedRecipeAndPrivateWriters()
    {
        auto engine = swmm_engine_create();
        unsigned long caps = 0;
        swmm_checkpoint_capabilities(engine, &caps);
        swmm_engine_destroy(engine);
        if (!(caps & SWMM_CHECKPOINT_FILE_PROFILE))
            QSKIP("File profile unavailable in this build");
        SurfaceFixture f;
        CheckpointWorker worker;
        auto result = finish(worker, f.request());
        QVERIFY2(result.success, qPrintable(result.error));
        QVERIFY(result.metadata.value("file_outputs").toBool());
        QVERIFY(result.metadata.value("detailed_sources").toBool());
        QCOMPARE(result.metadata.value("companions").toArray().size(), 3);
        QCOMPARE(bytes(f.authoredOutput), QByteArray("protected authored result"));
        QVERIFY(emptyFolder(f.staging));
        auto request = f.request();
        request.operation = CheckpointRequest::Operation::Export;
        request.destination = QDir(root()).filePath("surface-bundle");
        QSignalSpy spy(&worker, &CheckpointWorker::finished);
        QVERIFY(worker.start(request));
        QElapsedTimer timer;
        timer.start();
        while (!QFileInfo::exists(QDir(request.destination).filePath("session.chk")) &&
               timer.elapsed() < 30000)
            QThread::msleep(5);
        QVERIFY(QFileInfo::exists(QDir(request.destination).filePath("session.chk")));
        worker.invalidate();
        if (spy.isEmpty())
            QVERIFY(spy.wait(30000));
        result = qvariant_cast<CheckpointResult>(spy.last().at(0));
        QVERIFY2(result.success, qPrintable(result.error));
        QVERIFY(result.stale);
        QCOMPARE(result.publishedPath, request.destination);
        request = f.request();
        request.checkpointPath = QDir(result.publishedPath).filePath("session.chk");
        result = finish(worker, request);
        QVERIFY2(result.success, qPrintable(result.error));
        QVERIFY(result.metadata.value("relocatable_bundle").toBool());
        request.operation = CheckpointRequest::Operation::Resume;
        request.destination = QDir(root()).filePath("surface-resumed");
        QSignalSpy resumed(&worker, &CheckpointWorker::finished);
        QVERIFY(worker.start(request));
        QVERIFY(worker.queueSave(QDir(request.destination).filePath("resumed.chk")));
        if (resumed.isEmpty())
            QVERIFY(resumed.wait(30000));
        result = qvariant_cast<CheckpointResult>(resumed.last().at(0));
        QVERIFY2(result.success, qPrintable(result.error));
        QVERIFY(!result.saves.isEmpty());
        QVERIFY2(result.saves[0].success, qPrintable(result.saves[0].error));
        QVERIFY(result.acceptedSeconds >= 8);
        QCOMPARE(bytes(f.authoredOutput), QByteArray("protected authored result"));
        QVERIFY(emptyFolder(f.staging));
        request = f.request();
        request.operation = CheckpointRequest::Operation::Run;
        request.checkpointPath.clear();
        request.destination = QDir(root()).filePath("surface-initial");
        QSignalSpy initial(&worker, &CheckpointWorker::finished),
            saved(&worker, &CheckpointWorker::saved),
            timeline(&worker, &CheckpointWorker::timeline);
        QVERIFY(worker.start(request));
        const auto initialCheckpoint = QDir(request.destination).filePath("initial.chk");
        QVERIFY(worker.queueSave(initialCheckpoint));
        if (initial.isEmpty())
            QVERIFY(initial.wait(30000));
        result = qvariant_cast<CheckpointResult>(initial.last().at(0));
        QVERIFY2(result.success, qPrintable(result.error));
        QVERIFY(result.acceptedSeconds >= 8);
        QCOMPARE(timeline.size(), 1);
        QCOMPARE(saved.size(), 1);
        const auto published = qvariant_cast<CheckpointSaveResult>(saved.last()[1]);
        QVERIFY(published.success);
        QVERIFY(std::isfinite(published.acceptedSeconds));
        request = f.request();
        request.checkpointPath = initialCheckpoint;
        result = finish(worker, request);
        QVERIFY2(result.success, qPrintable(result.error));
        QCOMPARE(bytes(f.authoredOutput), QByteArray("protected authored result"));
        QVERIFY(emptyFolder(f.staging));
    }
    /** @brief Require quitting with a 2D run in progress to wait for that run.
     * SWMMVis never deletes its main window, so no controller drains its worker before main()
     * returns. The child quits that way, in the application's order: the worker pool exists
     * before the engine first uses its HDF5 lock, so static destruction takes the lock first.
     * It keeps its artifacts under quit-child; checks a normal zero exit within 60 s. */
    void quittingWaitsForARunInProgress()
    {
        if (qEnvironmentVariableIsSet("SWMMVIS_TEST_CHECKPOINT_QUIT_CHILD")) {
            CheckpointWorker first;
            CheckpointRequest missing;
            missing.modelPath = QDir(root()).filePath("missing.inp");
            QVERIFY(!finish(first, missing).success); // The pool now exists, the lock does not.
            SurfaceFixture f;
            auto request = f.request();
            request.modelPath =
                put("long.inp", bytes(f.model).replace("END_TIME 00:00:08", "END_TIME 00:00:40"));
            request.modelSha256 =
                QCryptographicHash::hash(bytes(request.modelPath), QCryptographicHash::Sha256);
            request.operation = CheckpointRequest::Operation::Run;
            request.checkpointPath.clear();
            request.destination = QDir(root()).filePath("long-run");
            auto *worker = new CheckpointWorker; // Never deleted, like the main window's.
            QSignalSpy timeline(worker, &CheckpointWorker::timeline),
                finished(worker, &CheckpointWorker::finished);
            QVERIFY(worker->start(request));
            QTRY_VERIFY_WITH_TIMEOUT(!timeline.isEmpty() || !finished.isEmpty(), 30000);
            QVERIFY2(finished.isEmpty(),
                     qPrintable(qvariant_cast<CheckpointResult>(finished.value(0).value(0)).error));
            return;
        }
        const QString folder = QDir(root()).filePath("quit-child");
        QVERIFY(QDir().mkpath(folder));
        QProcess child;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("SWMMVIS_TEST_CHECKPOINT_QUIT_CHILD", "1");
        environment.insert("SWMMVIS_GUI_TEST_DATA", folder);
        child.setProcessEnvironment(environment);
        child.start(QCoreApplication::applicationFilePath(),
                    {"quittingWaitsForARunInProgress", "-o", "-,txt"});
        QVERIFY(child.waitForStarted());
        const bool stopped = child.waitForFinished(60000);
        if (!stopped) {
            child.kill();
            child.waitForFinished();
        }
        const QByteArray details = child.readAllStandardOutput() + child.readAllStandardError();
        QVERIFY2(stopped, details.constData());
        QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                 details.constData());
    }
#endif
    /** @brief Require unrelated leased output paths to protect writes without becoming required checkpoint inputs.
     * Starts a fresh run beside an active protected subtree, queues/saves a checkpoint,
     * cancels and checks zero error code plus successful receipt. Waits up to 30 s;
     * the unrelated growing.history need not exist or be read. */
    void unrelatedActiveFilesAreOverwriteGuardsRatherThanInputsToRead()
    {
        Fixture f("unrelated-active");
        CheckpointWorker worker;
        auto request = f.request();
        const auto folder = QDir(root()).filePath("unrelated-active-output");
        QDir().mkpath(folder);
        RunPathLease other(this);
        QString error;
        QVERIFY(other.add(folder, true, &error));
        request.protectedInputs = {QDir(folder).filePath("growing.history")};
        request.activePaths = {folder};
        request.operation = CheckpointRequest::Operation::Run;
        request.checkpointPath.clear();
        request.destination = QDir(root()).filePath("unrelated-new-run");
        QSignalSpy done(&worker, &CheckpointWorker::finished);
        QVERIFY(worker.start(request));
        QVERIFY(worker.queueSave(QDir(request.destination).filePath("safe.chk")));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(QDir(request.destination).filePath("safe.chk")),
                                 30000);
        worker.cancel();
        if (done.isEmpty())
            QVERIFY(done.wait(30000));
        const auto result = qvariant_cast<CheckpointResult>(done.last()[0]);
        QVERIFY2(result.errorCode == 0, qPrintable(result.error));
        QVERIFY(result.cancelled);
        QVERIFY(result.saves[0].success);
    }
    /** @brief Require unsupported non-file-profile bundle export to leave inputs and destination untouched.
     * Checks unsuccessful result, empty published path, absent destination and byte-
     * identical source checkpoint after a real worker completion. */
    void exportFailureDoesNotAdoptOrRemoveInputs()
    {
        Fixture f("export");
        CheckpointWorker worker;
        auto request = f.request();
        request.operation = CheckpointRequest::Operation::Export;
        request.destination = QDir(root()).filePath("non-file-bundle");
        const auto original = bytes(f.cp);
        const auto result = finish(worker, request);
        QVERIFY(!result.success);
        QVERIFY(result.publishedPath.isEmpty());
        QVERIFY(!QFileInfo::exists(request.destination));
        QCOMPARE(bytes(f.cp), original);
    }
};
QTEST_GUILESS_MAIN(TestCheckpointWorker)
#include "test_checkpointworker.moc"
