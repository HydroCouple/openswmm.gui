/**
 * @file      sectiongeometrysnap.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — where a dragged boundary vertex snaps to.
 *
 * A pure function, so the section canvas's snapping is tested without pixels. In order:
 *  1. another vertex's X or Y, each axis on its own, within the tolerance;
 *  2. when neither axis aligned, a 45-degree diagonal from either neighbor within the tolerance
 *     (0 and 90 degrees from a neighbor are its Y and X, covered by step 1);
 *  3. the grid, for each axis still free.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_SECTIONGEOMETRYSNAP_H
#define OPENSWMMVIS_SECTIONVIEW_SECTIONGEOMETRYSNAP_H

#include "sectiongeometry/sectiongeometryprovider.h"

#include <QPointF>
#include <QVector>

namespace openswmmvis::sectionview
{

/*! \brief What to snap to, in model units. */
struct SectionSnapOptions {
    bool grid = true;        ///< Round free axes to the grid.
    bool vertices = true;    ///< Take another vertex's X or Y.
    bool angles = true;      ///< Lie on a 45-degree diagonal from a neighbor.
    double gridStep = 0.0;   ///< Grid spacing (> 0 for grid snapping).
    double tolerance = 0.0;  ///< Capture distance for vertex and angle snapping.
    double gridStepY = 0.0;  ///< Grid spacing up and down on an exaggerated drawing; 0: gridStep.
    double toleranceY = 0.0; ///< Capture distance up and down on one; 0: tolerance.
};

/*! \brief Where the vertex goes, and why (for drawing guides). */
struct SectionSnapResult {
    QPointF point;
    int alignedXWith = -1; ///< Vertex whose X was taken, or -1.
    int alignedYWith = -1; ///< Vertex whose Y was taken, or -1.
    int angleFrom = -1;    ///< Neighbor the 45-degree diagonal leaves, or -1.
    bool gridX = false;    ///< X was rounded to the grid.
    bool gridY = false;    ///< Y was rounded to the grid.
};

/*! \brief Snap the vertex \p moving, wanted at \p raw, against the others.
 * @param[in] raw Unsnapped position in model units.
 * @param[in] moving Index of the vertex being moved (ignored as a target); -1 for none.
 * @param[in] vertices The boundary.
 * @param[in] options What to snap to.
 * @return The snapped position and what it snapped to. */
SectionSnapResult snapVertexPosition(const QPointF &raw, int moving,
                                     const QVector<sectiongeometry::SectionVertex> &vertices,
                                     const SectionSnapOptions &options);

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_SECTIONGEOMETRYSNAP_H
