/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file composerlaunch.h
 * @brief Open in Composer: write a composition from the saved model and build the command that
 *        opens HydroCouple Composer's window on it.
 */
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>

namespace openswmmvis::simulation {
struct ComposerLaunchRequest {
    QString name;          ///< The composition's folder name under `<model folder>/compositions`.
    QString model;         ///< The saved model. The live model in memory is not handed over.
    QJsonObject settings;  ///< The project's execution settings; `mode` is the arrangement.
    bool fromModel = true; ///< The model is the core component; otherwise the composition is empty.
    QString program;       ///< The Composer application.
    QString components;    ///< The component library folder set for component runs.
    QStringList installed; ///< Folders of installed components that still match their receipts.
};

/// The command that opens Composer's window on a composition.
struct ComposerLaunch {
    QString program;
    QString document;
    QStringList arguments;
};

/// Empty when `name` can be the composition's folder name; otherwise why it cannot.
QString composerNameProblem(const QString &name);

/// Writes `<model folder>/compositions/<name>/composition.json`, built by the code that builds a
/// component run's composition, and returns the command for it. A composition of that name is
/// never overwritten. On refusal nothing is written and `why` says what is wrong.
std::optional<ComposerLaunch> prepareComposerLaunch(const ComposerLaunchRequest &request, QString *why);
} // namespace openswmmvis::simulation
