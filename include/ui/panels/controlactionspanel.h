/**
 * @file      controlactionspanel.h
 * @brief     The Control actions tab (screens 21 and 22c, G23): what a run's controls did.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A view of a ControlActionsModel: the run's rule changes in a banner, filters and counts, and the
 * actions as a table. Picking a row asks for its link and time to be shown on the map.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CONTROLACTIONSPANEL_H
#define CONTROLACTIONSPANEL_H

#include <QDateTime>
#include <QWidget>

class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QTableView;
class QToolButton;

namespace openswmmvis::history
{
class ControlActionsModel;
}

namespace openswmmvis::ui
{

class ControlActionsPanel : public QWidget
{
    Q_OBJECT

public:
    /// @p model is borrowed and outlives the panel.
    explicit ControlActionsPanel(history::ControlActionsModel *model, QWidget *parent = nullptr);

    /// Say @p text instead of the table: no run, or why its record could not be read. Empty goes
    /// back to the model's own words.
    void setMessage(const QString &text);

    /// Write the rows shown to @p path as CSV; false with @p error when it cannot be written.
    static bool exportTo(const history::ControlActionsModel &model, const QString &path,
                         QString *error = nullptr);

signals:
    /// A row was picked: @p change is "0 → 1".
    void actionPicked(const QString &link, const QDateTime &at, const QString &change);

private:
    void fillFilters();
    void onReset();
    void pick(int row);
    void showRuleChanges();
    void exportCsv();
    void applyTheme();

    history::ControlActionsModel *mModel = nullptr;
    QString mMessage;
    QLabel *mHeading = nullptr;
    QToolButton *mExport = nullptr;
    QFrame *mBanner = nullptr;
    QLabel *mBannerGlyph = nullptr;
    QLabel *mBannerTitle = nullptr;
    QLabel *mBannerText = nullptr;
    QToolButton *mBannerShow = nullptr;
    QComboBox *mLink = nullptr;
    QComboBox *mSource = nullptr;
    QComboBox *mRule = nullptr;
    QLineEdit *mSearch = nullptr;
    QLabel *mCount = nullptr;
    QLabel *mSources = nullptr;
    QTableView *mView = nullptr;
    QLabel *mEmpty = nullptr;
    QLabel *mNote = nullptr;
    QString mLastDir;
};

} // namespace openswmmvis::ui

#endif // CONTROLACTIONSPANEL_H
