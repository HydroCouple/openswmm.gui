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
 * and the counts' exports alike, since all of them read the one model. Overlay / Side by side /
 * Swipe (G15) chooses how the compare is shown; side by side shows the working copy beside the
 * base revision, which the window draws on a second map, and links them when "Link pan, zoom and
 * selection" is checked. Swipe shows the two maps as one picture, split by a divider (screen
 * 15b), and always links them.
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
    QToolButton *overlayButton() const { return mOverlayView; }
    QToolButton *sideBySideButton() const { return mSideBySideView; }
    QToolButton *swipeButton() const { return mSwipeView; }
    QCheckBox *linkCheck() const { return mLink; }
    /// The working copy beside the base revision, on two maps (G15).
    bool isSideBySide() const;
    /// The working copy and the base revision as one picture, split by a divider (screen 15b).
    bool isSwipe() const;
    /// Side by side or Swipe: the base revision on a map of its own.
    bool isTwoMaps() const { return isSideBySide() || isSwipe(); }

signals:
    /// The overlay has something new to draw: repaint the map.
    void overlayChanged();
    void closeRequested();
    /// Overlay, Side by side or Swipe was chosen.
    void viewChanged();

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
    void onViewChanged();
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
    QWidget *mViews = nullptr; ///< Overlay | Side by side | Swipe, one segmented control.
    QToolButton *mOverlayView = nullptr;
    QToolButton *mSideBySideView = nullptr;
    QToolButton *mSwipeView = nullptr;
    QCheckBox *mLink = nullptr;   ///< In the ghost check's place, on two maps.
    bool mLinkBeforeSwipe = true; ///< The link check as the user left it, while Swipe holds it.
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
