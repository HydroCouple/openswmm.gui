/**
 * @file      test_amr_cavity_tree.cpp
 * @brief     A cavity edit drops the mesh's [2D_REFINEMENT] tree (AMR options page, decision D4).
 *
 * The tree's rows describe the cells as meshed. A cavity splice (the channel burn) rewrites
 * cells, and the old rows no longer reproduce them: the engine stops an AMR DYNAMIC run on such
 * a tree. So the splice drops the rows whenever it removes or adds a cell, and keeps them when
 * it changes nothing.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "mesh/meshcavity.h"
#include <QTest>

namespace
{
/** @brief The unit square as two triangles, carrying a one-split tree's rows. */
mesh::MeshResult squareWithTree()
{
    mesh::MeshResult m;
    for (const QPointF p : {QPointF(0, 0), QPointF(1, 0), QPointF(1, 1), QPointF(0, 1)}) {
        mesh::MeshVertex v;
        v.xy = p;
        m.vertices.append(v);
    }
    mesh::MeshTriangle a, b;
    a.v0 = 0, a.v1 = 1, a.v2 = 2;
    b.v0 = 0, b.v1 = 2, b.v2 = 3;
    m.triangles = {a, b};
    m.refineBase = {{0, 1, 2}, {0, 2, 3}};
    m.refineSplit = {{0, 4, 5, 6}};
    m.ok = true;
    return m;
}
} // namespace

class TestAmrCavityTree : public QObject
{
    Q_OBJECT

private slots:
    /** @brief Removing a cell drops both row lists. */
    void removedCellDropsTheTree()
    {
        const auto old = squareWithTree();
        QVERIFY(old.hasRefinement());
        const auto out = mesh::spliceMeshCavities(old, {true, false}, {});
        QCOMPARE(out.mesh.triangles.size(), 1);
        QVERIFY(!out.mesh.hasRefinement());
        QVERIFY(out.mesh.refineBase.isEmpty());
        QVERIFY(out.mesh.refineSplit.isEmpty());
    }

    /** @brief A fill alone (no cell removed) also drops the rows. */
    void fillDropsTheTree()
    {
        const auto old = squareWithTree();
        mesh::MeshResult fill;
        for (const QPointF p : {QPointF(1, 0), QPointF(2, 0), QPointF(1, 1)}) {
            mesh::MeshVertex v;
            v.xy = p;
            fill.vertices.append(v);
        }
        mesh::MeshTriangle t;
        t.v0 = 0, t.v1 = 1, t.v2 = 2;
        fill.triangles = {t};
        fill.ok = true;
        const auto out = mesh::spliceMeshCavities(old, {false, false}, {fill});
        QCOMPARE(out.mesh.triangles.size(), 3);
        QVERIFY(!out.mesh.hasRefinement());
    }

    /** @brief A splice that removes nothing and adds nothing keeps the rows. */
    void unchangedSpliceKeepsTheTree()
    {
        const auto old = squareWithTree();
        const auto out = mesh::spliceMeshCavities(old, {false, false}, {});
        QCOMPARE(out.mesh.triangles.size(), 2);
        QCOMPARE(out.mesh.refineBase.size(), 2);
        QCOMPARE(out.mesh.refineSplit.size(), 1);
    }
};

QTEST_GUILESS_MAIN(TestAmrCavityTree)
#include "test_amr_cavity_tree.moc"
