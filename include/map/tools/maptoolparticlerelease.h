// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef OPENSWMMVIS_MAP_TOOLS_MAPTOOLPARTICLERELEASE_H
#define OPENSWMMVIS_MAP_TOOLS_MAPTOOLPARTICLERELEASE_H

#include "map/tools/maptool.h"
#include <QPoint>
#include <QPointF>
#include <QVector>

/*! \brief Draws a particle release geometry on the map: points, a line or a polygon.
 *
 *  Points land one at a time: every left click emits shapeDrawn with that point, and the
 *  session goes on until Enter or Esc (the panel lists and removes points). A line or polygon
 *  collects vertices: left click adds one, right click removes the last, double-click or Enter
 *  finishes, Esc cancels. Vertices are emitted in scene coordinates (x, -y of the canvas CRS)
 *  like MapToolMeshProfile; the panel converts them to the results file's coordinates. The tool
 *  draws nothing itself once finished: the panel lists what it received.
 */
class MapToolParticleRelease : public OpenSWMMVisMapTool
{
    Q_OBJECT
public:
    enum class Shape { Points, Line, Polygon };

    explicit MapToolParticleRelease(IMapSurface *canvas, QObject *parent = nullptr);

    void setShape(Shape shape);
    [[nodiscard]] Shape shape() const { return m_shape; }

    void activate() override;
    void deactivate() override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void paint(QPainter *painter, const MapExtent &canvasExtent,
               const SpatialReferenceSystem *canvasSRS) override;

signals:
    /*! A point was clicked, or a line or polygon was finished with enough vertices (2, 3). */
    void shapeDrawn(MapToolParticleRelease::Shape shape, const QVector<QPointF> &scenePoints);
    /*! The session is over without a shape to add: Esc, or Enter after a run of points. */
    void drawingEnded();
    void statusMessageChanged(const QString &message);

private:
    [[nodiscard]] int minimumVertices() const;
    [[nodiscard]] QPointF pixelToScene_(int px, int py) const;
    void finish_();
    void cancel_();

    Shape m_shape = Shape::Points;
    bool m_drawing = false;
    QVector<QPointF> m_scenePts;
    QPoint m_cursorPixel;
};

#endif // OPENSWMMVIS_MAP_TOOLS_MAPTOOLPARTICLERELEASE_H
