/**
 * @file      changedetailspanel.h
 * @brief     The Change details tab (screen 01, G8): the selected object's changes, why they were
 *            made, its history, Zoom to and Revert this change.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Follows the ChangeSetModel's selected object, which the map, the Changes table and the
 * Scenarios dock all set.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CHANGEDETAILSPANEL_H
#define CHANGEDETAILSPANEL_H

#include <QPointer>
#include <QRectF>
#include <QWidget>

class QLabel;
class QPushButton;
class QStackedWidget;
class QTableWidget;

namespace openswmmvis::history
{
class ScenarioService;
}

namespace openswmmvis::ui
{

class ChangeDetailsPanel : public QWidget
{
    Q_OBJECT

public:
    explicit ChangeDetailsPanel(QWidget *parent = nullptr);

    /// Show the selection of @p service's changes, or nothing for nullptr.
    void setService(history::ScenarioService *service);

    QLabel *titleLabel() const { return mTitle; }
    QLabel *kindLabel() const { return mKind; }
    QLabel *chipLabel() const { return mChip; }
    QTableWidget *fieldTable() const { return mFields; }
    QLabel *reasonLabel() const { return mReason; }
    QLabel *reasonByLabel() const { return mReasonBy; }
    QLabel *historyLabel() const { return mHistory; }
    QPushButton *zoomButton() const { return mZoom; }
    QPushButton *revertButton() const { return mRevert; }

signals:
    /// Zoom the map to @p extent, in the model's coordinates.
    void zoomRequested(const QRectF &extent);
    /// Put the object back as the working copy's base has it.
    void revertRequested(const QString &kind, const QString &id);

private:
    void refresh();
    void showHistory(const QVector<QPair<QString, QString>> &entries);
    void applyTheme();

    QPointer<history::ScenarioService> mService;
    QStackedWidget *mPages = nullptr;
    QLabel *mEmpty = nullptr;
    QLabel *mTitle = nullptr;
    QLabel *mKind = nullptr;
    QLabel *mChip = nullptr;
    QTableWidget *mFields = nullptr;
    QLabel *mReasonCaption = nullptr;
    QLabel *mReason = nullptr;
    QLabel *mReasonBy = nullptr;
    QLabel *mHistoryCaption = nullptr;
    QLabel *mHistory = nullptr;
    QPushButton *mZoom = nullptr;
    QPushButton *mRevert = nullptr;
    QString mObjectKind;
    QString mObjectId;
    QRectF mExtent;
    bool mHasExtent = false;
    QString mHistoryKey; ///< Object, base and kind the history shown or being read is for.
    int mChipKind = -1;
    int mHistoryRequest = 0; ///< Answers to older requests are dropped.
};

} // namespace openswmmvis::ui

#endif // CHANGEDETAILSPANEL_H
