/**
 * @file      exportseriesmodel.h
 * @brief     The patches Export patch's "One patch per revision" would write (screen 17, G17).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * One row per revision on To's first-parent line after From, oldest first, as the engine's
 * swmm_scn_patch_create_series writes them: each a numbered file named from its revision's
 * message. The number of objects each revision changed comes later (setObjectCount); a revision
 * that changed none is skipped by the engine, gets no number and no file, and the files after it
 * keep counting from the last one written.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef EXPORTSERIESMODEL_H
#define EXPORTSERIESMODEL_H

#include "history/scenariohistory.h"

#include <QAbstractTableModel>
#include <QHash>

namespace openswmmvis::history
{

class ExportSeriesModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { NumberColumn, RevisionColumn, FileColumn, ColumnCount };
    enum Role {
        RevisionIdRole = Qt::UserRole + 1,
        LabelRole,   ///< "R4"
        MessageRole, ///< The first line of the revision's message.
        DetailRole,  ///< "Ada Modeler · Dec 15 · 2 objects"
        SkippedRole, ///< bool: the revision changed nothing and gets no file.
    };

    explicit ExportSeriesModel(QObject *parent = nullptr);

    /// The project's history; clears the range.
    void setState(const State &state);
    /// The revisions after @p fromRevision up to @p toRevision on its first-parent line.
    void setRange(const QString &fromRevision, const QString &toRevision);
    /// Why there is no series: From is not on To's line, or is To; empty when there is one.
    QString problem() const { return mProblem; }
    /// The number of objects @p revisionId changed against its first parent.
    void setObjectCount(const QString &revisionId, int objects);

    /// The rows' revisions, oldest first.
    QStringList revisionIds() const;
    /// The first parent of @p revisionId; empty for the first revision.
    QString parentOf(const QString &revisionId) const;
    /// "R4", as the History panel names a revision.
    QString label(const QString &revisionId) const { return mState.revisionLabel(revisionId); }
    /// Files the export would write: the revisions not skipped.
    int patchCount() const;
    /// Objects changed across the range, counting what is known so far.
    int objectCount() const;

    /// The engine's file name for patch @p number titled @p title: "0003-relief-storage.swmmpatch".
    static QString fileName(int number, const QString &title);
    /// The engine's name part made from a title (ScenarioSeries.cpp slugOf): ASCII letters and
    /// digits in lower case joined by '-', at most 48, "revision" when none is left.
    static QString slug(const QString &title);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

private:
    struct Row {
        Revision revision;
        int objects = -1; ///< -1 until known.
        int number = 0;   ///< 0 for a skipped revision.
    };
    void renumber();

    State mState;
    QVector<Row> mRows;
    QString mProblem;
};

} // namespace openswmmvis::history

#endif // EXPORTSERIESMODEL_H
