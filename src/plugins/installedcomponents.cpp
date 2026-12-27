#include "plugins/installedcomponents.h"

#include "plugins/componentstore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibrary>

namespace openswmmvis
{
namespace
{
bool hasAny(const QStringList &kinds, std::initializer_list<const char *> wanted)
{
    for (const char *kind : wanted)
        if (kinds.contains(QLatin1String(kind)))
            return true;
    return false;
}

/// `existing`, a search path as the platform writes one, followed by each of `added` it lacks.
QString searchPath(const QString &existing, const QStringList &added)
{
    auto folders = existing.split(QDir::listSeparator(), Qt::SkipEmptyParts);
    for (const auto &folder : added)
        if (const auto native = QDir::toNativeSeparators(folder); !folders.contains(native))
            folders << native;
    return folders.join(QDir::listSeparator());
}
} // namespace

InstalledComponents InstalledComponents::read(const ComponentStore &store)
{
    InstalledComponents found;
    for (const auto &receipt : store.active()) {
        const bool component = hasAny(receipt.kinds, {"model-component", "adapter", "workflow"});
        const bool backend = hasAny(receipt.kinds, {"compute-backend"});
        const bool ioPlugin = hasAny(receipt.kinds, {"engine-io"});
        if (!component && !backend && !ioPlugin)
            continue;
        if (const auto changed = ComponentStore::changedSinceInstall(receipt); !changed.isEmpty()) {
            found.withheld << QCoreApplication::translate(
                                  "InstalledComponents",
                                  "%1 %2 is not handed to the engine or to Composer. %3")
                                  .arg(receipt.id, receipt.version, changed);
            continue;
        }
        for (const auto &file : receipt.files) {
            if (!QLibrary::isLibrary(file.path))
                continue;
            const auto folder = QFileInfo(QDir(receipt.folder).filePath(file.path)).absolutePath();
            if (component && !found.componentFolders.contains(folder))
                found.componentFolders << folder;
            if (backend && !found.backendFolders.contains(folder))
                found.backendFolders << folder;
            if (ioPlugin && !found.ioPluginFolders.contains(folder))
                found.ioPluginFolders << folder;
        }
    }
    return found;
}

QString InstalledComponents::backendSearchPath(const QString &existing) const
{
    return searchPath(existing, backendFolders);
}

QString InstalledComponents::ioPluginSearchPath(const QString &existing) const
{
    return searchPath(existing, ioPluginFolders);
}
} // namespace openswmmvis
