/**
 * @file      scenariocomparebar.h
 * @brief     The bar above the map (screen 01, G6): what the change overlay compares, the change
 *            kinds' chips with their counts, and the ghost of the base revision.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Owns the project window's ScenarioChangesOverlay. The window binds the overlay to its map
 * (MapCanvas::addOverlay) and repaints the map on overlayChanged(); the bar keeps the overlay in
 * step with the service's ChangeSetModel. A chip hides its kind in the overlay, the Changes table
 * and the counts' exports alike, since all of them read the one model.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SCENARIOCOMPAREBAR_H
#define SCENARIOCOMPAREBAR_H

#include "history/changesetmodel.h"

#include <QPointer>
#include <QWidget>

#include <array>
#include <memory>

class QCheckBox;
class QComboBox;
class QFrame;
class QHBoxLayout;
class QLabel;
class QToolButton;
class ScenarioChangesOverlay;

namespace openswmmvis::history
{
class ScenarioService;
}

namespace openswmmvis::ui
{

class ScenarioCompareBar : public QWidget
{
    Q_OBJECT

public:
    explicit ScenarioCompareBar(QWidget *parent = nullptr);
    ~ScenarioCompareBar() override;

    void setService(history::ScenarioService *service);
    history::ScenarioService *service() const { return mService; }
    ScenarioChangesOverlay *overlay() const { return mOverlay.get(); }

    QComboBox *targetCombo() const { return mTarget; }
    QComboBox *baseCombo() const { return mBase; }
    QToolButton *chip(history::ChangeKind kind) const { return mChips[std::size_t(kind)]; }
    QCheckBox *ghostCheck() const { return mGhost; }
    QToolButton *closeButton() const { return mClose; }

signals:
    /// The overlay has something new to draw: repaint the map.
    void overlayChanged();
    void closeRequested();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void onStateChanged();
    void onCompareChanged();
    void onComboChanged();
    void updateChips();
    void applyTheme();
    /// As the design's bar wraps (flex-wrap): the ghost check, then the chips with it, take a
    /// second row when the first has no room for them; the bar takes the height of its rows.
    void placeWrapped();

    QPointer<history::ScenarioService> mService;
    std::unique_ptr<ScenarioChangesOverlay> mOverlay;
    QComboBox *mTarget = nullptr;
    QComboBox *mBase = nullptr;
    std::array<QToolButton *, history::kChangeKindCount> mChips{};
    QCheckBox *mGhost = nullptr;
    QToolButton *mClose = nullptr;
    QLabel *mShowing = nullptr;
    QLabel *mAgainst = nullptr;
    QFrame *mRule = nullptr;       ///< Between the combos and the chips, on the first row.
    QHBoxLayout *mRow = nullptr;   ///< The first row: the combos, the close button.
    QWidget *mSecondRow = nullptr; ///< The chips and the ghost check when they wrap.
    int mWrap = -1;                ///< 0: one row; 1: the ghost check wraps; 2: the chips too.
    bool mFilling = false;         ///< Combos are being refilled: their signals are not the user's.
};

} // namespace openswmmvis::ui

#endif // SCENARIOCOMPAREBAR_H
