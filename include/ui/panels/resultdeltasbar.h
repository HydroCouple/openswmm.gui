/**
 * @file      resultdeltasbar.h
 * @brief     The result deltas bar above the map (G11): which run, against which, showing what.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Styled like the compare bar of screen 01. It owns the ResultDeltaModel and its map overlay:
 * the run shown defaults to the newest run of the working copy's line and the baseline to the
 * run ScenarioService::baselineFor() names; either can be changed here. Values are read from the
 * project through the service, on its worker.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef RESULTDELTASBAR_H
#define RESULTDELTASBAR_H

#include <QPointer>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <memory>

class QComboBox;
class QToolButton;
class ResultDeltasOverlay;

namespace openswmmvis::history
{
class ResultDeltaModel;
class ScenarioService;
} // namespace openswmmvis::history

namespace openswmmvis::ui
{

class ResultDeltasBar : public QWidget
{
    Q_OBJECT

public:
    explicit ResultDeltasBar(QWidget *parent = nullptr);
    ~ResultDeltasBar() override;

    void setService(history::ScenarioService *service);
    /// The IDs of the working copy's nodes or links ("node", "link"), whose values are read.
    void setObjectIds(std::function<QStringList(const QString &kind)> ids);
    /// The model's flow units (0 CFS ... 5 MLD), for the display units.
    void setFlowUnits(std::function<int()> flowUnits);

    history::ResultDeltaModel *model() const { return mModel; }
    ResultDeltasOverlay *overlay() const { return mOverlay.get(); }
    QComboBox *comparedCombo() const { return mCompared; }
    QComboBox *baselineCombo() const { return mBaseline; }
    QComboBox *quantityCombo() const { return mQuantity; }
    QToolButton *closeButton() const { return mClose; }

    /// Show the newest run against its baseline again, and read the values.
    void showLatest();

signals:
    /// The overlay has something new to draw: repaint the map.
    void overlayChanged();
    void closeRequested();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void onStateChanged();
    void fillBaselines(const QString &select);
    void load();
    void applyTheme();

    QPointer<history::ScenarioService> mService;
    history::ResultDeltaModel *mModel = nullptr;
    std::unique_ptr<ResultDeltasOverlay> mOverlay;
    std::function<QStringList(const QString &)> mIds;
    std::function<int()> mFlowUnits;
    QComboBox *mCompared = nullptr;
    QComboBox *mBaseline = nullptr;
    QComboBox *mQuantity = nullptr;
    QToolButton *mClose = nullptr;
    bool mFilling = false; ///< Combos are being refilled: their signals are not the user's.
    int mRequest = 0;      ///< The newest read; older answers are dropped.
    QString mLatest;       ///< The newest run when the runs were last listed.
    bool mStale = false;   ///< A read was skipped while hidden.
};

} // namespace openswmmvis::ui

#endif // RESULTDELTASBAR_H
