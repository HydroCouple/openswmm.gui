/**
 * @file      sectionboundaryio.h
 * @brief     Issue #15 — a POLYGON boundary read from and written to CSV and DXF files.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Coordinates are kept as the file stores them (no unit conversion). A bulge is the engine's and
 * DXF's: tan(sweep/4) of the element leaving the vertex, positive counterclockwise. A ring that
 * repeats its first point at the end is read without the repeat.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONGEOMETRY_SECTIONBOUNDARYIO_H
#define OPENSWMMVIS_SECTIONGEOMETRY_SECTIONBOUNDARYIO_H

#include "sectiongeometry/sectiongeometryprovider.h"

#include <QByteArray>
#include <QString>
#include <QVector>

namespace openswmmvis::sectiongeometry
{

/*! \brief A 2D polyline of a DXF file's ENTITIES section: one boundary to choose from. */
struct DxfPolyline {
    QString layer;                   ///< Its layer (group 8).
    bool closed = false;             ///< Closed in the file, or ending where it starts.
    QVector<SectionVertex> vertices; ///< World x and y; an open polyline's last bulge is 0.
};

/**
 * @brief Read a boundary from CSV text: one vertex per row, x, y and an optional bulge.
 *
 * The first row is a header when its first field is not a number. Fields are separated by tabs,
 * else semicolons, else commas, as the first row shows. Blank rows are skipped.
 * @param[in] text The file's text.
 * @param[out] error Receives the reason when nothing is read; rows count from 1. May be null.
 * @return The vertices, at least three; empty when the text is not a boundary.
 */
QVector<SectionVertex> readBoundaryCsv(QString text, QString *error);

/** @brief CSV text of \p vertices: a header row `x,y,bulge`, then one row per vertex, each number
 *  in the shortest form that reads back to the same value. */
QString writeBoundaryCsv(const QVector<SectionVertex> &vertices);

/**
 * @brief Every 2D polyline of at least three vertices in an ASCII DXF file's ENTITIES section.
 *
 * LWPOLYLINE and R12 POLYLINE / VERTEX are read; 3D polylines, meshes, spline frame points,
 * polylines inside blocks and polylines out of the drawing plane are not. An arc of more than
 * 180 degrees (|bulge| > 1) is split into two arcs of the same circle, as is every arc of a
 * two-vertex polyline (a circle drawn as two half circles), so the result is a boundary the
 * engine takes.
 * @param[in] data The file's bytes.
 * @param[out] error Receives the reason when the list is empty; lines count from 1. May be null.
 * @return The polylines in file order; empty when there is none or the file cannot be read.
 */
QVector<DxfPolyline> readBoundaryDxf(const QByteArray &data, QString *error);

/** @brief An R12 ASCII DXF of \p vertices: one closed POLYLINE on layer 0, numbers as in
 *  writeBoundaryCsv(). */
QByteArray writeBoundaryDxf(const QVector<SectionVertex> &vertices);

} // namespace openswmmvis::sectiongeometry

#endif // OPENSWMMVIS_SECTIONGEOMETRY_SECTIONBOUNDARYIO_H
