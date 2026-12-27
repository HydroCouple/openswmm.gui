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
} // namespace

InstalledComponents InstalledComponents::read(const ComponentStore &store)
{
    InstalledComponents found;
    for (const auto &receipt : store.active()) {
        const bool component = hasAny(receipt.kinds, {"model-component", "adapter", "workflow"});
        const bool backend = hasAny(receipt.kinds, {"compute-backend"});
        if (!component && !backend)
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
        }
    }
    return found;
}

QString InstalledComponents::backendSearchPath(const QString &existing) const
{
    auto folders = existing.split(QDir::listSeparator(), Qt::SkipEmptyParts);
    for (const auto &folder : backendFolders)
        if (const auto native = QDir::toNativeSeparators(folder); !folders.contains(native))
            folders << native;
    return folders.join(QDir::listSeparator());
}
} // namespace openswmmvis
