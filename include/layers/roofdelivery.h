/**
 * @file      roofdelivery.h
 * @brief     Subcatchments that deliver their runoff to 2D mesh cells (roofs): the outlet as every
 *            editor reads and writes it, the cells an automatic delivery finds, and the checks made
 *            before a save or a run.
 *
 * The engine holds the rows ([2D_SUBCATCHMENT_CELL_MAP]); nothing here keeps a copy.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_LAYERS_ROOFDELIVERY_H
#define OPENSWMMVIS_LAYERS_ROOFDELIVERY_H

#include "ui/properties/dataobjectref.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QHash>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <openswmm/engine/openswmm_engine.h>

namespace mesh
{
struct MeshResult;
}

namespace openswmmvis::roof
{

/*! The outlet of subcatchment @p index as a SubcatchOutlet reference: a node, a subcatchment, or
 *  2D cells with their shares. An empty name means no outlet. */
DataObjectRef readOutlet(SWMM_Engine engine, SWMMModelLayer *layer, int index);

/*! Every subcatchment that delivers to 2D cells, read in one pass, with its chosen cells and shares
 *  (none for an automatic delivery). */
QHash<int, QVector<QPair<int, double>>> cellOutlets(SWMM_Engine engine);

/*! @p meshText without its [2D_SUBCATCHMENT_CELL_MAP] sections. A save writes the rows in the model
 *  file; left in a separate mesh file, the old ones would win over them at the next open. */
QByteArray withoutRows(const QByteArray &meshText);

/*! A fingerprint of the deliveries: the roofs, their names, chosen cells and outlines. It stays the
 *  same until an edit can change where runoff lands on an unchanged mesh. */
size_t fingerprint(SWMM_Engine engine);

/*! Write @p ref as the outlet of subcatchment @p index; an empty name clears it. A name without a
 *  target is looked up as a node first. The engine drops the cell rows when the outlet stops being
 *  2D cells. @return False when the target does not exist or the engine refuses it. */
bool writeOutlet(SWMM_Engine engine, int index, const DataObjectRef &ref);

/*! What the Outlet field shows: "Node: J1", "Subcatchment: S2", "2D mesh cells" or empty. */
QString outletLabel(const DataObjectRef &ref);

/*! The Outlet choice for 2D cells. Inline, so the scenario history can name it on its own. */
inline QString cellsLabel()
{
    return QCoreApplication::translate("RoofDelivery", "2D mesh cells");
}

/*! The engine holds a 2D mesh. A mesh generated since the last save is not in the engine yet. */
bool hasMesh(SWMM_Engine engine);

/*! The model uses metric flow units (CMS, LPS, MLD), so lengths are in m and areas in ha. */
bool isMetric(SWMM_Engine engine);

/*! An outlet reference that delivers to 2D cells; no @p cells means automatic. */
DataObjectRef cellsOutlet(SWMM_Engine engine, SWMMModelLayer *layer,
                          const QVector<QPair<int, double>> &cells = {});

/*! Where the runoff of one subcatchment lands on a mesh. */
struct Receiving {
    enum Status { Ok, NoPolygon, NoHole, BadCell };
    Status status = Ok;
    int hole = -1;        ///< Hole number, the same for roofs that share one; -1 for chosen cells.
    double perimeter = 0; ///< Cell edge length on the hole, in mesh units.
    QVector<QPair<int, double>> cells; ///< Zero-based cells and shares, ascending by cell.
};

/*! The cells around the mesh hole that holds each subcatchment's polygon, from the engine's own
 *  search. Works on a mesh that is not saved yet. One entry per @p subcatchments index. */
QVector<Receiving> automaticCells(SWMM_Engine engine, const mesh::MeshResult &mesh,
                                  const QVector<int> &subcatchments);

/*! Where the runoff goes now, for the subcatchments of @p subcatchments that deliver to cells
 *  (the others get status Ok and no cells). */
QVector<Receiving> receivingCells(SWMM_Engine engine, const mesh::MeshResult &mesh,
                                  const QVector<int> &subcatchments);

/*! Why @p receiving finds no cells, or empty when it does. */
QString problemText(const Receiving &receiving);

/*! Cell-edge length each of @p cells has on a mesh hole or the outer boundary, for sharing runoff
 *  by edge length. 0 for a cell with no open edge. */
QVector<double> openEdgeLengths(const mesh::MeshResult &mesh, const QVector<int> &cells);

struct Checks {
    QStringList errors;   ///< The saved model would not open again, or would not run.
    QStringList warnings; ///< It runs, but probably not as meant.
};

/*! Reasons subcatchment @p index can never deliver to 2D cells (LID units, groundwater with no node
 *  of its own), or empty. */
QString limitText(SWMM_Engine engine, int index);

/*! Check every subcatchment's outlet.
 *  @param mesh The model's mesh, or null when it has none. */
Checks checkOutlets(SWMM_Engine engine, const mesh::MeshResult *mesh);

} // namespace openswmmvis::roof

#endif // OPENSWMMVIS_LAYERS_ROOFDELIVERY_H
