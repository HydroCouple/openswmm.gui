/**
 * @file      exportprojectmodel.cpp
 * @brief     What File › Export project… writes (screen 23, G27).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/exportprojectmodel.h"

#include "history/cleanupmodel.h"

#include <QDir>
#include <QFileInfo>
#include <QStorageInfo>

namespace openswmmvis::history
{

ExportProjectModel::ExportProjectModel(QObject *parent) : QAbstractTableModel(parent) {}

void ExportProjectModel::setSource(const QString &projectPath, const ExportReport &report,
                                   const QVector<OutsideFile> &outside)
{
    beginResetModel();
    mProject = projectPath;
    mReport = report;
    mOutside.clear();
    for (const ExportFile &f : report.files)
        if (!f.stored)
            mOutside.push_back({QFileInfo(projectPath).dir().filePath(f.name),
                                tr("Input file, missing when the model was saved"), -1});
    mOutside += outside;
    endResetModel();
    const QFileInfo project(projectPath);
    setPath(project.dir().filePath(project.completeBaseName() + QStringLiteral("_export.") +
                                   project.suffix()));
}

void ExportProjectModel::setDiskFree(qint64 bytes)
{
    mDiskFree = bytes;
    emit changed();
}

int ExportProjectModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mOutside.size());
}

int ExportProjectModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(ColumnCount);
}

QVariant ExportProjectModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= mOutside.size())
        return {};
    const OutsideFile &f = mOutside[index.row()];
    if (role == Qt::ToolTipRole)
        return QDir::toNativeSeparators(f.path);
    if (role == Qt::TextAlignmentRole && index.column() == Size)
        return int(Qt::AlignRight | Qt::AlignVCenter);
    if (role != Qt::DisplayRole)
        return {};
    switch (index.column()) {
    case Name:
        return QFileInfo(f.path).fileName();
    case What:
        return f.what;
    case Size:
        return f.bytes < 0 ? QString() : CleanUpModel::sizeText(f.bytes);
    }
    return {};
}

QVariant ExportProjectModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return QAbstractTableModel::headerData(section, orientation, role);
    switch (section) {
    case Name:
        return tr("File");
    case What:
        return tr("Used as");
    case Size:
        return tr("Size");
    }
    return {};
}

QString ExportProjectModel::listText() const
{
    QStringList lines;
    for (const OutsideFile &f : mOutside)
        lines << QStringLiteral("%1\t%2").arg(QDir::toNativeSeparators(f.path), f.what);
    return lines.join(QLatin1Char('\n'));
}

QStringList ExportProjectModel::storedFiles() const
{
    QStringList names;
    for (const ExportFile &f : mReport.files)
        if (f.stored)
            names << f.name;
    return names;
}

void ExportProjectModel::setPath(const QString &path)
{
    QString p = path.trimmed();
    if (!p.isEmpty() && !p.endsWith(QLatin1String(".gpkg"), Qt::CaseInsensitive) &&
        !p.endsWith(QLatin1String(".h5")))
        p += QStringLiteral(".gpkg");
    mPath = p;
    const QStorageInfo disk(QFileInfo(p).path());
    mDiskFree = !p.isEmpty() && disk.isValid() ? disk.bytesAvailable() : -1;
    emit changed();
}

void ExportProjectModel::setWithHistory(bool on)
{
    mHistory = on;
    emit changed();
}

ExportRuns ExportProjectModel::runs() const
{
    return mHistory ? mRuns : ExportRuns::None;
}

void ExportProjectModel::setRuns(ExportRuns runs)
{
    mRuns = runs;
    emit changed();
}

qint64 ExportProjectModel::resultFileBytes() const
{
    switch (runs()) {
    case ExportRuns::All:
        return mReport.resultFileBytes;
    case ExportRuns::Newest:
        return mReport.newestResultFileBytes;
    case ExportRuns::None:
        break;
    }
    return 0;
}

void ExportProjectModel::setWithResultFiles(bool on)
{
    mResultFiles = on;
    emit changed();
}

qint64 ExportProjectModel::bytes() const
{
    qint64 total = mReport.modelBytes;
    if (mHistory)
        total += mReport.historyBytes;
    if (runs() == ExportRuns::All)
        total += mReport.runBytes;
    else if (runs() == ExportRuns::Newest)
        total += mReport.newestRunBytes;
    if (!mResultFiles)
        total -= resultFileBytes();
    return total;
}

QString ExportProjectModel::problem() const
{
    if (mPath.isEmpty())
        return tr("Choose where to save the export.");
    const QFileInfo out(mPath);
    if (out.isRelative() || !out.dir().exists())
        return tr("There is no folder %1.").arg(QDir::toNativeSeparators(out.path()));
    if (out.isDir())
        return tr("%1 is a folder.").arg(QDir::toNativeSeparators(mPath));
    if (out == QFileInfo(mProject))
        return tr("This is the project itself: choose another name.");
    // The whole project file is copied first; what is left out goes from that copy. Of the HDF5
    // files beside it, only those that go are copied.
    const qint64 whole =
        mReport.modelBytes + mReport.historyBytes + mReport.runBytes - mReport.resultFileBytes;
    const qint64 files = mResultFiles ? resultFileBytes() : 0;
    const qint64 needed = (bytes() - files < whole ? 2 * whole : whole) + files;
    if (mDiskFree >= 0 && mDiskFree < needed)
        return tr("Exporting needs up to %1 of free disk space there; %2 is free.")
            .arg(CleanUpModel::sizeText(needed), CleanUpModel::sizeText(mDiskFree));
    return {};
}

} // namespace openswmmvis::history
