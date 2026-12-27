/**
 * @file      viewcontrolsoverlay.h
 * @brief     The 3D view's controls at the map's bottom right: compass and mode row (design spec 2).
 * @details   A column, right-aligned 14 px from the map's right and bottom edges:
 *            - the compass, a 64 px round button whose needle shows north on screen; drag it to
 *              orbit, click it to face north;
 *            - under it, 8 px apart, the mode row (Perspective, Ortho, Plan as glyphs, Lock,
 *              Terrain, Collapse) or, collapsed, one pill naming the mode.
 *            Every control edits the one SceneCameraModel, through the SceneNavigationController for
 *            eased moves. Visible and Collapsed are application settings (`SWMMVis::ViewControls`)
 *            held by ViewControlsState, which every document's overlay and View ▸ View Controls
 *            share. The Terrain button opens the TerrainPopover once the document's terrain
 *            display is bound (setTerrainModel, P3); until then it is drawn and disabled (R8).
 *            The Sun button (R38) right of it opens the SunPopover over the application's
 *            lighting preferences; View ▸ 3D View ▸ Sun and Lighting and the Home ribbon's
 *            Lighting face open the same popover through openSunPopover().
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_VIEWCONTROLSOVERLAY_H
#define OPENSWMMVIS_UI_WIDGETS_VIEWCONTROLSOVERLAY_H

#include "scene/scenecameramodel.h"
#include "scene/terraindisplaymodel.h" // QPointer<TerrainDisplayModel> needs the complete type

#include <QAbstractButton>
#include <QPointer>
#include <QWidget>

class QVariantAnimation;

namespace openswmmvis::scene
{
class SceneNavigationController;
} // namespace openswmmvis::scene

namespace openswmmvis::ui
{

class SunPopover;
class TerrainPopover;

/*!
 * \class ViewControlsState
 * \brief The view controls' application settings: shown, and collapsed (spec section 2, State).
 */
class ViewControlsState : public QObject
{
    Q_OBJECT

public:
    static constexpr const char *kSettingsGroup = "SWMMVis::ViewControls"; ///< QSettings group.

    /*! \brief The one state every overlay and View ▸ View Controls share. */
    static ViewControlsState *instance();

    [[nodiscard]] bool isVisible() const { return m_visible; }     ///< View ▸ View Controls.
    [[nodiscard]] bool isCollapsed() const { return m_collapsed; } ///< The row is a pill.
    void setVisible(bool visible);
    void setCollapsed(bool collapsed);
    /*! \brief Reads the settings again (a test that changed them). */
    void reload();

signals:
    void visibleChanged(bool visible);
    void collapsedChanged(bool collapsed);

private:
    ViewControlsState();
    void save() const;

    bool m_visible = true;
    bool m_collapsed = false;
};

/*!
 * \class ViewControlsOverlay
 * \brief See the file description.
 */
class ViewControlsOverlay : public QWidget
{
    Q_OBJECT

public:
    using Mode = scene::SceneCameraModel::Mode;

    static constexpr int kInset = 14;          ///< From the map's right and bottom edges.
    static constexpr int kColumnGap = 8;       ///< Compass to row.
    static constexpr int kCompassSize = 64;    ///< Compass diameter.
    static constexpr int kRowPadding = 3;      ///< Row padding.
    static constexpr int kItemHeight = 26;     ///< Row items.
    static constexpr int kItemGap = 2;         ///< Between row items.
    static constexpr int kSegmentWidth = 28;   ///< Perspective, Ortho and Plan glyph segments.
    static constexpr int kLockWidth = 28;      ///< Lock, Terrain and Sun buttons.
    static constexpr int kCollapseWidth = 22;  ///< Collapse button.
    static constexpr int kSeparatorMargin = 2; ///< Each side of the separator.
    static constexpr int kPillHeight = 24;     ///< Collapsed pill.
    static constexpr int kAnimationMs = 160;   ///< Collapse and expand.

