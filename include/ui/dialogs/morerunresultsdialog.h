/**
 * @file      morerunresultsdialog.h
 * @brief     Scenario Manager > More results to keep...: the optional result groups of a run.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef MORERUNRESULTSDIALOG_H
#define MORERUNRESULTSDIALOG_H

#include "simulation/runresultgroups.h"

#include <QDialog>
#include <QStringList>

class QCheckBox;
class QLabel;
class QPushButton;

namespace openswmmvis::ui
{

class MoreRunResultsDialog : public QDialog
{
    Q_OBJECT

public:
    /// @param groups The model's groups; one it has no objects for cannot be ticked.
    /// @param steps Report steps of a run, for the sizes; 0 leaves them out.
    /// @param chosen Families ticked at first.
    MoreRunResultsDialog(const QVector<simulation::RunResultGroup> &groups, qint64 steps,
                         const QStringList &chosen, QWidget *parent = nullptr);

    /// The ticked families, in the order of the groups. A family chosen before that the model has
    /// no objects for now stays chosen.
    QStringList chosen() const;

private:
    void refresh();
    void applyTheme();

    QVector<simulation::RunResultGroup> mGroups;
    qint64 mSteps = 0;
    QVector<QCheckBox *> mBoxes;
    QLabel *mTotal = nullptr;
    QPushButton *mOk = nullptr;
};

} // namespace openswmmvis::ui

#endif // MORERUNRESULTSDIALOG_H
