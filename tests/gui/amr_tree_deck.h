/**
 * @file      amr_tree_deck.h
 * @brief     A small 2D deck whose mesh carries a [2D_REFINEMENT] tree, for the AMR options tests.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * mini_2d.inp's 10 m square, its first base triangle split red into four cells and the second
 * split green into two halves. The engine's own refinement forest builds the cells and the rows,
 * so the tree is valid for AMR DYNAMIC. Shared by test_simulationoptions_roundtrip and
 * test_simulationoptions_gates.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef AMR_TREE_DECK_H
#define AMR_TREE_DECK_H

#include <QByteArray>
#include <QFile>
#include <QString>

#include <vector>

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_engine.h>

/**
 * @brief Write the tree deck to @p path.
 * @param[in] path Destination .inp, truncated; its folder must exist.
 * @param[in] extraOptions Lines put first in [2D_OPTIONS], each ending in a newline.
 * @return False when the forest refuses a call or the file cannot be written.
 */
inline bool writeAmrTreeDeck(const QString &path, const QByteArray &extraOptions = {})
{
    const double x[] = {0, 10, 10, 0}, y[] = {0, 0, 10, 10}, z[] = {10, 10.5, 11, 11.5};
    const int tri[] = {0, 1, 2, 0, 2, 3};
    SWMM_2DForest forest = swmm_2d_forest_create(4, x, y, z, 2, tri);
    if (!forest)
        return false;
    const int first = 0;
    int nv = 0, nc = 0, needed = 0;
    bool ok = swmm_2d_forest_refine(forest, &first, 1, nullptr) == SWMM_OK &&
              swmm_2d_forest_closure_counts(forest, &nv, &nc) == SWMM_OK && nv > 0 && nc > 0;
    std::vector<double> vx(std::size_t(nv > 0 ? nv : 0)), vy(vx.size()), vz(vx.size());
    std::vector<int> cells(3 * std::size_t(nc > 0 ? nc : 0));
    ok = ok &&
         swmm_2d_forest_closure_vertices(forest, vx.data(), vy.data(), vz.data(), nv) == SWMM_OK &&
         swmm_2d_forest_closure_cells(forest, cells.data(), nullptr, nullptr, nullptr, nc) ==
             SWMM_OK &&
         swmm_2d_forest_section(forest, nullptr, 0, &needed) == SWMM_OK && needed > 0;
    QByteArray section(ok ? needed : 1, '\0');
    ok = ok && swmm_2d_forest_section(forest, section.data(), needed, nullptr) == SWMM_OK;
    swmm_2d_forest_destroy(forest);
    if (!ok)
        return false;
    section.truncate(int(qstrlen(section.constData())));

    QByteArray deck = "[OPTIONS]\nFLOW_UNITS       CMS\nINFILTRATION     HORTON\n"
                      "FLOW_ROUTING     DYNWAVE\nSTART_DATE       01/01/2026\n"
                      "START_TIME       00:00:00\nEND_DATE         01/01/2026\n"
                      "END_TIME         01:00:00\nREPORT_STEP      0:05:00\nROUTING_STEP     5\n\n"
                      "[JUNCTIONS]\nJ1      10    3         0          0         0\n\n"
                      "[OUTFALLS]\nO1      9     FREE  NO\n\n"
                      "[CONDUITS]\nC1      J1    O1  100     0.013      0         0          0\n\n"
                      "[XSECTIONS]\nC1      CIRCULAR  1      0      0      0      1\n\n"
                      "[2D_OPTIONS]\n";
    deck += extraOptions;
    deck +=
        "MAX_TIMESTEP     5\nDRY_DEPTH        0.002\nCOUPLING_CD      0.7\nREPORT_2D        NO\n\n"
        "[2D_VERTICES]\n";
    for (int v = 0; v < nv; ++v)
        deck += QByteArray::number(vx[std::size_t(v)], 'g', 17) + ' ' +
                QByteArray::number(vy[std::size_t(v)], 'g', 17) + ' ' +
                QByteArray::number(vz[std::size_t(v)], 'g', 17) + '\n';
    deck += "\n[2D_TRIANGLES]\n";
    for (int c = 0; c < nc; ++c)
        deck += QByteArray::number(cells[3 * std::size_t(c)]) + ' ' +
                QByteArray::number(cells[3 * std::size_t(c) + 1]) + ' ' +
                QByteArray::number(cells[3 * std::size_t(c) + 2]) + " 0.03\n";
    deck += "\n[2D_VERTEX_NODE_MAP]\n0  J1  0.7  2.5\n\n";
    deck += section;
    QFile out(path);
    return out.open(QIODevice::WriteOnly | QIODevice::Truncate) && out.write(deck) == deck.size();
}

#endif // AMR_TREE_DECK_H
