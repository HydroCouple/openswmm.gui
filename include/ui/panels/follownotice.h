/**
 * @file      follownotice.h
 * @brief     The Follow Baseline notice over the map (G20, screen 19): who moved and who stayed.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Shown after a revision of a followed scenario. It lists the scenarios that moved onto it and
 * the ones that stayed, with the reason, and offers Review… for those with conflicts and Undo
 * update for those that moved. It stays until it is closed.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef FOLLOWNOTICE_H
#define FOLLOWNOTICE_H

#include <QFrame>
#include <QHash>
#include <QStringList>

class QGridLayout;
class QLabel;
class QPushButton;
class QToolButton;

namespace openswmmvis::history
{
class UpdatePlanModel;
}

namespace openswmmvis::ui
{

class FollowNotice : public QFrame
{
    Q_OBJECT

public:
    explicit FollowNotice(QWidget *parent = nullptr);

    /// @p plan holds the follow's report, its source and the state after it; @p previousHeads
    /// the scenarios' heads before it, by name.
    void setFollow(const history::UpdatePlanModel &plan,
                   const QHash<QString, QString> &previousHeads);

    /// The followed scenario, the batch that Undo update moves back and what moved and stayed.
    QString source() const { return mSource; }
    QString batch() const { return mBatch; }
    QStringList moved() const { return mMoved; }
    QStringList conflicts() const { return mConflicts; }

signals:
    void reviewRequested(const QStringList &scenarios, const QString &source);
    void undoRequested(const QString &batch, const QStringList &moved);

private:
    /// One row of the list: @p scenario and what it did.
    struct Line {
        QString scenario;
        QString text;
        bool moved = false;
    };
    void showLines();
    void applyTheme();

    QString mSource;
    QString mBatch;
    QStringList mMoved;
    QStringList mConflicts;
    QVector<Line> mLines;
    QLabel *mTitle = nullptr;
    QToolButton *mClose = nullptr;
    QGridLayout *mRows = nullptr;
    QPushButton *mReview = nullptr;
    QPushButton *mUndo = nullptr;
    QLabel *mUndoText = nullptr;
};

} // namespace openswmmvis::ui

#endif // FOLLOWNOTICE_H
