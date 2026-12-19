/**
 * @file IResultsAttachment.hpp
 * @brief Show a saved results file on a model's map, as the results of a finished run are shown.
 * @details Optional SDK 1.13 capability, discovered with qobject_cast on ExtensionHost::lifetime().
 * The file is attached through the same code that attaches results after a normal run, so
 * ResultsSourceChanged is published, the file appears in IViewEvents::viewSnapshot().results, and
 * IViewControls commands apply to it. Existing vtables are unchanged.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QObject>
#include <QString>
#include <QUuid>

/** @brief Frozen Qt identity for attaching saved results to a model's map. */
#define OPENSWMM_RESULTS_ATTACHMENT_IID "io.opensimulator.openswmm.IResultsAttachment/1.0"

namespace OpenSWMM::Sdk
{
/** @brief Frozen optional capability attaching saved results files. */
class IResultsAttachment
{
public:
    /** @brief Destroy an implementation; consumers borrow the host-owned capability. */
    virtual ~IResultsAttachment() = default;
    /** @brief Attach one saved results file to a model's map; GUI thread only.
     * @param[in] sessionId Model session whose map shows the file.
     * @param[in] loadGeneration Exact Ready generation of that model.
     * @param[in] path A 1D binary output (`.out`) or a 2D surface output (`.h5`), for example
     * RunArtifacts::outputPath or RunArtifacts::surfaceOutputPath of a run started with
     * RunRequest::attachResults false. A file already on the map is reused, not added again.
     * @param[out] error Optional reason on failure.
     * @return The results layer's ResultsViewState::layerSessionId, or null on failure. */
    virtual QUuid attachResults(const QUuid &sessionId, quint64 loadGeneration, const QString &path,
                                QString *error = nullptr) = 0;
};
}
Q_DECLARE_INTERFACE(OpenSWMM::Sdk::IResultsAttachment, OPENSWMM_RESULTS_ATTACHMENT_IID)
