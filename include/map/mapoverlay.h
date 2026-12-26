// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file      mapoverlay.h
 * @brief     A decoration a panel paints over the map, above every layer, in the 2D and 3D views.
 */
#ifndef OPENSWMMVIS_MAP_MAPOVERLAY_H
#define OPENSWMMVIS_MAP_MAPOVERLAY_H

#include <QPointF>
#include <functional>

class QPainter;

/*! \brief Something painted over the map after its layers, in device pixels.
 *
 *  Bound to a MapCanvas with MapCanvas::addOverlay(); the canvas paints every bound overlay in
 *  its foreground pass (above the QSG mesh frame and the profile overlays, below the active
 *  tool), and the 3D view paints them on the terrain the same way. The owner removes the overlay
 *  before destroying it. Geometry is kept in scene coordinates (x, -y of the canvas CRS), which
 *  \p toPixel maps to the painter's pixels at paint time.
 */
class MapOverlay
{
public:
    virtual ~MapOverlay() = default;
    using SceneToPixel = std::function<QPointF(const QPointF &)>;
    virtual void paintOverlay(QPainter &p, const SceneToPixel &toPixel) const = 0;
};

#endif // OPENSWMMVIS_MAP_MAPOVERLAY_H
