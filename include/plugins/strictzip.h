/**
 * @file strictzip.h
 * @brief A ZIP reader for archives that are not trusted, such as a downloaded plugin.
 * @details It reads plain ZIP archives only: files and folders, stored or deflated, with
 * names that are safe on every desktop file system. Anything else is refused as a whole, with
 * one sentence for the user: links and special files, encrypted or oddly packed entries,
 * ZIP64 and multi-disk archives, names that are absolute, leave the folder or collide,
 * records that contradict each other, and archives that unpack to more than their limits.
 * It never writes outside the folder it is given and never runs anything.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QList>
#include <QString>
#include <optional>

namespace openswmmvis
{
/// What an archive may hold before it is refused.
struct StrictZipLimits {
    qint64 maxTotalBytes = qint64(512) << 20; ///< Sum of the unpacked sizes.
    qint64 maxEntryBytes = qint64(256) << 20; ///< One unpacked file.
    int maxEntries = 2000;                    ///< Files and folders together.
    int maxPathLength = 240;                  ///< Characters in one entry's path.
    int maxDepth = 16;                        ///< Folders deep.
    /// Unpacked/packed size above which a file over 1 MiB is refused.
    int maxRatio = 200;
};

/// One file or folder of an archive. `path` uses '/' and never starts or ends with one.
struct StrictZipEntry {
    QString path;
    qint64 size = 0;         ///< Unpacked bytes; 0 for a folder.
    bool directory = false;
    bool executable = false; ///< The archive marks it executable (Unix mode bit).
};

class StrictZip
{
public:
    /// The entries of an archive, read from its directory without unpacking. Nothing is written.
    /// Returns nothing, and says why in `why`, for anything this reader refuses.
    static std::optional<QList<StrictZipEntry>> list(const QString &archive,
                                                     const StrictZipLimits &limits,
                                                     QString *why = nullptr);
    /// Unpack into `directory`, which must exist and be empty. On any failure everything this
    /// call wrote is removed again, false is returned and `why` says why. Never runs anything.
    static bool extract(const QString &archive, const QString &directory,
                        const StrictZipLimits &limits, QList<StrictZipEntry> *entries = nullptr,
                        QString *why = nullptr);
};
} // namespace openswmmvis
