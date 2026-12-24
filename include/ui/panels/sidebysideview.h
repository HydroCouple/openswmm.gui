/**
 * @file      sidebysideview.h
 * @brief     The working copy beside a revision, on two maps (G15, screen 15a).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The project window's map keeps its place and its tools, and shows the working copy. The
 * revision is drawn on a second, read-only map: a pane over the window map's right half, as the
 * 3D view lies over the map. Its model is the revision exported to an .inp file and opened in an
 * engine handle of its own. Each map draws its own side's changes (ScenarioChangesOverlay::Side).
 * A header names each side, and a strip along the bottom shows the selected object's values on
 * both sides. Linked, the maps pan, zoom and select together, and each mirrors the other's
 * cursor.
 *
 * Swipe (screen 15b) uses the same two maps as one picture: the right map lies from a divider
 * the user drags to the right edge, and shows the part of the left map's extent under it. Badges
 * in the top corners name the sides; there is no strip. Both maps lay their decorations out over
 * the whole picture, so the scale bar is where Overlay draws it, whichever map shows there.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SIDEBYSIDEVIEW_H
#define SIDEBYSIDEVIEW_H

#include "map/mapextent.h"

#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>
#include <memory>

class MapCanvas;
class QAbstractSlider;
class QLabel;
class QWidget;
class ScenarioChangesOverlay;
class SelectionManager;
class SpatialReferenceSystem;
class SWMMModelLayer;

namespace openswmmvis::history
{
class ScenarioService;
}

namespace openswmmvis::ui
{

class SideBySideView : public QObject
{
    Q_OBJECT

public:
    /// Over @p left, the window's map; @p selection and @p service are the window's.
    SideBySideView(MapCanvas *left, SelectionManager *selection, history::ScenarioService *service,
                   QObject *parent = nullptr);
    ~SideBySideView() override;

    /// Show revision @p revisionId on the right, from its model in @p inpPath. @p modelSrs is the
    /// working copy's CRS, which the revision shares; @p modelToScene places changes on the map.
    /// False, with @p error, when the model does not load.
    bool showRevision(const QString &revisionId, const QString &inpPath,
                      const SpatialReferenceSystem *modelSrs,
                      std::function<QPointF(const QPointF &)> modelToScene, QString *error);
    QString revisionId() const { return mRevision; }

    void setLinked(bool linked);
    bool isLinked() const { return mLinked; }

    /// One picture split by a divider (screen 15b), or the maps beside each other.
    void setSwipe(bool swipe);
    bool isSwipe() const { return mSwipe; }
    /// Where the divider is, as a share of the map's width; it stays 40 px from each edge.
    void setSwipePosition(double share);
    double swipePosition() const { return mSwipeAt; }
    /// The divider: a slider whose value is its position in percent.
    QAbstractSlider *swipeDivider() const;

    /// Lay the panes over the left map, under a bar @p top pixels high.
    void place(int top);
    /// The headers, from the service's state.
    void updateHeaders();
    /// The strip, from the selection.
    void updateStrip();
    /// Redraw the right map's changes: after the compare, its filters or its selection change.
    void refreshChanges();

    /// The part of the left map's extent not under the right pane.
    MapExtent leftVisibleExtent() const;

    MapCanvas *rightCanvas() const { return mRight; }
    SWMMModelLayer *rightModel() const { return mRightModel; }
    ScenarioChangesOverlay *rightOverlay() const { return mRightOverlay.get(); }
    QWidget *rightPane() const { return mPane; }
    QWidget *leftHeader() const { return mLeftHeader; }
    QWidget *strip() const { return mStrip; }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    class CursorMirror;
    class SwipeDivider;

    void linkLeftToRight();
    void linkRightToLeft();
    /// Select what the right map has under @p pixel, on both maps when linked.
    void pickOnRight(const QPoint &pixel);
    /// The right model's selection: the window's selection, and a removed object the Changes
    /// view selects.
    void mirrorSelection();
    void applyTheme();
    /// The right map's scale bar as the left map's: swiped, they draw one.
    void matchScaleBar();

    QPointer<MapCanvas> mLeft;
    QPointer<SelectionManager> mSelection;
    QPointer<history::ScenarioService> mService;
    QString mRevision;
    bool mLinked = true;
    bool mSwipe = false;
    double mSwipeAt = 0.5; ///< The divider, as a share of the left map's width.
    int mTop = 0;          ///< The bar's height over the maps, from the last place().
    bool mSyncing = false; ///< One map follows the other: its own signals are not the user's.
    QPoint mPressAt;       ///< Where a click on the right map started.

    // Children of the left map: gone with it when the window closes first.
    QPointer<QWidget> mLeftHeader;
    QLabel *mLeftTitle = nullptr;
    QLabel *mLeftDetail = nullptr;
    QLabel *mLeftBadge = nullptr;
    QPointer<QWidget> mPane;
    QWidget *mRightHeader = nullptr;
    QLabel *mRightTitle = nullptr;
    QLabel *mRightDetail = nullptr;
    QLabel *mRightBadge = nullptr;
    QPointer<MapCanvas> mRight;
    SWMMModelLayer *mRightModel = nullptr;
    std::unique_ptr<ScenarioChangesOverlay> mRightOverlay;
    std::unique_ptr<CursorMirror> mLeftMirror;
    std::unique_ptr<CursorMirror> mRightMirror;
    QPointer<QWidget> mStrip;
    QLabel *mStripKind = nullptr;
    QLabel *mStripObject = nullptr;
    QLabel *mStripValues = nullptr;
    QLabel *mStripHint = nullptr;
    // Swipe's corner badges and divider, children of the left map.
    QPointer<QLabel> mLeftCorner;
    QPointer<QLabel> mRightCorner;
    QPointer<QAbstractSlider> mDivider;
};

} // namespace openswmmvis::ui

#endif // SIDEBYSIDEVIEW_H
