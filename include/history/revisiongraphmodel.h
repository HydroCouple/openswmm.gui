/**
 * @file      revisiongraphmodel.h
 * @brief     A project's revisions as rows of a graph with one lane per scenario.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Row 0 is the working copy when it has uncommitted changes; the revisions follow, newest
 * first. Lanes are laid out once per state: Baseline (or the oldest scenario) takes lane 0, the
 * other scenarios follow in the order they were made, and each lane holds the revisions its
 * scenario's line reaches first-parent that no earlier lane holds. A revision no scenario
 * reaches (parked changes, a milestone off every line) starts a lane of its own.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef REVISIONGRAPHMODEL_H
#define REVISIONGRAPHMODEL_H

#include "history/scenariohistory.h"

#include <QAbstractListModel>
#include <QHash>

namespace openswmmvis::history
{

/// Scenarios in lane order: Baseline first, then by creation time.
QVector<ScenarioRef> scenariosInLaneOrder(const State &state);

/// The lane of every revision of @p state, keyed by revision ID (see the file comment).
QHash<QString, int> revisionLanes(const State &state, int *laneCount = nullptr);

class RevisionGraphModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Role {
        RevisionIdRole = Qt::UserRole + 1, ///< Empty for the working copy.
        LabelRole,                         ///< "R6", or "Working copy".
        TitleRole,                         ///< The message's first line.
        SubtitleRole,                      ///< "Caleb Buahin · Dec 16", "Milestone: … · Dec 12".
        LaneRole,                          ///< int
        ParentRowsRole,                    ///< QList<int>: rows of the parents shown.
        WorkingCopyRole,                   ///< bool
        HeadRole,                          ///< bool: a scenario's head.
        CurrentBaseRole,                   ///< bool: the working copy's base.
        RunIdsRole,                        ///< QStringList
        RunLabelsRole,                     ///< QStringList: "Run A", ...
        MilestonesRole,                    ///< QStringList
        KindRole,                          ///< import, edit, patch, ...
    };

    explicit RevisionGraphModel(QObject *parent = nullptr);

    void setState(const State &state);
    const State &state() const { return mState; }
    int laneCount() const { return mLaneCount; }
    /// Row of a revision, or -1.
    int rowOf(const QString &revisionId) const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    /// "Dec 16", with the year when it is not this year's (local time).
    static QString shortDate(const QDateTime &utc);

private:
    struct Row {
        QString revisionId;
        int lane = 0;
        QList<int> parentRows;
    };

    State mState;
    QVector<Row> mRows;
    int mLaneCount = 0;
};

} // namespace openswmmvis::history

#endif // REVISIONGRAPHMODEL_H
