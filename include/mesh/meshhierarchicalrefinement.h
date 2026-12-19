/**
 * @file      meshhierarchicalrefinement.h
 * @brief     Hierarchical (refinable) mesher mode: red-green refinement of an all-triangle base
 *            mesh through the engine's refinement forest, marked by the terrain residual.
 *
 * The 2D adaptive mesh refinement program (plan 2D_AMR_COARSENING_REFRAME_PLAN_2026-12-19 §5)
 * has the authored mesh as the finest level and lets the engine coarsen from it. The mesher's
 * part is to build that mesh as the closure of a refinement tree and to carry the tree with
 * the mesh as `[2D_REFINEMENT]`, so this file drives the engine's own forest
 * (`swmm_2d_forest_*`): one implementation of the refinement rules, the same closure and node
 * order the engine checks at load.
 */
#ifndef OPENSWMMVIS_MESH_MESHHIERARCHICALREFINEMENT_H
#define OPENSWMMVIS_MESH_MESHHIERARCHICALREFINEMENT_H

#include <QPointF>
#include <QString>
#include <QVector>
#include <functional>
#include <limits>

namespace mesh
{
struct MeshResult;

/*! \brief What the hierarchical refinement asks for and how it measures the terrain. */
struct HierarchicalRefinementInputs {
    int levels = 1;         ///< Largest refinement level, 1 to 4.
    double tolerance = 0.0; ///< A leaf whose residual exceeds this is split (vertical units).
    /*! Largest distance between the plane through a triangle's corners and the terrain inside
     *  it, in the mesh's vertical units; NaN when the terrain is unknown there. `xy` and `z`
     *  are the triangle's three corners. */
    std::function<double(const QPointF *xy, const double *z)> residualOf;
    /*! Terrain elevation at a new midpoint, in the mesh's vertical units; NaN when unknown,
     *  in which case the midpoint keeps the mean of its edge's ends. */
    std::function<double(double x, double y)> elevationAt;
    std::function<bool()> cancelled;                 ///< Optional; polled between levels.
    std::function<void(const QString &)> diagnostic; ///< Optional; one line per level.
};

/*! \brief What the refinement did. */
struct HierarchicalRefinementReport {
    bool ok = false;
    QString error;                ///< Why ok is false.
    int levelsRun = 0;            ///< Passes that split leaves (at least the levels reached).
    int baseCells = 0;            ///< Triangles of the base mesh.
    int baseVertices = 0;         ///< Vertices of the base mesh.
    int cells = 0;                ///< Cells of the closure (the mesh written).
    int verticesAdded = 0;        ///< Midpoints the refinement created.
    int midpointsFromTerrain = 0; ///< Midpoints whose elevation came from the terrain.
    int redSplits = 0;            ///< Red splits made, balance and closure included.
    QVector<int> markedPerPass;   ///< Leaves below the cap above the tolerance, per pass.
    int aboveTolerance = 0;       ///< Final leaves still above the tolerance (the level cap).
    int unknownCoverage = 0;      ///< Final leaves whose residual could not be measured.
    double maxResidual = 0.0;     ///< Largest measured residual among the final leaves.
    double finestEdge = std::numeric_limits<double>::infinity(); ///< Shortest closure edge.
    int finestLevel = 0;                                         ///< Deepest level reached.
};

/**
 * @brief Refine an all-triangle mesh red-green through the engine's refinement forest, marking
 * the leaves whose terrain residual exceeds the tolerance, up to the requested level.
 * @param[in,out] mesh The base mesh on entry: all triangles, no cell-indexed rows
 * (cellCouplings, infilOverrides). On success it becomes the conforming closure: the base
 * vertices keep their indices and attributes, the midpoints follow in creation order, every
 * cell inherits the tag and attributes of the base triangle it lies in, the boundary edges are
 * those of the closure, and refineBase / refineSplit hold the tree as `[2D_REFINEMENT]` rows.
 * On failure the mesh is unchanged.
 * @param[in] in Levels, tolerance and the terrain callbacks.
 * @return The report; `ok` false with `error` set on refusal (quads, cell rows, levels out of
 * range, a forest the engine refused, cancellation).
 */
HierarchicalRefinementReport refineHierarchically(MeshResult &mesh,
                                                  const HierarchicalRefinementInputs &in);

} // namespace mesh

#endif // OPENSWMMVIS_MESH_MESHHIERARCHICALREFINEMENT_H
