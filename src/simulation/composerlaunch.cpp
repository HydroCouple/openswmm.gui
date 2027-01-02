/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "simulation/composerlaunch.h"

#include "simulation/componentexecution.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>

namespace openswmmvis::simulation {
namespace {
QString text(const char *source) { return QCoreApplication::translate("ComposerLaunch", source); }
} // namespace

QString composerNameProblem(const QString &name)
{
    // A folder name on every platform: no separators, no leading dot, no trailing dot or space.
    static const QRegularExpression allowed(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9 ._-]{0,62}[A-Za-z0-9_-]$|^[A-Za-z0-9]$"));
    if (!allowed.match(name).hasMatch())
        return text("Use 1 to 64 letters, digits, spaces, dots, hyphens or underscores, starting with "
                    "a letter or digit and not ending with a dot or space.");
    static const QRegularExpression reserved(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\\..*)?$"),
                                             QRegularExpression::CaseInsensitiveOption);
    if (reserved.match(name).hasMatch())
        return text("That name is reserved on Windows. Choose another.");
    return {};
}

std::optional<ComposerLaunch> prepareComposerLaunch(const ComposerLaunchRequest &request, QString *why)
{
    const auto refuse = [&](const QString &message) -> std::optional<ComposerLaunch> {
        if (why)
            *why = message;
        return std::nullopt;
    };
    if (const auto problem = composerNameProblem(request.name); !problem.isEmpty())
        return refuse(problem);
    QString error;
    if (!ComponentEngineRegistry::validate(request.settings, &error))
        return refuse(error);
    if (request.settings.value(QStringLiteral("mode")) == QStringLiteral("native"))
        return refuse(text("Choose a component arrangement."));
    if (!QFileInfo(request.program).isExecutable() && QFileInfo(request.components).isDir())
        return refuse(text("Choose the Composer application in Component execution first."));
    if (!QFileInfo(request.program).isExecutable() || !QFileInfo(request.components).isDir())
        return refuse(text("Choose the Composer application and the component library folder in "
                           "Component execution first."));
    if (!QFileInfo(request.model).isFile())
        return refuse(text("Save the model first. Composer is given the saved model."));
    for (const auto &folder : request.installed)
        if (!QDir::isAbsolutePath(folder) || !QFileInfo(folder).isDir())
            return refuse(text("An installed component's folder is missing: %1").arg(folder));

    ComponentRunRequest run;
    run.model = request.model;
    run.settings = request.settings;
    run.surface = request.settings.value(QStringLiteral("mode")) != QStringLiteral("complete");
    run.directory = QFileInfo(request.model).absoluteDir().filePath(QStringLiteral("compositions/") + request.name);
    if (QFileInfo::exists(run.directory))
        return refuse(text("A composition named %1 is already there. Choose another name.").arg(request.name));

    auto graph = run.composition();
    if (!request.fromModel) {
        graph.insert(QStringLiteral("components"), QJsonArray{});
        graph.insert(QStringLiteral("connections"), QJsonArray{});
    }
    const auto bytes = QJsonDocument(graph).toJson();
    if (!QDir().mkpath(run.directory))
        return refuse(text("The folder %1 cannot be made.").arg(run.directory));
    QSaveFile document(run.document());
    if (!document.open(QIODevice::WriteOnly) || document.write(bytes) != bytes.size() || !document.commit()) {
        QDir(run.directory).rmdir(QStringLiteral("."));
        return refuse(text("The composition cannot be written: %1").arg(document.errorString()));
    }

    ComposerLaunch launch;
    launch.program = request.program;
    launch.document = run.document();
    launch.arguments = {launch.document, QStringLiteral("--components"), request.components};
    for (const auto &folder : request.installed)
        launch.arguments << QStringLiteral("--components") << folder;
    return launch;
}
} // namespace openswmmvis::simulation
