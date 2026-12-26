/**
 * @file      meshprofileoverlay.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Overlay for a profile over the map and the 3D view: the traced
 *         path drawn persistently plus a position marker that mirrors the
 *         profile chart's cursor (and can be dragged on the map or in the 3D
 *         view via MapToolProfileMarker).
 *
 *         A lightweight geometry model + widget-space painter (NOT a
 *         QGraphicsItem). MapCanvas owns the pointer and paints it via
 *         `paint()` AFTER the QSG mesh frame is composited, so the line and
 *         marker always sit on top of the 2D flood-map mesh (a scene item
 *         can't — the QSG frame is blitted over the whole QGraphicsScene
 *         buffer). Its lifetime is owned by the MeshProfilePlotDialog —
 *         created when the profile window opens and detached/destroyed when it
 *         closes. The traced polyline is already in scene coords (sx = mapX,
 *         sy = -mapY, the MapToolMeshProfile convention).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef MESH_PROFILE_OVERLAY_H
#define MESH_PROFILE_OVERLAY_H

#include "map/mapoverlay.h"

#include <QColor>
#include <QPointF>
#include <QPolygonF>
#include <QString>
#include <QVector>
#include <functional>
#include <limits>

class QPainter;

/*! \brief A profile's path and its position marker over the map and the 3D view.
 *
 *  Used by the 2D profile (MapCanvas::setMeshProfileOverlay: the line and the marker) and by the
 *  1D profile (MapCanvas::addOverlay, setDrawLine(false): the marker only, the path being drawn by
 *  ProfilePathOverlay). The 2D map draws paint(); the 3D view draws paint3D(), which lays the line
 *  on the ground as drawn and stands a pin on it, with a drop line to the water table when one is
 *  given. A callback that cannot place a point returns a non-finite point; the line breaks there.
 */
class MeshProfileOverlay : public MapOverlay
{
public:
    MeshProfileOverlay() = default;

    /*! \brief Set the path (scene coords: x = mapX, y = -mapY) and rebuild its chainage table.
     * @note Keeps the marker chainage; paint clamps it to the new path. The host repaints. */
    void setPolyline(const QVector<QPointF> &scenePolyline);

    /*! \brief Place the marker at \p chainage (scene units along the path); negative hides it. */
    void setArrowChainage(double chainage);
    /*! \brief The marker's chainage, negative while hidden. */
    [[nodiscard]] double arrowChainage() const { return m_arrowChainage; }

    /*! \brief Whether the path itself is drawn (the 1D profile draws only the marker). */
    void setDrawLine(bool on) { m_drawLine = on; }
    /*! \brief Whether the marker (with its label and water-table drop) is drawn, on the map and in
     *         the 3D view. Hiding it keeps its chainage and leaves the path drawn. The host
     *         repaints. */
    void setMarkerVisible(bool on) { m_markerVisible = on; }
    [[nodiscard]] bool markerVisible() const { return m_markerVisible; }
    /*! \brief The path's color. */
    void setLineColor(const QColor &color) { m_lineColor = color; }
    [[nodiscard]] QColor lineColor() const { return m_lineColor; }
    /*! \brief The marker's color (ring, pin and chart cursor share it). */
    void setMarkerColor(const QColor &color) { m_markerColor = color; }
    [[nodiscard]] QColor markerColor() const { return m_markerColor; }
    /*! \brief The text beside the marker ("649 m"); empty draws none. */
    void setMarkerLabel(const QString &label) { m_markerLabel = label; }
    /*! \brief The water table under the marker, in meters as the 3D relief takes them, NaN for
     *         none; paint3D drops a dashed line to it. */
    void setMarkerWaterTable(double meters) { m_markerWaterTable = meters; }
    /*! \brief The water table's color in the 3D drop line. */
    void setWaterTableColor(const QColor &color) { m_waterTableColor = color; }

    /*! \brief Map scene point -> device pixel; a non-finite result means "not placed". */
    using SceneToPixel = std::function<QPointF(const QPointF &)>;
    /*! \brief Map a scene point and an elevation (meters) -> device pixel, as SceneToPixel. */
    using SceneElevationToPixel = std::function<QPointF(const QPointF &, double)>;

    /*! \brief Draw the path (white casing under the line) and the marker (a ring with an arrow
     *         pointing along the path, and its label) for the 2D map. */
    void paint(QPainter &p, const SceneToPixel &toPixel) const;
    /*! \brief MapOverlay: the 2D map's drawing. */
    void paintOverlay(QPainter &p, const SceneToPixel &toPixel) const override
    {
        paint(p, toPixel);
    }
    /*! \brief Draw for the 3D view: the path through \p toGround, sampled densely so it follows
     *         the relief, and the marker as a pin standing on the ground with its label; with a
     *         water table set and \p toElevation given, a dashed drop line to it.
     * @param[in] toGround The point on the ground (or the mesh as drawn) under a scene point.
     * @param[in] toElevation Optional; the point at an elevation over a scene point. */
    void paint3D(QPainter &p, const SceneToPixel &toGround,
                 const SceneElevationToPixel &toElevation) const;

    // ── Geometry helpers (chainage <-> scene point along the polyline) ──────
    /*! \brief The path's length in scene units, zero for fewer than two points. */
    [[nodiscard]] double totalLength() const { return m_total; }
    /*! \brief The scene point at \p chainage, clamped to the path. */
    [[nodiscard]] QPointF chainageToScene(double chainage) const;
    /*! \brief The chainage of the point on the path closest to \p scenePt. */
    [[nodiscard]] double nearestChainage(const QPointF &scenePt) const;
    /*! \brief The path, valid until setPolyline(). */
    [[nodiscard]] const QVector<QPointF> &polyline() const { return m_poly; }

private:
    /*! \brief The path's pixels at its vertices and, with \p samples > 0, at that many evenly
     *         spaced chainages too, in order along the path. */
    [[nodiscard]] QPolygonF pathPixels(const SceneToPixel &toPixel, int samples) const;
    /*! \brief The casing and the line, broken where a pixel is not finite. */
    void paintLine(QPainter &p, const QPolygonF &pixels) const;
    /*! \brief The label box to the right of and above \p anchor. */
    void paintLabel(QPainter &p, const QPointF &anchor) const;

    QVector<QPointF> m_poly; ///< scene-coord vertices
    QVector<double> m_chain; ///< cumulative chainage per vertex
    double m_total = 0.0;
    double m_arrowChainage = -1.0; ///< <0 hides the marker
    bool m_drawLine = true;
    bool m_markerVisible = true;
    QColor m_lineColor{0xB3, 0x12, 0x5E};
    QColor m_markerColor{0xD9, 0x58, 0x0D};
    QColor m_waterTableColor{0x0E, 0x7C, 0x66};
    QString m_markerLabel;
    double m_markerWaterTable = std::numeric_limits<double>::quiet_NaN();
};

#endif // MESH_PROFILE_OVERLAY_H
