/**
 * @file      milestonedialog.h
 * @brief     History › Milestone…: name a revision (a small dialog in the style of screen 02).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef MILESTONEDIALOG_H
#define MILESTONEDIALOG_H

#include <QDialog>
#include <QStringList>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

namespace openswmmvis::ui
{

class MilestoneDialog : public QDialog
{
    Q_OBJECT

public:
    explicit MilestoneDialog(QWidget *parent = nullptr);

    /// Add a revision the milestone can name: "R5 · Ponding area at J8".
    void addRevision(const QString &id, const QString &label);
    /// Preselect the revision with @p id.
    void setCurrentRevision(const QString &id);
    /// Names scenarios and milestones already use; a milestone cannot take one.
    void setTakenNames(const QStringList &names);

    QString name() const;
    QString revisionId() const;
    QString note() const;
    QPushButton *createButton() const { return mCreate; }

private:
    void validate();

    QStringList mTaken;
    QLineEdit *mName = nullptr;
    QLabel *mNameProblem = nullptr;
    QComboBox *mRevision = nullptr;
    QPlainTextEdit *mNote = nullptr;
    QPushButton *mCreate = nullptr;
};

} // namespace openswmmvis::ui

#endif // MILESTONEDIALOG_H
