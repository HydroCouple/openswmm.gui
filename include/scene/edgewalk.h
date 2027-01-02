/**
 * @file      edgewalk.h
 * @brief     A 2D mesh's unique edges, filed once each in a walk over its cells' sides, and the
 *            index that finds an edge by its two vertices.
 * @details   Scalability S5a (2026-12-12) built it for the 3D view's topology
 *            (meshsnapshot.cpp). 3D 10M open (2026-12-22): SWMM2DResultsLayer files its
 *            wireframe with it too, in place of a hash of the edges (3.75 s of a 10M scene
 *            build), so the two keep one rule.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_EDGEWALK_H
#define OPENSWMMVIS_SCENE_EDGEWALK_H

#include <QtGlobal>

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace openswmmvis::scene
{

/*! \brief C6b: MeshVertex::edges' value for no edge: a quad's diagonal, a skirt wall. */
inline constexpr quint32 kNoMeshEdge = 0xffffffffu;

/*!
 * \struct MeshEdgeIndex
 * \brief Scalability S5a (2026-12-12): a mesh's unique edges by their two vertices, the one
 *        lookup of an edge's wireframe index (MeshTopology::edges' order) for the cells'
 *        snapshot and the locator. Each vertex's row lists the edges it is the lesser end of.
 */
struct MeshEdgeIndex {
    std::vector<quint32> start; ///< Per vertex, its row's first entry; vertex count + 1 entries.
    std::vector<int> ends;      ///< Per entry, the edge's greater vertex.
    std::vector<quint32> ids;   ///< Per entry, the edge's wireframe index.

    /*! \brief The index of the edge \p a to \p b (either order); kNoMeshEdge when there is none
     *         (a == b, a vertex out of range, two vertices no edge joins). */
    [[nodiscard]] quint32 find(int a, int b) const;
    /*! \brief How many edges it holds. */
    [[nodiscard]] std::size_t size() const { return ids.size(); }
};

/*!
 * \class EdgeWalk
 * \brief Scalability S5a (2026-12-12): files a walk's edges once each, at the index the caller
 *        gives the first writer (2D's wireframe order: SWMM2DMeshLayer's and
 *        SWMM2DResultsLayer's m_sceneEdges, every cell's polygon edges in cell order, the first
 *        writer keeping a shared edge), and indexes them by their lesser vertex
 *        (MeshEdgeIndex). Two passes over the same walk: count() every side, then add() every
 *        side in the same order. Replaces a hash of the edges (a heap node per edge: about 1 s at
 *        10M cells, built four times per first display).
 */
class EdgeWalk
{
public:
    /*! \brief A walk over vertices 0 to \p vertexCount - 1. */
    explicit EdgeWalk(int vertexCount) : m_fill(std::size_t(std::max(vertexCount, 0)) + 1, 0) {}

    /*! \brief First pass: a side from \p a to \p b (both in range); none from a vertex to itself. */
    void count(int a, int b)
    {
        if (a != b)
            ++m_fill[std::size_t(std::min(a, b))];
    }
    /*!
     * \brief Second pass, in the first's order: files the side's edge at \p id when it is new
     *        (true); false for an edge filed before or a vertex to itself (2D's pushEdge).
     */
    bool add(int a, int b, quint32 id)
    {
        if (a == b)
            return false;
        if (a > b)
            std::swap(a, b);
        if (!m_open)
            open();
        quint32 &end = m_fill[std::size_t(a)];
        for (quint32 i = m_row[std::size_t(a)]; i < end; ++i)
            if (m_ends[i] == b)
                return false;
        m_ends[end] = b;
        m_ids[end] = id;
        ++end;
        return true;
    }
    /*! \brief The index of the edges filed, its rows packed. */
    MeshEdgeIndex finish()
    {
        if (!m_open)
            open();
        MeshEdgeIndex index;
        const std::size_t vertices = m_row.size() - 1;
        index.start.resize(vertices + 1);
        for (std::size_t v = 0; v < vertices; ++v) {
            index.start[v] = quint32(index.ends.size());
            index.ends.insert(index.ends.end(), m_ends.begin() + m_row[v],
                              m_ends.begin() + m_fill[v]);
            index.ids.insert(index.ids.end(), m_ids.begin() + m_row[v], m_ids.begin() + m_fill[v]);
        }
        index.start[vertices] = quint32(index.ends.size());
        return index;
    }

private:
    /*! \brief Rows sized by the first pass's counts, each empty. */
    void open()
    {
        m_row.resize(m_fill.size());
        quint32 sum = 0;
        for (std::size_t v = 0; v < m_fill.size(); ++v) {
            m_row[v] = sum;
            sum += m_fill[v];
            m_fill[v] = m_row[v];
        }
        m_ends.resize(sum);
        m_ids.resize(sum);
        m_open = true;
    }

    std::vector<quint32> m_fill; ///< Per lesser vertex its sides (first pass), then its row's end.
    std::vector<quint32> m_row;  ///< Per vertex, its row's first slot.
    std::vector<int> m_ends;     ///< Per slot, the edge's greater vertex.
    std::vector<quint32> m_ids;  ///< Per slot, the edge's index.
    bool m_open = false;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_EDGEWALK_H
