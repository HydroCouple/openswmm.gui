/**
 * @file      fastsurfacevalues.h
 * @brief     Scalability S3 (2026-12-12): what SWMM2DResultsLayer's fast surface computes for a
 *            frame, published with it so the 3D view uploads values, not corners.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#ifndef OPENSWMMVIS_LAYERS_FASTSURFACEVALUES_H
#define OPENSWMMVIS_LAYERS_FASTSURFACEVALUES_H

#include <vector>

/*!
 * \struct FastSurfaceValues
 * \brief The fast surface's values of one frame (SWMM2DResultsLayer::fastSurfaceValues()): per
 *        cell the frame's depth (NaN: none) and whether the display policy shows it; per vertex
 *        the surface's signed depth (each wet cell's stage averaged onto its vertices; at a vertex
 *        no wet cell reaches, the shown cells' highest stage, negative: the waterline). Invariant:
 *        the layer's fastSceneCorners()[t][k] is vertexDepth at display triangle t's corner k
 *        where its cell is shown and NaN where not, bitwise; cellDepth[c] is the cell's
 *        sceneTriangleDepth(). Built on the layer's worker, shared read-only afterwards.
 */
struct FastSurfaceValues {
    std::vector<float> cellDepth;
    std::vector<float> vertexDepth;
    std::vector<unsigned char> shown; ///< 1 where the cell is shown.
    int frame = -1;
};

#endif // OPENSWMMVIS_LAYERS_FASTSURFACEVALUES_H
