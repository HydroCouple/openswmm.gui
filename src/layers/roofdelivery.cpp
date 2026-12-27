/**
 * @file      roofdelivery.cpp
 * @brief     Subcatchments that deliver their runoff to 2D mesh cells (roofs).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/roofdelivery.h"

#include "mesh/meshresult.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_pollutants.h>
#include <openswmm/engine/openswmm_quality.h>
#include <openswmm/engine/openswmm_reactions.h>
#include <openswmm/engine/openswmm_spatial.h>
#include <openswmm/engine/openswmm_subcatchments.h>

#include <QCoreApplication>
#include <QHash>
#include <QPolygonF>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace openswmmvis::roof
{
namespace
{
QString tr(const char *text)
{
    return QCoreApplication::translate("RoofDelivery", text);
}

QString subcatchName(SWMM_Engine engine, int index)
{
    const char *id = swmm_subcatch_id(engine, index);
    return id ? QString::fromUtf8(id) : QString();
}

/// The model option @p key reads as @p value.
bool optionIs(SWMM_Engine engine, const char *key, const char *value)
{
    char text[64]{};
    return swmm_options_get(engine, key, text, sizeof text) == SWMM_OK &&
           QString::fromUtf8(text).compare(QLatin1String(value), Qt::CaseInsensitive) == 0;
}

/// The [2D_OPTIONS] value of @p key is @p value.
bool option2DIs(SWMM_Engine engine, const char *key, const char *value)
{
    char text[64]{};
    return swmm_options_get_ext(engine, key, text, sizeof text) == SWMM_OK &&
           QString::fromUtf8(text).compare(QLatin1String(value), Qt::CaseInsensitive) == 0;
}

/// A reaction species builds up on, washes off or rains on the land surface.
bool speciesOnSurface(SWMM_Engine engine)
{
    const int pollutants = swmm_pollutant_count(engine);
    for (int s = 0, n = swmm_reaction_species_count(engine); s < n; ++s) {
        double rain = 0;
        if (swmm_reaction_rain_conc_get(engine, s, &rain) == SWMM_OK && rain > 0)
            return true;
        for (int use = 0, uses = swmm_landuse_count(engine); use < uses; ++use) {
            int type = 0, normalizer = 0;
            double a = 0, b = 0, c = 0, d = 0;
            if ((swmm_buildup_get(engine, use, pollutants + s, &type, &a, &b, &c, &normalizer) ==
                     SWMM_OK &&
                 type > 0) ||
                (swmm_washoff_get(engine, use, pollutants + s, &type, &a, &b, &c, &d) == SWMM_OK &&
                 type > 0))
                return true;
        }
    }
    return false;
}

/// Subcatchment names for a message: the first few, then how many more.
QString nameList(const QStringList &names)
{
    const QString head = names.mid(0, 5).join(QStringLiteral(", "));
    return names.size() > 5 ? tr("%1 and %2 more").arg(head).arg(names.size() - 5) : head;
}

QPolygonF outline(SWMM_Engine engine, int index)
{
    int n = 0;
    if (swmm_spatial_get_subcatch_polygon_count(engine, index, &n) != SWMM_OK || n < 3)
        return {};
    QVector<double> x(n), y(n);
    if (swmm_spatial_get_subcatch_polygon(engine, index, x.data(), y.data(), n) != SWMM_OK)
        return {};
    QPolygonF ring;
    ring.reserve(n);
    for (int i = 0; i < n; ++i)
        ring.append({x[i], y[i]});
    return ring;
}

QPolygonF cellPolygon(const mesh::MeshResult &mesh, int cell)
{
    QPolygonF ring;
    const auto &c = mesh.triangles[cell];
    for (int k = 0; k < c.vertexCount(); ++k) {
        const int v = c.vertex(k);
        if (v < 0 || v >= mesh.vertices.size())
            return {};
        ring.append(mesh.vertices[v].xy);
    }
    return ring;
}
} // namespace

DataObjectRef cellsOutlet(SWMM_Engine engine, SWMMModelLayer *layer,
                          const QVector<QPair<int, double>> &cells)
{
    DataObjectRef ref;
    ref.engine = engine;
    ref.layer = layer;
    ref.kind = DataObjectRef::SubcatchOutlet;
    ref.outletTarget = DataObjectRef::CellsOutlet;
    ref.currentName = QStringLiteral("*");
    ref.outletCells = cells;
    return ref;
}

bool isMetric(SWMM_Engine engine)
{
    int flow = 0;
    return swmm_get_flow_units(engine, &flow) == SWMM_OK && flow >= 3;
}

bool hasMesh(SWMM_Engine engine)
{
    int vertices = 0;
    return swmm_2d_vertex_count(engine, &vertices) == SWMM_OK && vertices > 0;
}

QHash<int, QVector<QPair<int, double>>> cellOutlets(SWMM_Engine engine)
{
    QHash<int, QVector<QPair<int, double>>> out;
    int n = 0;
    if (!engine ||
        swmm_2d_subcatch_cells_rows(engine, nullptr, nullptr, nullptr, 0, &n) != SWMM_OK || n == 0)
        return out;
    QVector<int> subcatchments(n), cells(n);
    QVector<double> shares(n);
    if (swmm_2d_subcatch_cells_rows(engine, subcatchments.data(), cells.data(), shares.data(), n,
                                    &n) != SWMM_OK)
        return out;
    for (int i = 0; i < n; ++i) {
        auto &rows = out[subcatchments[i]];
        if (cells[i] != -1)
            rows.append({cells[i], shares[i]});
    }
    return out;
}

QByteArray withoutRows(const QByteArray &meshText)
{
    QByteArray out;
    qsizetype kept = 0; // start of the text not yet copied, or -1 inside a dropped section
    for (qsizetype at = 0; at < meshText.size();) {
        const qsizetype newline = meshText.indexOf('\n', at);
        const qsizetype next = newline < 0 ? meshText.size() : newline + 1;
        const QByteArrayView line = QByteArrayView(meshText).sliced(at, next - at).trimmed();
        if (line.startsWith('[')) {
            const bool rows = line.first(line.indexOf(']') + 1)
                                  .compare("[2D_SUBCATCHMENT_CELL_MAP]", Qt::CaseInsensitive) == 0;
            if (rows && kept >= 0) {
                out.append(QByteArrayView(meshText).sliced(kept, at - kept));
                kept = -1;
            } else if (!rows && kept < 0) {
                kept = at;
            }
        }
        at = next;
    }
    if (kept == 0)
        return meshText;
    if (kept > 0)
        out.append(QByteArrayView(meshText).sliced(kept));
    return out;
}

size_t fingerprint(SWMM_Engine engine)
{
    const auto roofs = cellOutlets(engine);
    QList<int> order = roofs.keys();
    std::sort(order.begin(), order.end());
    size_t seed = 0;
    for (const int index : std::as_const(order)) {
        const auto &cells = roofs.constFind(index).value();
        seed = qHashMulti(seed, index, QByteArrayView(swmm_subcatch_id(engine, index)));
        for (const auto &row : cells)
            seed = qHashMulti(seed, row.first, row.second);
        if (cells.isEmpty())
            for (const QPointF &p : outline(engine, index))
                seed = qHashMulti(seed, p.x(), p.y());
    }
    return seed;
}

DataObjectRef readOutlet(SWMM_Engine engine, SWMMModelLayer *layer, int index)
{
    int count = -1;
    if (swmm_2d_subcatch_cells_count(engine, index, &count) == SWMM_OK && count >= 0) {
        QVector<int> cells(count);
        QVector<double> shares(count);
        QVector<QPair<int, double>> rows;
        if (count > 0 && swmm_2d_subcatch_cells_get(engine, index, cells.data(), shares.data(),
                                                    count) == SWMM_OK)
            for (int i = 0; i < count; ++i)
                rows.append({cells[i], shares[i]});
        DataObjectRef ref = cellsOutlet(engine, layer, rows);
        ref.hostNodeIdx = index;
        return ref;
    }
    DataObjectRef ref;
    ref.hostNodeIdx = index;
    ref.engine = engine;
    ref.layer = layer;
    ref.kind = DataObjectRef::SubcatchOutlet;
    // A subcatchment outlet comes first: it reads -1 when the runoff goes to a node.
    int target = -1;
    if (swmm_subcatch_get_outlet_subcatch(engine, index, &target) == SWMM_OK && target >= 0) {
        ref.outletTarget = DataObjectRef::SubcatchmentOutlet;
        ref.currentName = subcatchName(engine, target);
        return ref;
    }
    ref.outletTarget = DataObjectRef::NodeOutlet;
    if (swmm_subcatch_get_outlet(engine, index, &target) == SWMM_OK && target >= 0)
        if (const char *id = swmm_node_id(engine, target))
            ref.currentName = QString::fromUtf8(id);
    return ref;
}

bool writeOutlet(SWMM_Engine engine, int index, const DataObjectRef &ref)
{
    if (ref.outletTarget == DataObjectRef::CellsOutlet) {
        QVector<int> cells;
        QVector<double> shares;
        for (const auto &row : ref.outletCells) {
            cells.append(row.first);
            shares.append(row.second);
        }
        return swmm_2d_subcatch_cells_set(engine, index, int(cells.size()), cells.constData(),
                                          shares.constData()) == SWMM_OK;
    }
    if (ref.currentName.isEmpty())
        return swmm_subcatch_set_outlet_subcatch(engine, index, -1) == SWMM_OK &&
               swmm_subcatch_set_outlet(engine, index, -1) == SWMM_OK;
    const QByteArray name = ref.currentName.toUtf8();
    const int node = swmm_node_index(engine, name.constData());
    if (node >= 0 && ref.outletTarget != DataObjectRef::SubcatchmentOutlet)
        return swmm_subcatch_set_outlet(engine, index, node) == SWMM_OK;
    const int target = swmm_subcatch_index(engine, name.constData());
    return ref.outletTarget != DataObjectRef::NodeOutlet && target >= 0 && target != index &&
           swmm_subcatch_set_outlet_subcatch(engine, index, target) == SWMM_OK;
}

QString outletLabel(const DataObjectRef &ref)
{
    if (ref.outletTarget == DataObjectRef::CellsOutlet)
        return cellsLabel();
    if (ref.currentName.isEmpty())
        return {};
    const bool sub = ref.outletTarget == DataObjectRef::SubcatchmentOutlet ||
                     (ref.outletTarget == DataObjectRef::Automatic && ref.engine &&
                      swmm_node_index(ref.engine, ref.currentName.toUtf8().constData()) < 0);
    return (sub ? tr("Subcatchment: %1") : tr("Node: %1")).arg(ref.currentName);
}

QVector<Receiving> automaticCells(SWMM_Engine engine, const mesh::MeshResult &mesh,
                                  const QVector<int> &subcatchments)
{
    const int n = int(subcatchments.size());
    QVector<Receiving> out(n);
    if (n == 0)
        return out;
    QVector<double> vx, vy, rx, ry;
    vx.reserve(mesh.vertices.size());
    vy.reserve(mesh.vertices.size());
    for (const auto &v : mesh.vertices) {
        vx.append(v.xy.x());
        vy.append(v.xy.y());
    }
    QVector<int> cellVerts;
    cellVerts.reserve(4 * mesh.triangles.size());
    for (const auto &c : mesh.triangles)
        cellVerts << c.v0 << c.v1 << c.v2 << c.v3;
    QVector<int> ringPtr{0};
    for (const int index : subcatchments) {
        for (const QPointF &p : outline(engine, index)) {
            rx.append(p.x());
            ry.append(p.y());
        }
        ringPtr.append(int(rx.size()));
    }
    // One value more than needed keeps the pointers non-null when no roof has an outline.
    rx.append(0);
    ry.append(0);
    QVector<int> hole(n), roofPtr(n + 1), cells;
    QVector<double> perimeter(n), shares;
    const auto find = [&](int capacity) {
        return swmm_2d_hole_cells(int(vx.size()), vx.constData(), vy.constData(),
                                  int(mesh.triangles.size()), cellVerts.constData(), n,
                                  ringPtr.constData(), rx.constData(), ry.constData(), hole.data(),
                                  perimeter.data(), roofPtr.data(), cells.data(), shares.data(),
                                  capacity) == SWMM_OK;
    };
    bool ok = find(0);
    if (ok && roofPtr[n] > 0) {
        cells.resize(roofPtr[n]);
        shares.resize(roofPtr[n]);
        ok = find(int(cells.size()));
    }
    for (int i = 0; i < n; ++i) {
        Receiving &r = out[i];
        if (!ok || hole[i] < 0) {
            r.status = ok && hole[i] == -2 ? Receiving::NoPolygon : Receiving::NoHole;
            continue;
        }
        r.hole = hole[i];
        r.perimeter = perimeter[i];
        for (int k = roofPtr[i]; k < roofPtr[i + 1]; ++k)
            r.cells.append({cells[k], shares[k]});
    }
    return out;
}

QVector<Receiving> receivingCells(SWMM_Engine engine, const mesh::MeshResult &mesh,
                                  const QVector<int> &subcatchments)
{
    QVector<Receiving> out(subcatchments.size());
    const auto roofs = cellOutlets(engine);
    QVector<int> automatic, slot;
    for (int i = 0; i < subcatchments.size(); ++i) {
        const auto roof = roofs.constFind(subcatchments[i]);
        if (roof == roofs.constEnd())
            continue;
        if (roof->isEmpty()) {
            automatic.append(subcatchments[i]);
            slot.append(i);
            continue;
        }
        out[i].cells = *roof;
        std::sort(out[i].cells.begin(), out[i].cells.end());
        if (out[i].cells.first().first < 0 ||
            out[i].cells.last().first >= mesh.triangles.size())
            out[i].status = Receiving::BadCell;
    }
    const auto found = automaticCells(engine, mesh, automatic);
    for (int k = 0; k < found.size(); ++k)
        out[slot[k]] = found[k];
    return out;
}

QString problemText(const Receiving &receiving)
{
    switch (receiving.status) {
    case Receiving::Ok:
        break;
    case Receiving::NoPolygon:
        return tr("It has no outline on the map. Draw one, or choose the cells.");
    case Receiving::NoHole:
        return tr("No mesh hole around its outline: the roof is meshed over, or it cuts the "
                  "outer boundary. Leave a hole for the building, or choose the cells.");
    case Receiving::BadCell:
        return tr("A chosen cell is not in this mesh. Choose the cells again, or use automatic.");
    }
    return {};
}

QVector<double> openEdgeLengths(const mesh::MeshResult &mesh, const QVector<int> &cells)
{
    QHash<QPair<int, int>, int> uses;
    const auto edge = [&](int cell, int k) {
        const auto &c = mesh.triangles[cell];
        const int a = c.vertex(k), b = c.vertex((k + 1) % c.vertexCount());
        return qMakePair(std::min(a, b), std::max(a, b));
    };
    for (const int cell : cells)
        if (cell >= 0 && cell < mesh.triangles.size())
            for (int k = 0; k < mesh.triangles[cell].vertexCount(); ++k)
                uses.insert(edge(cell, k), 0);
    for (int cell = 0; cell < mesh.triangles.size(); ++cell)
        for (int k = 0; k < mesh.triangles[cell].vertexCount(); ++k)
            if (auto it = uses.find(edge(cell, k)); it != uses.end())
                ++it.value();
    QVector<double> length(cells.size(), 0);
    for (int i = 0; i < cells.size(); ++i) {
        const int cell = cells[i];
        if (cell < 0 || cell >= mesh.triangles.size())
            continue;
        for (int k = 0; k < mesh.triangles[cell].vertexCount(); ++k)
            if (const auto e = edge(cell, k); uses.value(e) == 1) {
                const QPointF d = mesh.vertices[e.first].xy - mesh.vertices[e.second].xy;
                length[i] += std::hypot(d.x(), d.y());
            }
    }
    return length;
}

QString limitText(SWMM_Engine engine, int index)
{
    for (int i = 0, n = swmm_lid_usage_count(engine); i < n; ++i) {
        int subcatch = -1;
        if (swmm_lid_usage_get(engine, i, &subcatch, nullptr, nullptr, nullptr, nullptr, nullptr,
                               nullptr, nullptr, nullptr) == SWMM_OK &&
            subcatch == index)
            return tr("It has LID units, which cannot drain to 2D cells yet.");
    }
    int aquifer = -1, node = -1;
    if (swmm_subcatch_get_aquifer(engine, index, &aquifer) == SWMM_OK && aquifer >= 0 &&
        (swmm_subcatch_get_gw_node(engine, index, &node) != SWMM_OK || node < 0))
        return tr("Its groundwater has no receiving node of its own. Set one in Groundwater.");
    return {};
}

Checks checkOutlets(SWMM_Engine engine, const mesh::MeshResult *mesh)
{
    Checks out;
    if (!engine)
        return out;
    QStringList unset;
    QVector<int> roofs;
    QSet<int> chosen;
    const auto outlets = cellOutlets(engine);
    for (int i = 0, n = swmm_subcatch_count(engine); i < n; ++i) {
        const auto roof = outlets.constFind(i);
        if (roof == outlets.constEnd()) {
            if (readOutlet(engine, nullptr, i).currentName.isEmpty())
                unset.append(subcatchName(engine, i));
            continue;
        }
        roofs.append(i);
        if (!roof->isEmpty())
            chosen.insert(i);
    }
    if (!unset.isEmpty())
        out.errors << tr("No outlet is set for: %1. Set a node, a subcatchment or 2D mesh cells.")
                          .arg(nameList(unset));
    if (roofs.isEmpty())
        return out;
    if (!mesh || mesh->triangles.isEmpty()) {
        if (hasMesh(engine))
            return out; // The mesh has no layer to check against; the engine checks it.
        QStringList names;
        for (const int i : roofs)
            names << subcatchName(engine, i);
        out.errors << tr("These subcatchments deliver to 2D mesh cells, but the model has no 2D "
                         "mesh: %1.")
                          .arg(nameList(names));
        return out;
    }

    // What the engine does not support with a roof. A model that breaks one of these rules does
    // not open again.
    for (const int i : roofs)
        if (const QString limit = limitText(engine, i); !limit.isEmpty())
            out.errors << QStringLiteral("%1: %2").arg(subcatchName(engine, i), limit);
    if (optionIs(engine, "WATER_AGE", "YES"))
        out.errors << tr("Water age cannot be simulated yet with subcatchments that deliver to 2D "
                         "mesh cells. Turn it off, or give them another outlet.");
    if (optionIs(engine, "HEAT_TRANSPORT", "YES"))
        out.errors << tr("Heat transport cannot be simulated yet with subcatchments that deliver "
                         "to 2D mesh cells. Turn it off, or give them another outlet.");
    if (speciesOnSurface(engine))
        out.errors << tr("Reaction species cannot wash off onto 2D mesh cells yet. Remove their "
                         "buildup, washoff and rain concentration, or give the roofs another "
                         "outlet.");
    if (swmm_pollutant_count(engine) > 0 && !optionIs(engine, "IGNORE_QUALITY", "YES") &&
        option2DIs(engine, "TRANSPORT_POLLUTANTS", "NO"))
        out.warnings << tr("Roofs wash pollutants onto the 2D mesh, but the mesh does not carry "
                           "them, so the run will stop. Turn on 2D pollutant transport.");

    // The cells, exactly as the run will find them.
    const auto receiving = receivingCells(engine, *mesh, roofs);
    QHash<int, QStringList> byHole;
    QStringList noCells, badCells;
    for (int k = 0; k < roofs.size(); ++k) {
        const Receiving &r = receiving[k];
        const QString name = subcatchName(engine, roofs[k]);
        if (r.status == Receiving::BadCell)
            badCells << name;
        else if (r.status != Receiving::Ok)
            noCells << name;
        else if (r.hole >= 0)
            byHole[r.hole] << name;
    }
    if (!badCells.isEmpty())
        out.errors << tr("Chosen cells that are not in the mesh: %1. Choose them again, or use "
                         "automatic.")
                          .arg(nameList(badCells));
    if (!noCells.isEmpty())
        out.warnings << tr("No mesh hole around: %1. The run will stop. Leave a hole for the "
                           "building, or choose the cells.")
                            .arg(nameList(noCells));
    QStringList shared;
    for (const QStringList &names : std::as_const(byHole))
        if (names.size() > 1)
            shared << names.join(QStringLiteral(" + "));
    if (!shared.isEmpty()) {
        shared.sort();
        out.warnings << tr("Roofs that share one mesh hole each spread their runoff around the "
                           "whole hole: %1.")
                            .arg(nameList(shared));
    }

    // A roof with chosen cells may itself be meshed; rain on the mesh then counts its area twice.
    if (!chosen.isEmpty() && !option2DIs(engine, "RAINFALL_MODE", "NONE")) {
        QStringList meshed;
        QVector<QPair<QString, QPolygonF>> outlines;
        for (const int i : roofs)
            if (chosen.contains(i))
                if (const QPolygonF ring = outline(engine, i); ring.size() >= 3)
                    outlines.append({subcatchName(engine, i), ring});
        for (int c = 0; c < mesh->triangles.size() && !outlines.isEmpty(); ++c) {
            const QPolygonF cell = cellPolygon(*mesh, c);
            if (cell.isEmpty())
                continue;
            QPointF center;
            for (const QPointF &p : cell)
                center += p / cell.size();
            for (qsizetype k = outlines.size() - 1; k >= 0; --k)
                if (outlines[k].second.boundingRect().contains(center) &&
                    outlines[k].second.containsPoint(center, Qt::OddEvenFill)) {
                    meshed << outlines[k].first;
                    outlines.removeAt(k);
                }
        }
        if (!meshed.isEmpty())
            out.warnings << tr("The mesh also covers these roofs, so rain on the mesh counts "
                               "their area twice: %1.")
                                .arg(nameList(meshed));
    }
    return out;
}

} // namespace openswmmvis::roof
