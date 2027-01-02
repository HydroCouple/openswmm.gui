/**
 * @file      catchmentsnapshot.h
 * @brief     3D globe viewer (owner 2026-12-10, stream W): the subcatchments draped on the ground
 *            as a per-pixel decal, fill and outline from one geometry.
 * @details   workplans/3D_SCALABILITY_DISPLAY_STORAGE_2026-12-10.md, stream W. The model's
 *            subcatchment polygons are tessellated into display triangles and handed to a MeshPass
 *            of their own as a MeshSnapshot on the ground: each subcatchment is one "cell", its
 *            triangles' interior edges masked as a quad's diagonal is, its ring edges the cell's
 *            edges. The pass paints the ground under each pixel (the terrain, the 2D mesh at its
 *            bed, the flat plane) with the cell's color and strokes the ring edges in logical
 *            pixels, so the fill and the outline meet the same ground point and stay crisp at
 *            every zoom (the imagery tiles they were painted into before blurred them). The colors
 *            travel as a MeshColorsSnapshot: the symbol's fill, a per-feature thematic color, the
 *            shown results row's color at the step (C4), the selection, at the kind's and the
 *            layer's opacity; the outline as the pass's edge stroke, a selected subcatchment's as
 *            its own per-edge stroke in 2D's selection pen. Nothing while the layer or the kind is
 *            hidden, or the kind is extruded (EX5: the prism carries the fill and its rim).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_CATCHMENTSNAPSHOT_H
#define OPENSWMMVIS_SCENE_CATCHMENTSNAPSHOT_H

#include "scene/meshsnapshot.h"

#include <memory>
#include <vector>

class SWMMModelLayer;
class SWMMResultsLayer;

namespace openswmmvis::scene
{

class GeoFrame;
class HeightField;

/*!
 * \struct CatchmentDecal
 * \brief The subcatchments' decal geometry: a mesh on the ground whose cells are the drawn
 *        subcatchments, and which model row each cell is.
 */
struct CatchmentDecal {
    std::shared_ptr<const MeshSnapshot> mesh; ///< One cell per drawn subcatchment; onGround.
    std::vector<int> rows;                    ///< Per cell, SWMMModelLayer's subcatchment row.
};

/*!
 * \brief The decal geometry of \p layer's subcatchments: every shown polygon tessellated, its
 *        corners on the ground \p heights shows (the terrain, the mesh bed or the plane; 0 without
 *        a height field or in a flat frame), chunked by GeoFrame::kAnchorSpan. GUI thread.
 * \return Null while the layer or the kind is hidden, the kind is extruded, or nothing places.
 */
[[nodiscard]] std::shared_ptr<const CatchmentDecal>
buildCatchmentDecal(const SWMMModelLayer &layer, const GeoFrame &frame, const HeightField *heights);

/*!
 * \brief The colors of \p decal's cells and the stroke of their rings. Per cell: the selection
 *        brush when selected; else the shown Subcatchments row's color at the step (C4, at the
 *        results layer's opacity); else the feature's thematic color when the kind uses
 *        overrides; else the symbol's fill, at the kind's times the layer's opacity. The edge
 *        stroke is the symbol's outline; with a selection, per-edge strokes give a selected ring
 *        2D's selection pen, 3 px. GUI thread.
 * \param results The shown results layer, or null.
 */
[[nodiscard]] std::shared_ptr<const MeshColorsSnapshot>
buildCatchmentColors(const SWMMModelLayer &layer, SWMMResultsLayer *results,
                     const CatchmentDecal &decal);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_CATCHMENTSNAPSHOT_H
