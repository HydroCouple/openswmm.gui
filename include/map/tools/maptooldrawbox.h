/**
 * @file      maptooldrawbox.h
 * @brief     Borrows the map from a dialog for one box, as Save Online Terrain as Raster does.
 * @details   start() makes it the active tool. A dragged box, Escape or another tool ends it: the
 *            map gets its earlier tool back and finished() comes once. The box lies along the map's
 *            axes; in a tilted or turned 3D view it is drawn as it lies on the ground.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_MAP_TOOLS_MAPTOOLDRAWBOX_H
#define OPENSWMMVIS_MAP_TOOLS_MAPTOOLDRAWBOX_H

#include "map/imapsurface.h"
#include "map/mapextent.h"
#include "map/tools/maptool.h"

#include <QPoint>
#include <QPointer>

class OpenSWMMVisMapToolDrawBox : public OpenSWMMVisMapTool
{
    Q_OBJECT

public:
    explicit OpenSWMMVisMapToolDrawBox(IMapSurface *canvas, QObject *parent = nullptr);
    /*! \brief Gives the map back, without finished(). */
    ~OpenSWMMVisMapToolDrawBox() override;

    void start();
    /*! \brief As Escape does. */
    void cancel() { finish({}); }

    [[nodiscard]] QCursor cursor() const override;
    void deactivate() override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void paint(QPainter *painter, const MapExtent &extent,
               const SpatialReferenceSystem *srs) override;

signals:
    /*! \brief The box in map coordinates; null when none was drawn. Queued: the map has its tool
     *         back by then. */
    void finished(const MapExtent &box);

private:
    void finish(const MapExtent &box);
    [[nodiscard]] MapExtent box() const;

    MapSurfacePointer m_map; ///< The view borrowed; canvas() is the one that shows the document.
    QPointer<OpenSWMMVisMapTool> m_previous;
    bool m_running = false;
    bool m_dragging = false;
    QPoint m_pressed;
    double m_fromX = 0.0; ///< Where the drag began and where it is, in map coordinates.
    double m_fromY = 0.0;
    double m_toX = 0.0;
    double m_toY = 0.0;
};

#endif // OPENSWMMVIS_MAP_TOOLS_MAPTOOLDRAWBOX_H
