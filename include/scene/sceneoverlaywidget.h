/**
 * @file      sceneoverlaywidget.h
 * @brief     The 3D Scene's paint layer over the globe: the active tool and the model marker.
 * @details   P2 sub-plan P2.4. Mouse-transparent and the size of the GlobeView. It calls the active
 *            tool's paint() as MapCanvas does, so rubber bands, measure lines and edit handles
 *            appear on the globe through the tool's toPixelCoords, which the GlobeView answers.
 *            It draws the model marker's dot, ring and leader (spec section 10); the card is a
 *            ModelMarker widget above it. P4.3 (sub-plan R9): the model's labels as the 2D map
 *            paints them (SWMMLayerItem::paintLabels), over their anchors on the surface where the
 *            horizon and the terrain do not hide them. Phase D, D4: the 2D results' value labels
 *            after them (GlobeView::placedMeshLabels, scene/meshlabels.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_SCENEOVERLAYWIDGET_H
#define OPENSWMMVIS_SCENE_SCENEOVERLAYWIDGET_H

#include "map/swmmlayeritem.h"

#include <QRect>
#include <QWidget>

#include <optional>

namespace openswmmvis::scene
{

class GlobeView;

/*!
 * \class SceneOverlayWidget
 * \brief See the file description.
 */
class SceneOverlayWidget : public QWidget
{
    Q_OBJECT

public:
    // The marker as the reference image draws it (viewport_orbit_dark.png: the scene drawn at 0.8).
    static constexpr double kDotRadius = 4.4;   ///< `flag` dot.
    static constexpr double kDotOutline = 1.2;  ///< Its dark outline.
    static constexpr double kRingRadius = 12.0; ///< `flag` ring at 50 %.
    static constexpr double kRingWidth = 1.1;   ///< Ring stroke.
    static constexpr double kLeaderWidth = 1.0; ///< Leader stroke.
    static constexpr double kLeaderStart = 4.8; ///< Leader starts this far right and up of the dot.
    static constexpr double kLeaderRise = 41.6; ///< Diagonal leg, right and up.
    static constexpr double kLeaderRun = 22.4;  ///< Level leg to the card.

    explicit SceneOverlayWidget(GlobeView *view);

    /*! \brief Places the marker at \p pixel, or removes it; repaints where it was and where it is. */
    void setMarker(std::optional<QPointF> pixel);
    /*!
     * \brief The camera moved: repaints when the active tool paints on the view or the model's
     *        labels are on, since their pixels moved. The marker follows through setMarker(). A
     *        translucent child's repaint costs the window a raster pass, so the whole overlay is
     *        not repainted for every frame otherwise.
     */
    void repaintForCamera();
    /*! \brief The marker's pixel, if shown. */
    [[nodiscard]] std::optional<QPointF> marker() const { return m_marker; }
    /*! \brief Where the leader ends for a marker at \p pixel: the card goes there. */
    [[nodiscard]] static QPointF leaderEnd(const QPointF &pixel);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    /*! \brief The pixels the marker at \p pixel paints: ring, dot and leader; empty for none. */
    [[nodiscard]] static QRect markerRect(const std::optional<QPointF> &pixel);

    GlobeView *m_view = nullptr;
    std::optional<QPointF> m_marker;
    SWMMLayerItem::LabelTextCache m_labelCache; ///< The labels' resolved text, as the 2D item's.
    bool m_labelsOn = false;                    ///< The last paint had a labeled kind.
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_SCENEOVERLAYWIDGET_H
