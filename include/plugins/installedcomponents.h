/**
 * @file installedcomponents.h
 * @brief What components installed from the HydroCouple Registry hand to the programs that
 *        load them: the OpenSWMM engine SWMMVis hosts, and HydroCouple Composer.
 */
#pragma once

#include <QString>
#include <QStringList>

namespace openswmmvis
{
class ComponentStore;

/// The folders of installed libraries, by the loader they are for. Only the version of each
/// component that is in use is named, and only while its folder still holds exactly the files
/// of its receipt: a loader that is given a folder may load every library it finds there.
struct InstalledComponents {
    QStringList componentFolders; ///< Model components, adapters and workflows.
    QStringList backendFolders;   ///< Compute backends.
    QStringList ioPluginFolders;  ///< Engine file-format (I/O) plugins.
    QStringList withheld;         ///< One sentence per version that is not handed over, and why.

    static InstalledComponents read(const ComponentStore &store);

    /// `existing` followed by the backend folders, once each, as the engine reads
    /// `OPENSWMM_GPU_PLUGIN_PATH`. The engine's own folder is searched after all of them.
    QString backendSearchPath(const QString &existing) const;

    /// `existing` followed by the file-format plugin folders, once each, as the engine reads
    /// `OPENSWMM_PLUGIN_PATH`. The engine's own folder is searched before all of them.
    QString ioPluginSearchPath(const QString &existing) const;
};
} // namespace openswmmvis
