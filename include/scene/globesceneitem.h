/**
 * @file      globesceneitem.h
 * @brief     The 3D scene's item in the Qt Quick scene graph: a QQuickRhiItem that runs GlobeRenderer.
 * @details   Plan section 4.3 and decision D4. The item draws into its own render target (automatic
 *            render target off): the item's color texture plus a D32F depth texture, reversed depth,
 *            as the P0 spike drew it. Pass 1 (Sync) copies the camera into the renderer while the GUI
 *            thread is held; the renderer never reads the camera model or a layer afterwards.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_GLOBESCENEITEM_H
#define OPENSWMMVIS_SCENE_GLOBESCENEITEM_H

#include "scene/globerenderer.h"
#include "scene/terraindisplaymodel.h"

#include <QPointer>
#include <QQuickRhiItem>

#include <memory>

namespace openswmmvis::scene
{

class BasemapTileSource;
class TerrainTileSource;
class SceneCameraModel;

/*!
 * \class GlobeSceneItem
 * \brief Hosts GlobeRenderer in the scene graph; redraws when the camera or imagery changes.
 */
struct NetworkSnapshot;
struct SelectionSnapshot;

class GlobeSceneItem : public QQuickRhiItem
{
    Q_OBJECT

public:
    explicit GlobeSceneItem(QQuickItem *parent = nullptr);
    ~GlobeSceneItem() override;

    /*! \brief The camera to draw; not owned. */
    void setCamera(SceneCameraModel *camera);
    /*! \brief Where imagery comes from; not owned. Null draws the ocean shading only. */
    void setImageSource(BasemapTileSource *source);
    /*! \brief Where heights come from (P3); not owned. Null draws the ellipsoid. */
    void setHeightSource(TerrainTileSource *source);
    /*! \brief The terrain display (P3): exaggeration about the base height (R6), shading, opacity. */
    void setDisplay(const TerrainDisplayModel::Display &display, double baseHeight);
    /*! \brief Flat frame grid spacing in canvas units; 0 draws none. */
    void setGridStep(double step);
    /*!
     * \brief The network to draw (P4a): an immutable snapshot, or null for none. Handed to the
     *        network pass in synchronize().
     */
    void setNetwork(std::shared_ptr<const NetworkSnapshot> network);
    /*! \brief Which of the network's features are selected, in the snapshot's feature order. */
    void setSelection(std::shared_ptr<const SelectionSnapshot> selection);

    /*! \brief What the last rendered frame did. */
    [[nodiscard]] GlobeRenderer::Stats lastStats() const { return m_stats; }
    /*! \brief Frames rendered so far. */
    [[nodiscard]] quint64 framesRendered() const { return m_frames; }

signals:
    /*! \brief A frame was rendered; lastStats() describes it. */
    void frameRendered();

protected:
    QQuickRhiItemRenderer *createRenderer() override;

private:
    friend class GlobeItemRenderer;

    QPointer<SceneCameraModel> m_camera;
    QPointer<BasemapTileSource> m_source;
    QPointer<TerrainTileSource> m_heightSource;
    QMetaObject::Connection m_cameraConnection;
    QMetaObject::Connection m_sourceConnection;
    QMetaObject::Connection m_heightConnection;
    TerrainDisplayModel::Display m_display;
    double m_baseHeight = 0.0;
    double m_gridStep = 0.0;
    std::shared_ptr<const NetworkSnapshot> m_network;
    std::shared_ptr<const SelectionSnapshot> m_selection;
    GlobeRenderer::Stats m_stats;
    quint64 m_frames = 0;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_GLOBESCENEITEM_H
