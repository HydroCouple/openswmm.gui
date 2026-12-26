/**
 * @file      scenariolistmodel.h
 * @brief     A project's scenarios as cards: head, latest run and uncommitted changes.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Rows follow the lane order of RevisionGraphModel, so a card's lane colour matches its line in
 * the graph. A scenario's latest run is the newest run of a revision on its own lane.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SCENARIOLISTMODEL_H
#define SCENARIOLISTMODEL_H

#include "history/scenariohistory.h"

#include <QAbstractListModel>

namespace openswmmvis::history
{

class ScenarioListModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        CurrentRole,        ///< bool: the working copy is on this scenario.
        LaneRole,           ///< int
        HeadRevisionRole,   ///< Revision ID of the head.
        HeadLabelRole,      ///< "R5"
        DetailRole,         ///< "Head R5 · 5 uncommitted changes"
        LatestRunIdRole,    ///< Empty when no revision of the lane was run.
        LatestRunLabelRole, ///< "Run C"
        DescriptionRole,
        FollowsRole, ///< The scenario it follows; empty for none.
        BehindRole,  ///< bool: it is not built on the head of the scenario it follows.
    };

    explicit ScenarioListModel(QObject *parent = nullptr);

    void setState(const State &state);
    const State &state() const { return mState; }
    /// Row of a scenario, or -1.
    int rowOf(const QString &name) const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

private:
    struct Row {
        ScenarioRef ref;
        int lane = 0;
        bool behind = false;
        QString latestRun;
    };

    State mState;
    QVector<Row> mRows;
};

} // namespace openswmmvis::history

#endif // SCENARIOLISTMODEL_H
