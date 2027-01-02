/**
 * @file      maptoolsoverlay.h
 * @brief     The map tool wheel on a map canvas.
 *
 * A view of the main window's MapToolsModel. Closed, it is one round button (the hub) showing the
 * current tool. Pressed, a translucent plate springs out and the core map tools fly from the hub
 * to an inner ring that opens toward the middle of the map; the current ribbon tab's canvas modes
 * sit on an outer ring under a "<Tab> tools" chip. The current tool is filled with the accent and
 * haloed. Picking a tool folds the wheel back into the hub, which then shows that tool. Near an
 * edge the wheel slides inward so every tool fits.
 *
 * Drag the hub to put it anywhere on the map; its context menu (and View > Map Tools Position)
 * offers fixed positions. The items are the main window's own QActions; a family (Add Node, Add
 * Link, Add Catchment, Draw) shows its last-used member and lists the others when pressed.
 *
 * Keyboard: Tab reaches the hub; Enter or Space opens the wheel and focuses the current tool;
 * arrows move around the rings, Home and End jump to the ends, Enter or Space picks, Esc folds the
 * wheel (or, closed, returns to the map). Reduced motion skips the fly-out. The wheel is left out
 * of Export Map and Copy View.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_MAPTOOLSOVERLAY_H
#define OPENSWMMVIS_UI_WIDGETS_MAPTOOLSOVERLAY_H

#include <QPointer>
#include <QWidget>

class QAction;
class QKeyEvent;
class QLabel;
class QMenu;
class QToolButton;
class QVariantAnimation;

namespace openswmmvis::ui
{

class MapToolsModel;

class MapToolsOverlay : public QWidget
{
    Q_OBJECT

public:
    static constexpr int kHubDiameter = 56;  ///< The round button that opens the wheel.
    static constexpr int kItemDiameter = 44; ///< Every tool on the wheel.
    static constexpr int kIconSize = 22;     ///< Tool glyph size inside an item.
    static constexpr int kInnerRadius = 104; ///< Core tools ring, hub center to item center.
    static constexpr int kOuterRadius = 170; ///< The current tab's tools ring.
    static constexpr int kInset = 8;         ///< Gap between the wheel and the map's edge.

    /*! Dynamic property set on the wheel: MapCanvas::captureMap leaves such widgets out. */
    static constexpr const char *kExcludeFromCaptureProperty = "excludeFromMapCapture";

    /*!
     * @brief Create the wheel on @p canvas, showing @p model.
     * @param canvas Required map widget; becomes the parent.
     * @param model Required shared model; must outlive the wheel.
     */
    MapToolsOverlay(QWidget *canvas, MapToolsModel *model);

    /*! @return The wheel on @p canvas, or nullptr. */
    static MapToolsOverlay *forCanvas(const QWidget *canvas);

    /*! @return The round button that opens the wheel and shows the current tool. */
    QToolButton *hub() const { return mHub; }
    /*! @return The wheel's tool buttons: core ring first, then the tab's ring (rebuilt on change). */
    QList<QToolButton *> items() const { return mItems; }
    /*! @return How many of items() are on the inner (core) ring. */
    int coreCount() const { return mCoreCount; }

    bool isOpen() const { return mOpen; }
    /*! @return Whether the hub shows its shadow: only while pointed at, pressed, dragged or
     *  keyboard-focused. At rest it lies flat, so an idle pointer repaints nothing soft. */
    bool isHubLifted() const { return mHubLiftWanted; }
    /*! @brief Spring the wheel open; with @p focusItem, focus the current tool's item. */
    void openWheel(bool focusItem = false);
    /*! @brief Fold the wheel into the hub; with @p focusHub, focus the hub afterwards. */
    void closeWheel(bool focusHub = false);
    /*! @return Whether an open or fold animation is running. */
    bool isAnimating() const;

    /*! @return Where the hub's center rests now, in canvas coordinates. */
    QPointF restCenter() const;
    /*! @return Where the wheel's center sits while open (the rest center slid to fit the map). */
    QPointF openCenter() const { return mOpenCenter; }

    /*! @brief Show the wheel if hidden and focus its hub. */
    void focusTools();

    /*!
     * @brief Fill @p menu with the eight fixed positions and, when @p withVisibility, Hide. Used by
     * the hub's context menu and View > Map Tools Position.
     */
    static void populateMenu(QMenu *menu, MapToolsModel *model, bool withVisibility);

    /*! @return The text for @p action's item: name, shortcut, how to use it, why disabled. */
    static QString toolTipFor(const QAction *action);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    struct Slot {
        QPointF target; ///< Item center while open, canvas coordinates.
        QPointF now;    ///< Item center in this frame.
        double scale = 1.0;
        double opacity = 1.0;
    };

    void rebuild();
    void applyTheme();
    void relayout();
    void computeLayout();
    void applyFrame();
    void updateHub();
    void updateMask();
    void syncHubLift();
    void setHubLifted(bool lifted);
    QRect hubShadowRect() const;
    void showPill(QWidget *anchor, bool detailed);
    void hidePill();
    void moveHubTo(const QPointF &center);
    void dragTo(const QPoint &globalPos);
    void finishDrag();
    void activateOwnWindow();
    void pick(QToolButton *item);
    bool handleKey(QToolButton *button, const QKeyEvent *event);
    QAction *currentTool() const;
    double openProgress() const; ///< 0 closed .. 1 open, eased, for the hub and the plate.

    QPointer<QWidget> mCanvas;
    MapToolsModel *mModel = nullptr;
    QToolButton *mHub = nullptr;
    QLabel *mPill = nullptr;
    QWidget *mPillAnchor = nullptr;
    QList<QToolButton *> mItems;
    QList<Slot> mSlots;
    int mCoreCount = 0;
    QString mChipText;
    QPointF mChipCenter;

    bool mOpen = false;
    QVariantAnimation *mHubLift = nullptr; ///< Fades the hub's shadow in and out.
    double mHubLifted = 0.0;               ///< 0 flat .. 1 lifted.
    bool mHubLiftWanted = false;
    bool mHubHovered = false;                ///< Between the hub's Enter and Leave.
    QVariantAnimation *mAnimation = nullptr; ///< Elapsed milliseconds of the open or fold.
    double mElapsed = 0.0;
    double mDuration = 0.0;
    double mScale = 1.0; ///< Ring radii scale on maps too small for the full wheel.
    double mPhi = 180.0; ///< Direction the rings open toward, degrees, y up.
    QPointF mOpenCenter;

    bool mDragging = false;
    QPoint mPressGlobal;
    QPointF mGrabOffset;
    QPointF mDragCenter;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_MAPTOOLSOVERLAY_H
