/**
 * @file IModelRuns.hpp
 * @brief Runs with options: any input, chosen output folder, no prompts, and their output files.
 * @details Optional SDK 1.13 GUI-thread capability, discovered with qobject_cast on
 * ExtensionHost::lifetime(). A run goes through the same native run controller as Run in the
 * ribbon and IActivityControls::startRunAttempt(), so it has the same attempt UUID in
 * IActivityEvents, the same Simulation Status row and the same one-run-per-window rule.
 * Cancel it with IActivityControls::cancelOperation(). Existing vtables are unchanged.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUuid>

/** @brief Frozen Qt identity for runs with options and their output files. */
#define OPENSWMM_MODEL_RUNS_IID "io.opensimulator.openswmm.IModelRuns/1.0"

namespace OpenSWMM::Sdk
{
/** @brief Owning description of one run of an exact Ready model generation. */
struct RunRequest {
    QUuid sessionId;            ///< Per-open model identity from ISessionEvents.
    quint64 loadGeneration = 0; ///< Exact Ready generation from a current state snapshot.
    /** @brief Input file to run. Empty runs the live model, saved first when it has changes.
     * Otherwise an existing input such as IModelInstance::snapshot(); the live model is not
     * saved. OpenSWMM 5.x engines and component execution run the live model only. */
    QString inputPath;
    /** @brief Folder for the report and binary output, named after the input
     * (`<folder>/<input stem>.rpt` and `.out`); created when missing. Empty uses the
     * configured output locations of the live model, or the input's folder for another input.
     * A 2D output file stays where the input's `[2D_OPTIONS] OUTPUT_FILE` puts it. */
    QString outputDirectory;
    QString label; ///< Simulation Status caption and process title; empty uses the input file name.
    /** @brief False: every preflight problem, including a confirmation the native Run would ask
     * for (overwriting existing results, a 2D model without a mesh), refuses the run with its
     * text in the error and shows no dialog. True: the native prompts are shown. */
    bool interactive = false;
    /** @brief True answers yes to the native Run's overwrite confirmation, without showing it:
     * the run may replace the binary and 2D results files it writes, as a user who confirms
     * does, and results open from those files are released and reloaded. False: existing results
     * refuse a non-interactive run and prompt an interactive one. Other refusals are unchanged. */
    bool overwriteOutputs = false;
    /** @brief True: results open on the model's map like a native run (live while it runs).
     * False: the run only writes its files. */
    bool attachResults = true;
};

/** @brief Owning copy of the files one accepted run writes. */
struct RunArtifacts {
    QString inputPath;         ///< Input the engine opens; a 5.x run's compatibility deck.
    QString reportPath;        ///< Report file.
    QString outputPath;        ///< Binary output file.
    QString surfaceOutputPath; ///< 2D results file, empty when the input declares none.
    /** @brief Other files the run may write: run log, report tables, LID state, `[FILES]` SAVE
     * outputs. Each exists only when the run wrote it. */
    QStringList other;
    /** @brief True once the attempt has settled in any phase; the host writes none of these files
     * after that. A failed or cancelled run may leave some of them missing or partial. */
    bool complete = false;
};

/** @brief Frozen optional capability for runs with options and their output files. */
class IModelRuns
{
public:
    /** @brief Destroy an implementation; consumers borrow the host-owned capability. */
    virtual ~IModelRuns() = default;
    /** @brief Start one run through the native run controller.
     * @param[in] request Exact model generation and options.
     * @param[out] error Optional refusal text, cleared on acceptance.
     * @return Accepted attempt UUID, the same identity IActivityEvents reports, or null when the
     * run was refused before acceptance.
     * @note GUI thread only. An accepted attempt can still settle Failed before its worker
     * starts. A non-interactive request never shows a dialog. */
    virtual QUuid startRun(const RunRequest &request, QString *error = nullptr) = 0;
    /** @brief Copy the files of one accepted attempt.
     * @param[in] operationId Attempt UUID returned by startRun() or IActivityControls.
     * @return Paths resolved at acceptance, valid from OperationAccepted for the life of the main
     * window and after the attempt is retired; empty for an unknown or refused attempt. Check
     * the files' existence: a path names where the run writes, not that it did. */
    virtual RunArtifacts runArtifacts(const QUuid &operationId) const = 0;
};
}
Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IModelRuns, OPENSWMM_MODEL_RUNS_IID)
