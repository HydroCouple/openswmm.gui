/**
 * @file      viewtoolbar.h
 * @brief     The View ribbon tab's bar: the renderer, the 3D display settings, the 3D camera, the
 *            sun and the window faces (owner 2026-12-09).
 * @details   Five captioned groups in row order: Renderer, 3D Display, 3D View, Lighting, Window.
 *            The action groups are filled by the main window with its own commands (the idiom of
 *            TerrainToolbar's Profile group). The 3D Display group's controls edit the active
 *            document's TerrainDisplayModel, the model the 3D view's terrain popover and the
 *            Terrain tab's Terrain Display group edit too: vertical exaggeration, the Ground and
 *            its opacity (owner 2026-12-12: how much it hides what lies under it), the network
 *            and 2D mesh placements, the world basemap and the surface color. They
 *            apply with or without a terrain, which is why they left the contextual Terrain tab.
 *            Every choice is explicit (owner 2026-12-10): the Ground lists each terrain by name,
 *            the 2D mesh bed and the flat plane; a choice that cannot apply is grayed, the reason
 *            in its tooltip. The network placement is always selectable.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_VIEWTOOLBAR_H
#define OPENSWMMVIS_UI_VIEWTOOLBAR_H

#include "scene/terraindisplaymodel.h" // QPointer<TerrainDisplayModel> needs the complete type

#include <QPointer>
#include <QToolBar>

class QAction;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSlider;

namespace openswmmvis::ui
{

class RibbonGroup;

/*!
 * \class ViewToolbar
 * \brief The View tab's ribbon bar; see the file description.
 */
class ViewToolbar : public QToolBar
{
    Q_OBJECT

public:
    explicit ViewToolbar(const QString &title, QWidget *parent = nullptr);

    /*! \brief The groups the main window fills with its commands (empty until then). */
    [[nodiscard]] RibbonGroup *rendererGroup() const { return m_groupRenderer; }
    [[nodiscard]] RibbonGroup *view3DGroup() const { return m_groupView3D; }
    [[nodiscard]] RibbonGroup *lightingGroup() const { return m_groupLighting; }
    [[nodiscard]] RibbonGroup *windowGroup() const { return m_groupWindow; }
    /*! \brief The 3D Display group, bound by setDisplayModel(). */
    [[nodiscard]] RibbonGroup *displayGroup() const { return m_groupDisplay; }

    /*! \brief Binds the 3D Display group to a document's terrain display (the same model as the
     *  3D view's terrain popover). Null leaves the controls as they are and disables the group.
     * @param[in] model Borrowed; the project window owns it. */
    void setDisplayModel(scene::TerrainDisplayModel *model);

    [[nodiscard]] QDoubleSpinBox *exaggerationSpin() const { return m_exaggerationSpin; }
    /*! \brief The Ground: one row per terrain of the document ("Terrain: <name>"), then the 2D
     *  mesh bed and the flat plane. A row's kind (HeightSource) is its item data. */
    [[nodiscard]] QComboBox *surfaceCombo() const { return m_surfaceCombo; }
    /*! \brief Owner 2026-12-20: online terrain where a Ground of Terrain has no data; ticking it is
     *  the yes to download for this project. */
    [[nodiscard]] QCheckBox *onlineBeyondCheck() const { return m_beyondCheck; }
    /*! \brief Owner 2026-12-12: the ground opacity, 0-100: how much the ground hides what lies
     *  under it (the network below it draws at 1 - it). The Terrain tab's slider edits the same
     *  value. */
    [[nodiscard]] QSlider *groundOpacitySlider() const { return m_opacitySlider; }
    /*! \brief P4.7 (R17): where the network goes (on the ground, at invert elevations, the same
     *  with the ground see-through), in NetworkPlacement's order. */
    [[nodiscard]] QComboBox *networkPlacementCombo() const { return m_networkCombo; }
    /*! \brief Mesh drape (owner 2026-12-09): where the 2D mesh goes (on the ground, at its bed
     *  elevations), in MeshPlacement's order. */
    [[nodiscard]] QComboBox *meshPlacementCombo() const { return m_meshCombo; }
    /*! \brief P4.7 (R23): the bundled world under the 3D imagery. */
    [[nodiscard]] QAction *worldBasemapAction() const { return m_worldAction; }
    /*! \brief R23: picks the 3D surface's color (shown without the world). */
    [[nodiscard]] QAction *surfaceColorAction() const { return m_surfaceAction; }

private:
    /*! \brief Copies the bound model's display values into the controls without writing back. */
    void syncDisplayFromModel();
    /*! \brief Lists the Ground's rows from the model and grays what cannot apply; called with
     *  m_syncingDisplay set. */
    void rebuildGroundRows();
    void syncOnlineBeyond();

    RibbonGroup *m_groupRenderer = nullptr;
    RibbonGroup *m_groupDisplay = nullptr;
    RibbonGroup *m_groupView3D = nullptr;
    RibbonGroup *m_groupLighting = nullptr;
    RibbonGroup *m_groupWindow = nullptr;
    QDoubleSpinBox *m_exaggerationSpin = nullptr;
    QComboBox *m_surfaceCombo = nullptr;
    QCheckBox *m_beyondCheck = nullptr;
    QSlider *m_opacitySlider = nullptr;
    QLabel *m_opacityValue = nullptr;
    QComboBox *m_networkCombo = nullptr;
    QComboBox *m_meshCombo = nullptr;
    QAction *m_worldAction = nullptr;
    QAction *m_surfaceAction = nullptr;
    QAction *m_chooseSurfaceAction = nullptr; ///< the swatch menu's Choose Color…
    QAction *m_followMapAction = nullptr;     ///< the swatch menu's Follow the Map Background
    QPointer<scene::TerrainDisplayModel> m_displayModel; // the project window's
    bool m_syncingDisplay = false; // syncDisplayFromModel() is writing the controls
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_VIEWTOOLBAR_H
