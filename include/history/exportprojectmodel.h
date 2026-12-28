/**
 * @file      exportprojectmodel.h
 * @brief     What File › Export project… writes (screen 23, G27): the parts, their sizes, and
 *            the files that cannot go into it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A table of the files the exported project does not hold: what the caller knows the map links to,
 * and the input files the model names but the project has no copy of.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef EXPORTPROJECTMODEL_H
#define EXPORTPROJECTMODEL_H

#include "history/scenariohistory.h"

#include <QAbstractTableModel>
#include <QStringList>

namespace openswmmvis::history
{

/// A file an exported project does not hold.
struct OutsideFile {
    QString path;
    QString what;      ///< "Raster layer".
    qint64 bytes = -1; ///< Negative when it does not exist.
};

class ExportProjectModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { Name, What, Size, ColumnCount };

    explicit ExportProjectModel(QObject *parent = nullptr);

    /// @p projectPath is suggested with "_export" after its name as the destination.
    void setSource(const QString &projectPath, const ExportReport &report,
                   const QVector<OutsideFile> &outside);
    /// Free space where the export goes, in bytes; negative when unknown.
    void setDiskFree(qint64 bytes);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    /// The files as text, one per line with its location, to send along.
    QString listText() const;

    const ExportReport &report() const { return mReport; }
    QString projectPath() const { return mProject; }
    /// The names of the input files inside.
    QStringList storedFiles() const;
    bool hasHistory() const { return mReport.revisions > 0; }

    QString path() const { return mPath; }
    /// Where the export goes; ".gpkg" is added when it ends in neither that nor ".h5". The free space there is
    /// read again.
    void setPath(const QString &path);
    bool withHistory() const { return mHistory; }
    void setWithHistory(bool on);
    /// The runs that go: none without the history of a project that has one.
    ExportRuns runs() const;
    void setRuns(ExportRuns runs);
    /// The size of the HDF5 files of the runs that go; 0 when none has any.
    qint64 resultFileBytes() const;
    /// Whether those files are copied too.
    bool withResultFiles() const { return mResultFiles; }
    void setWithResultFiles(bool on);
    ExportOptions options() const { return {mHistory, runs(), mResultFiles}; }

    qint64 bytes() const; ///< About the exported file's size.
    qint64 diskFree() const { return mDiskFree; }
    /// Why nothing can be exported there; empty when it can.
    QString problem() const;

signals:
    void changed();

private:
    QString mProject;
    ExportReport mReport;
    QVector<OutsideFile> mOutside;
    QString mPath;
    qint64 mDiskFree = -1;
    bool mHistory = true;
    ExportRuns mRuns = ExportRuns::All;
    bool mResultFiles = true;
};

} // namespace openswmmvis::history

#endif // EXPORTPROJECTMODEL_H
