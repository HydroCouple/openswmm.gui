// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef OPENSWMMVIS_MAP_TOOLS_MAPTOOLPARTICLERELEASE_H
#define OPENSWMMVIS_MAP_TOOLS_MAPTOOLPARTICLERELEASE_H

#include "map/tools/maptool.h"
#include <QPoint>
#include <QPointF>
#include <QVector>

/*! \brief Draws a particle release geometry on the map: a set of points, a line or a polygon.
 *
 *  Left click adds a vertex, right click removes the last one, double-click or Enter finishes,
 *  Esc cancels. The finished vertices are emitted in scene coordinates (x, -y of the canvas
 *  CRS) like MapToolMeshProfile; the dialog converts them to the results file's coordinates.
 *  The tool draws nothing itself once finished: the dialog lists what it received.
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
    /*! The user finished a shape with enough vertices (1 point, 2 for a line, 3 for a polygon). */
    void shapeDrawn(MapToolParticleRelease::Shape shape, const QVector<QPointF> &scenePoints);
    /*! Esc, or deactivation while drawing. */
    void drawingCancelled();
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