    /*!
     * \brief The controls over \p map (the GlobeView), editing \p camera.
     * \param navigation Eases mode changes and North Up; may not be null.
     */
    ViewControlsOverlay(QWidget *map, scene::SceneCameraModel *camera,
                        scene::SceneNavigationController *navigation);

    [[nodiscard]] QAbstractButton *compassButton() const { return m_compass; }
    [[nodiscard]] QAbstractButton *modeButton(Mode mode) const;
    [[nodiscard]] QAbstractButton *lockButton() const { return m_lock; }
    [[nodiscard]] QAbstractButton *terrainButton() const { return m_terrain; }
    [[nodiscard]] QAbstractButton *sunButton() const { return m_sun; }
    [[nodiscard]] QAbstractButton *collapseButton() const { return m_collapse; }
    [[nodiscard]] QAbstractButton *expandPill() const { return m_pill; }

    /*!
     * \brief Binds the document's terrain display (P3): enables the Terrain button, which opens
     *        a TerrainPopover over the map editing \p model. Null disables the button again.
     */
    void setTerrainModel(scene::TerrainDisplayModel *model);
    /*! \brief The Terrain button's popover; null until setTerrainModel(). */
    [[nodiscard]] TerrainPopover *terrainPopover() const { return m_popover; }
    /*! \brief The Sun button's popover (R38); null without a map. */
    [[nodiscard]] SunPopover *sunPopover() const { return m_sunPopover; }
    /*!
     * \brief Opens the sun popover as the Sun button does (the menu and ribbon commands): the
     *        button is checked, and the card sits above the row, or above the pill when collapsed.
     */
    void openSunPopover();

    /*! \brief The compass's card, in this widget (the map's coordinates). */
    [[nodiscard]] QRect compassRect() const;
    /*! \brief The row's card, or the pill's when collapsed, in this widget. */
    [[nodiscard]] QRect rowRect() const;
    /*! \brief The map these controls cover, in this widget: the compass, the row and an open
     *         popover's card. Empty while nothing shows. */
    [[nodiscard]] QRect coveredRect() const;
    /*! \brief The compass needle's angle, degrees clockwise: north on screen. */
    [[nodiscard]] double needleAngle() const;

    /*! \brief Moves keyboard focus to the controls (the F6 cycle). */
    void focusControls();
    /*! \brief True while the keyboard focus is in the controls. */
    [[nodiscard]] bool hasFocusInside() const;

signals:
    /*! \brief Esc in the controls: the map should take the focus back. */
    void escaped();
    /*! \brief coveredRect() may have changed. */
    void coveredRectChanged();

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void relayout();
    void syncState();
    void applyCollapsed(bool collapsed, bool animate);
    [[nodiscard]] QList<QAbstractButton *> rowItems() const;
    [[nodiscard]] QSize rowSize() const;
    [[nodiscard]] QSize pillSize() const;

    QPointer<QWidget> m_map;
    QPointer<scene::SceneCameraModel> m_camera;
    QPointer<scene::SceneNavigationController> m_navigation;
    QAbstractButton *m_compass = nullptr;
    double m_needleShown = 0.0; ///< The needle angle the compass was last asked to paint.
    QAbstractButton *m_perspective = nullptr;
    QAbstractButton *m_ortho = nullptr;
    QAbstractButton *m_plan = nullptr;
    QAbstractButton *m_lock = nullptr;
    QAbstractButton *m_terrain = nullptr;
    QAbstractButton *m_sun = nullptr;
    QAbstractButton *m_collapse = nullptr;
    QAbstractButton *m_pill = nullptr;
    QPointer<scene::TerrainDisplayModel> m_terrainModel;
    TerrainPopover *m_popover = nullptr; ///< A child of the map, above this overlay.
    SunPopover *m_sunPopover = nullptr;  ///< R38: a child of the map, above this overlay.
    QVariantAnimation *m_animation = nullptr;
    double m_expanded = 1.0; ///< 1 expanded, 0 collapsed; between while animating.
    QSize m_fromSize;        ///< The card's size when the animation started.
    bool m_collapsed = false;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_VIEWCONTROLSOVERLAY_H
